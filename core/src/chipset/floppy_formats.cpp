#include "amiga/floppy_formats.hpp"
#include "amiga/floppy.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <zlib.h>

namespace amiga {

bool is_adz_data(const uint8_t* data, size_t size) {
    return data && size >= 10u && data[0] == 0x1Fu && data[1] == 0x8Bu;
}

bool is_dms_data(const uint8_t* data, size_t size) {
    return data && size >= 56u && data[0] == 'D' && data[1] == 'M' && data[2] == 'S' && data[3] == '!';
}

bool decode_adz(const uint8_t* data, size_t size, std::vector<uint8_t>& out_adf) {
    if (!is_adz_data(data, size)) return false;

    z_stream zs{};
    if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) {
        return false;
    }

    out_adf.assign(FloppyDrive::ADF_SIZE, 0u);
    zs.next_in = const_cast<Bytef*>(data);
    zs.avail_in = static_cast<uInt>(std::min<size_t>(size, 0xFFFFFFFFu));
    zs.next_out = out_adf.data();
    zs.avail_out = static_cast<uInt>(out_adf.size());

    const int rc = inflate(&zs, Z_FINISH);
    const size_t produced = zs.total_out;
    inflateEnd(&zs);

    if (rc != Z_STREAM_END || produced != FloppyDrive::ADF_SIZE) {
        out_adf.clear();
        return false;
    }
    return true;
}

namespace {

constexpr uint16_t kDmsTrackBytes = 11264u;  // 2 sides * 11 sectors * 512 bytes

uint16_t read_be16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

uint32_t read_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

uint16_t dms_crc16(const uint8_t* mem, size_t len) {
    uint16_t crc = 0u;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint16_t>(mem[i]);
        for (int b = 0; b < 8; ++b) {
            if (crc & 1u) {
                crc = static_cast<uint16_t>((crc >> 1) ^ 0xA001u);
            } else {
                crc >>= 1;
            }
        }
    }
    return crc;
}

uint16_t dms_checksum(const uint8_t* mem, size_t len) {
    uint16_t sum = 0u;
    for (size_t i = 0; i < len; ++i) {
        sum = static_cast<uint16_t>(sum + mem[i]);
    }
    return sum;
}

struct BitReader {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t byte_pos = 0;
    uint32_t bit_buf = 0;
    int bit_cnt = 0;

    explicit BitReader(const uint8_t* d, size_t s) : data(d), size(s) {}

    void ensure(int n) {
        while (bit_cnt < n) {
            const uint8_t b = (byte_pos < size) ? data[byte_pos++] : 0u;
            bit_buf = (bit_buf << 8) | b;
            bit_cnt += 8;
        }
    }

    uint32_t peek(int n) {
        if (n <= 0) return 0u;
        ensure(n);
        return (bit_buf >> (bit_cnt - n)) & ((1u << n) - 1u);
    }

    void drop(int n) {
        ensure(n);
        bit_cnt -= n;
    }

    uint32_t get(int n) {
        if (n <= 0) return 0u;
        ensure(n);
        const uint32_t v = (bit_buf >> (bit_cnt - n)) & ((1u << n) - 1u);
        bit_cnt -= n;
        return v;
    }
};

bool unpack_rle(const uint8_t* src, size_t src_len, uint8_t* dst, size_t dst_len) {
    size_t sp = 0;
    size_t dp = 0;
    while (dp < dst_len) {
        if (sp >= src_len) return false;
        const uint8_t a = src[sp++];
        if (a != 0x90u) {
            dst[dp++] = a;
        } else {
            if (sp >= src_len) return false;
            uint16_t n = src[sp++];
            if (n == 0u) {
                dst[dp++] = 0x90u;
            } else {
                if (sp >= src_len) return false;
                const uint8_t c = src[sp++];
                if (n == 0xFFu) {
                    if (sp + 1u >= src_len) return false;
                    n = static_cast<uint16_t>((static_cast<uint16_t>(src[sp]) << 8) | src[sp + 1u]);
                    sp += 2u;
                }
                if (dp + n > dst_len) return false;
                std::memset(dst + dp, c, n);
                dp += n;
            }
        }
    }
    return true;
}

struct DmsDecoderState {
    std::array<uint8_t, 0x4000> text{};
    uint16_t quick_loc = 0;
    uint16_t medium_loc = 0;
    uint16_t deep_loc = 0;
    uint16_t heavy_loc = 0;

    // Deep adaptive Huffman state (627 symbols, 1253 nodes)
    static constexpr int DEEP_N = 314;
    static constexpr int DEEP_T = DEEP_N * 2 - 1;
    std::array<uint16_t, DEEP_T + 1> freq{};
    std::array<int16_t, DEEP_T + 1> prnt{};
    std::array<int16_t, DEEP_T> son{};
    bool deep_initialized = false;

    // Heavy Huffman tables
    std::array<uint16_t, 512> c_table{};
    std::array<uint8_t, 512> c_len{};
    std::array<uint16_t, 32> pt_table{};
    std::array<uint8_t, 32> pt_len{};
    std::array<uint16_t, 4096> heavy_c_table{};
    std::array<uint16_t, 256> heavy_p_table{};
    std::array<uint16_t, 1020> left_node{};
    std::array<uint16_t, 1020> right_node{};
    std::array<uint16_t, 64> p_left_node{};
    std::array<uint16_t, 64> p_right_node{};
    int heavy_c_n = 510;
    int heavy_p_n = 32;
    uint16_t heavy_last_len = 0;
    bool heavy_initialized = false;

    void reset_text() {
        text.fill(0u);
        quick_loc = 0xFBu;
        medium_loc = 0x3FBEu;
        deep_loc = 0x3FC4u;
        heavy_loc = 0u;
    }

    bool unpack_quick(const uint8_t* src, size_t src_len, uint8_t* dst, size_t dst_len) {
        BitReader br(src, src_len);
        size_t dp = 0;
        while (dp < dst_len) {
            if (br.get(1) != 0u) {
                const uint8_t b = static_cast<uint8_t>(br.get(8));
                dst[dp++] = b;
                text[quick_loc & 0xFFu] = b;
                quick_loc = static_cast<uint16_t>((quick_loc + 1u) & 0xFFu);
            } else {
                const uint32_t j = br.get(2) + 2u;
                uint16_t i = static_cast<uint16_t>((quick_loc - br.get(8) - 1u) & 0xFFu);
                for (uint32_t k = 0; k < j && dp < dst_len; ++k) {
                    const uint8_t b = text[i & 0xFFu];
                    dst[dp++] = b;
                    text[quick_loc & 0xFFu] = b;
                    quick_loc = static_cast<uint16_t>((quick_loc + 1u) & 0xFFu);
                    i = static_cast<uint16_t>((i + 1u) & 0xFFu);
                }
            }
        }
        return true;
    }

    static uint8_t medium_d_code(uint8_t idx) {
        static constexpr std::array<uint8_t, 256> kDCode = {
            0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
            0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
            0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,
            0x02,0x02,0x02,0x02,0x02,0x02,0x02,0x02,0x02,0x02,0x02,0x02,0x02,0x02,0x02,0x02,
            0x03,0x03,0x03,0x03,0x03,0x03,0x03,0x03,0x03,0x03,0x03,0x03,0x03,0x03,0x03,0x03,
            0x04,0x04,0x04,0x04,0x04,0x04,0x04,0x04,0x05,0x05,0x05,0x05,0x05,0x05,0x05,0x05,
            0x06,0x06,0x06,0x06,0x06,0x06,0x06,0x06,0x07,0x07,0x07,0x07,0x07,0x07,0x07,0x07,
            0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x09,0x09,0x09,0x09,0x09,0x09,0x09,0x09,
            0x0A,0x0A,0x0A,0x0A,0x0A,0x0A,0x0A,0x0A,0x0B,0x0B,0x0B,0x0B,0x0B,0x0B,0x0B,0x0B,
            0x0C,0x0C,0x0C,0x0C,0x0D,0x0D,0x0D,0x0D,0x0E,0x0E,0x0E,0x0E,0x0F,0x0F,0x0F,0x0F,
            0x10,0x10,0x10,0x10,0x11,0x11,0x11,0x11,0x12,0x12,0x12,0x12,0x13,0x13,0x13,0x13,
            0x14,0x14,0x14,0x14,0x15,0x15,0x15,0x15,0x16,0x16,0x16,0x16,0x17,0x17,0x17,0x17,
            0x18,0x18,0x19,0x19,0x1A,0x1A,0x1B,0x1B,0x1C,0x1C,0x1D,0x1D,0x1E,0x1E,0x1F,0x1F,
            0x20,0x20,0x21,0x21,0x22,0x22,0x23,0x23,0x24,0x24,0x25,0x25,0x26,0x26,0x27,0x27,
            0x28,0x28,0x29,0x29,0x2A,0x2A,0x2B,0x2B,0x2C,0x2C,0x2D,0x2D,0x2E,0x2E,0x2F,0x2F,
            0x30,0x31,0x32,0x33,0x34,0x35,0x36,0x37,0x38,0x39,0x3A,0x3B,0x3C,0x3D,0x3E,0x3F
        };
        return kDCode[idx];
    }

    static uint8_t medium_d_len(uint8_t idx) {
        static constexpr std::array<uint8_t, 256> kDLen = {
            3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
            3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
            4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,
            4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,
            4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,
            5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
            5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
            5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
            5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
            6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,
            6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,
            6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,
            7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,
            7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,
            7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,
            8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8
        };
        return kDLen[idx];
    }

    bool unpack_medium(const uint8_t* src, size_t src_len, uint8_t* dst, size_t dst_len) {
        BitReader br(src, src_len);
        size_t dp = 0;
        while (dp < dst_len) {
            if (br.get(1) != 0u) {
                const uint8_t b = static_cast<uint8_t>(br.get(8));
                dst[dp++] = b;
                text[medium_loc & 0x3FFFu] = b;
                medium_loc = static_cast<uint16_t>((medium_loc + 1u) & 0x3FFFu);
            } else {
                uint8_t c = static_cast<uint8_t>(br.get(8));
                const uint32_t j = static_cast<uint32_t>(medium_d_code(c)) + 3u;
                const int u = static_cast<int>(medium_d_len(c));
                c = static_cast<uint8_t>((static_cast<uint32_t>(c) << u) | br.get(u));
                const uint16_t dist = static_cast<uint16_t>((static_cast<uint32_t>(medium_d_code(c)) << 6) | (c & 0x3Fu));
                uint16_t i = static_cast<uint16_t>((medium_loc - dist - 1u) & 0x3FFFu);
                for (uint32_t k = 0; k < j && dp < dst_len; ++k) {
                    const uint8_t b = text[i & 0x3FFFu];
                    dst[dp++] = b;
                    text[medium_loc & 0x3FFFu] = b;
                    medium_loc = static_cast<uint16_t>((medium_loc + 1u) & 0x3FFFu);
                    i = static_cast<uint16_t>((i + 1u) & 0x3FFFu);
                }
            }
        }
        return true;
    }

    void init_deep_huff() {
        int i = 0;
        for (; i < DEEP_N; ++i) {
            freq[i] = 1u;
            son[i] = static_cast<int16_t>(i + DEEP_T);
            prnt[i + DEEP_T] = static_cast<int16_t>(i);
        }
        i = 0;
        int j = DEEP_N;
        while (j < DEEP_T) {
            freq[j] = static_cast<uint16_t>(freq[i] + freq[i + 1]);
            son[j] = static_cast<int16_t>(i);
            prnt[i] = static_cast<int16_t>(j);
            prnt[i + 1] = static_cast<int16_t>(j);
            i += 2;
            ++j;
        }
        freq[DEEP_T] = 0xFFFFu;
        prnt[DEEP_T - 1] = 0;
        deep_initialized = true;
    }

    void reconst_deep() {
        int j = 0;
        for (int i = 0; i < DEEP_T; ++i) {
            if (son[i] >= DEEP_T) {
                freq[j] = static_cast<uint16_t>((freq[i] + 1u) / 2u);
                son[j] = son[i];
                ++j;
            }
        }
        int i = 0;
        j = DEEP_N;
        for (; j < DEEP_T; i += 2, ++j) {
            const uint16_t f = static_cast<uint16_t>(freq[i] + freq[i + 1]);
            freq[j] = f;
            int k = j - 1;
            while (k >= 0 && f < freq[k]) --k;
            ++k;
            const int l = (j - k);
            for (int m = l - 1; m >= 0; --m) {
                freq[k + 1 + m] = freq[k + m];
                son[k + 1 + m] = son[k + m];
            }
            freq[k] = f;
            son[k] = static_cast<int16_t>(i);
        }
        for (int idx = 0; idx < DEEP_T; ++idx) {
            const int k = son[idx];
            if (k >= DEEP_T) {
                prnt[k] = static_cast<int16_t>(idx);
            } else {
                prnt[k] = static_cast<int16_t>(idx);
                prnt[k + 1] = static_cast<int16_t>(idx);
            }
        }
    }

    void update_deep(int c) {
        if (freq[DEEP_T - 1] == 0x8000u) {
            reconst_deep();
        }
        int node = prnt[c + DEEP_T];
        do {
            freq[node] = static_cast<uint16_t>(freq[node] + 1u);
            const uint16_t f = freq[node];
            int l = node + 1;
            if (f > freq[l]) {
                while (f > freq[l + 1]) ++l;
                freq[node] = freq[l];
                freq[l] = f;
                const int i = son[node];
                prnt[i] = static_cast<int16_t>(l);
                if (i < DEEP_T) prnt[i + 1] = static_cast<int16_t>(l);
                const int j = son[l];
                son[l] = static_cast<int16_t>(i);
                prnt[j] = static_cast<int16_t>(node);
                if (j < DEEP_T) prnt[j + 1] = static_cast<int16_t>(node);
                son[node] = static_cast<int16_t>(j);
                node = l;
            }
            node = prnt[node];
        } while (node != 0);
    }

    uint16_t decode_deep_char(BitReader& br) {
        int c = son[DEEP_T - 1];
        while (c < DEEP_T) {
            c += static_cast<int>(br.get(1));
            c = son[c];
        }
        c -= DEEP_T;
        update_deep(c);
        return static_cast<uint16_t>(c);
    }

    uint16_t decode_deep_pos(BitReader& br) {
        const uint8_t i = static_cast<uint8_t>(br.get(8));
        const uint16_t hi = static_cast<uint16_t>(medium_d_code(i)) << 6;
        int j = static_cast<int>(medium_d_len(i)) - 2;
        uint8_t low = i;
        while (j-- > 0) {
            low = static_cast<uint8_t>((low << 1) | br.get(1));
        }
        return static_cast<uint16_t>(hi | (low & 0x3Fu));
    }

    bool unpack_deep(const uint8_t* src, size_t src_len, uint8_t* dst, size_t dst_len) {
        if (!deep_initialized) init_deep_huff();
        BitReader br(src, src_len);
        size_t dp = 0;
        while (dp < dst_len) {
            const uint16_t c = decode_deep_char(br);
            if (c < 256u) {
                const uint8_t b = static_cast<uint8_t>(c);
                dst[dp++] = b;
                text[deep_loc & 0x3FFFu] = b;
                deep_loc = static_cast<uint16_t>((deep_loc + 1u) & 0x3FFFu);
            } else {
                const uint32_t j = static_cast<uint32_t>(c - 256u + 3u);
                const uint16_t dist = decode_deep_pos(br);
                uint16_t i = static_cast<uint16_t>((deep_loc - dist - 1u) & 0x3FFFu);
                for (uint32_t k = 0; k < j && dp < dst_len; ++k) {
                    const uint8_t b = text[i & 0x3FFFu];
                    dst[dp++] = b;
                    text[deep_loc & 0x3FFFu] = b;
                    deep_loc = static_cast<uint16_t>((deep_loc + 1u) & 0x3FFFu);
                    i = static_cast<uint16_t>((i + 1u) & 0x3FFFu);
                }
            }
        }
        return true;
    }

    bool make_table(int nchar, const uint8_t* bitlen, int tablebits, uint16_t* table,
                    uint16_t* lnode, uint16_t* rnode, uint16_t max_nodes) {
        std::array<uint16_t, 17> count{};
        std::array<uint16_t, 17> weight{};
        std::array<uint16_t, 18> start{};

        for (int i = 0; i < nchar; ++i) {
            if (bitlen[i] > 16u) return false;
            count[bitlen[i]]++;
        }
        start[1] = 0u;
        for (int i = 1; i <= 16; ++i) {
            start[i + 1] = static_cast<uint16_t>(start[i] + (count[i] << (16 - i)));
        }
        if (start[17] != 0u) return false;

        const int jutbits = 16 - tablebits;
        for (int i = 1; i <= tablebits; ++i) {
            start[i] >>= jutbits;
            weight[i] = static_cast<uint16_t>(1u << (tablebits - i));
        }
        for (int i = tablebits + 1; i <= 16; ++i) {
            weight[i] = static_cast<uint16_t>(1u << (16 - i));
        }

        uint16_t i = start[tablebits + 1] >> jutbits;
        if (i != 0u) {
            const uint16_t k = static_cast<uint16_t>(1u << tablebits);
            while (i != k) table[i++] = 0u;
        }

        uint16_t avail = static_cast<uint16_t>(nchar);
        const uint16_t mask = static_cast<uint16_t>(1u << (15 - tablebits));

        for (int ch = 0; ch < nchar; ++ch) {
            const int len = bitlen[ch];
            if (len == 0) continue;
            const uint16_t nextcode = static_cast<uint16_t>(start[len] + weight[len]);
            if (len <= tablebits) {
                for (uint16_t idx = start[len]; idx < nextcode; ++idx) {
                    table[idx] = static_cast<uint16_t>(ch);
                }
            } else {
                uint16_t k = start[len];
                uint16_t* p = &table[k >> jutbits];
                int l = len - tablebits;
                while (l != 0) {
                    if (*p == 0u) {
                        if (avail >= max_nodes) return false;
                        rnode[avail] = 0u;
                        lnode[avail] = 0u;
                        *p = avail++;
                    }
                    p = (k & mask) ? &rnode[*p] : &lnode[*p];
                    k <<= 1;
                    --l;
                }
                *p = static_cast<uint16_t>(ch);
            }
            start[len] = nextcode;
        }
        return true;
    }

    bool read_heavy_tree_c(BitReader& br) {
        const int n = static_cast<int>(br.get(9));
        if (n <= 0 || n > 510) return false;
        heavy_c_n = n;
        c_len.fill(0u);
        for (int i = 0; i < n; ++i) {
            c_len[i] = static_cast<uint8_t>(br.get(5));
        }
        return make_table(n, c_len.data(), 12, heavy_c_table.data(), left_node.data(), right_node.data(), 1020u);
    }

    bool read_heavy_tree_p(BitReader& br) {
        const int n = static_cast<int>(br.get(5));
        if (n <= 0 || n > 32) return false;
        heavy_p_n = n;
        pt_len.fill(0u);
        for (int i = 0; i < n; ++i) {
            pt_len[i] = static_cast<uint8_t>(br.get(4));
        }
        return make_table(n, pt_len.data(), 8, heavy_p_table.data(), p_left_node.data(), p_right_node.data(), 64u);
    }

    uint16_t decode_heavy_c(BitReader& br) {
        uint16_t j = heavy_c_table[br.peek(12)];
        if (j < static_cast<uint16_t>(heavy_c_n)) {
            br.drop(c_len[j]);
        } else {
            br.drop(12);
            do {
                j = (br.get(1) != 0u) ? right_node[j] : left_node[j];
            } while (j >= static_cast<uint16_t>(heavy_c_n));
        }
        return j;
    }

    uint16_t decode_heavy_p(BitReader& br) {
        uint16_t j = heavy_p_table[br.peek(8)];
        if (j < static_cast<uint16_t>(heavy_p_n)) {
            br.drop(pt_len[j]);
        } else {
            br.drop(8);
            do {
                j = (br.get(1) != 0u) ? p_right_node[j] : p_left_node[j];
            } while (j >= static_cast<uint16_t>(heavy_p_n));
        }
        return j;
    }

    bool unpack_heavy(const uint8_t* src, size_t src_len, uint8_t* dst, size_t dst_len, uint16_t flags) {
        BitReader br(src, src_len);
        const uint16_t np = (flags & 8u) ? 14u : 13u;
        const uint16_t mask = (flags & 8u) ? 0x3FFFu : 0x1FFFu;

        if ((flags & 2u) != 0u || !heavy_initialized) {
            if (!read_heavy_tree_c(br)) return false;
            if (!read_heavy_tree_p(br)) return false;
            heavy_initialized = true;
        }

        size_t dp = 0;
        while (dp < dst_len) {
            const uint16_t c = decode_heavy_c(br);
            if (c < 256u) {
                const uint8_t b = static_cast<uint8_t>(c);
                dst[dp++] = b;
                text[heavy_loc & mask] = b;
                heavy_loc = static_cast<uint16_t>((heavy_loc + 1u) & mask);
            } else {
                const uint32_t j = static_cast<uint32_t>(c - 256u + 3u);
                uint16_t i = decode_heavy_p(br);
                if (i == np) {
                    i = heavy_last_len;
                } else {
                    if (i > 1u) {
                        i = static_cast<uint16_t>((1u << (i - 1u)) | br.get(static_cast<int>(i - 1u)));
                    }
                    heavy_last_len = i;
                }
                uint16_t pos = static_cast<uint16_t>((heavy_loc - i - 1u) & mask);
                for (uint32_t k = 0; k < j && dp < dst_len; ++k) {
                    const uint8_t b = text[pos & mask];
                    dst[dp++] = b;
                    text[heavy_loc & mask] = b;
                    heavy_loc = static_cast<uint16_t>((heavy_loc + 1u) & mask);
                    pos = static_cast<uint16_t>((pos + 1u) & mask);
                }
            }
        }
        return true;
    }
};

}  // namespace

bool decode_dms(const uint8_t* data, size_t size, std::vector<uint8_t>& out_adf) {
    if (!is_dms_data(data, size)) return false;

    const uint16_t hdr_crc = read_be16(data + 54u);
    if (dms_crc16(data + 4u, 50u) != hdr_crc) {
        return false;
    }

    const uint32_t info = read_be32(data + 4u);
    // Bit 1 of info indicates encrypted DMS (requires password)
    if ((info & 0x02u) != 0u) {
        return false;
    }

    out_adf.assign(FloppyDrive::ADF_SIZE, 0u);
    DmsDecoderState state;
    state.reset_text();

    std::vector<uint8_t> inter(kDmsTrackBytes);
    std::vector<uint8_t> track_buf(kDmsTrackBytes);
    size_t pos = 56u;
    bool any_track = false;

    while (pos + 20u <= size) {
        if (data[pos] != 'T' || data[pos + 1u] != 'R') {
            break;
        }
        const uint16_t trk_crc = read_be16(data + pos + 18u);
        if (dms_crc16(data + pos, 18u) != trk_crc) {
            out_adf.clear();
            return false;
        }

        const uint16_t track_num = read_be16(data + pos + 2u);
        const uint16_t flags = data[pos + 12u];
        const uint16_t pklen1 = read_be16(data + pos + 6u);
        const uint16_t pklen2 = read_be16(data + pos + 8u);
        const uint16_t unpklen = read_be16(data + pos + 10u);
        const uint8_t cmode = data[pos + 13u];
        const uint16_t usum = read_be16(data + pos + 14u);
        const uint16_t dcrc = read_be16(data + pos + 16u);
        pos += 20u;

        if (pos + pklen1 > size) {
            out_adf.clear();
            return false;
        }

        const uint8_t* src = data + pos;
        pos += pklen1;

        if (track_num >= 80u) {
            continue;  // Banner / FILE_ID.DIZ / non-cylinder chunk
        }
        if (unpklen == 0u || unpklen > kDmsTrackBytes || pklen2 > kDmsTrackBytes) {
            out_adf.clear();
            return false;
        }

        bool ok = false;
        switch (cmode) {
            case 0:  // NOCOMP
                if (pklen1 >= unpklen) {
                    std::memcpy(track_buf.data(), src, unpklen);
                    ok = true;
                }
                break;
            case 1:  // SIMPLE (RLE)
                ok = unpack_rle(src, pklen1, track_buf.data(), unpklen);
                break;
            case 2:  // QUICK
                ok = state.unpack_quick(src, pklen1, track_buf.data(), unpklen);
                break;
            case 3:  // MEDIUM
                if (pklen2 > 0u && state.unpack_medium(src, pklen1, inter.data(), pklen2)) {
                    ok = unpack_rle(inter.data(), pklen2, track_buf.data(), unpklen);
                }
                break;
            case 4:  // DEEP
                if (pklen2 > 0u && state.unpack_deep(src, pklen1, inter.data(), pklen2)) {
                    ok = unpack_rle(inter.data(), pklen2, track_buf.data(), unpklen);
                }
                break;
            case 5:  // HEAVY1
                ok = state.unpack_heavy(src, pklen1, track_buf.data(), unpklen, flags);
                break;
            case 6:  // HEAVY2
                if ((flags & 4u) != 0u) {
                    if (pklen2 > 0u && state.unpack_heavy(src, pklen1, inter.data(), pklen2, flags | 8u)) {
                        ok = unpack_rle(inter.data(), pklen2, track_buf.data(), unpklen);
                    }
                } else {
                    ok = state.unpack_heavy(src, pklen1, track_buf.data(), unpklen, flags | 8u);
                }
                break;
            default:
                ok = false;
                break;
        }

        if (!ok || dms_checksum(track_buf.data(), unpklen) != usum || dms_crc16(src, pklen1) != dcrc) {
            out_adf.clear();
            return false;
        }

        const size_t dst_off = static_cast<size_t>(track_num) * kDmsTrackBytes;
        if (dst_off + unpklen <= out_adf.size()) {
            std::memcpy(out_adf.data() + dst_off, track_buf.data(), unpklen);
            any_track = true;
        }
    }

    if (!any_track) {
        out_adf.clear();
        return false;
    }
    return true;
}

namespace {

uint32_t ipf_read_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

uint32_t ipf_crc32(const uint8_t* data, size_t len, bool zero_crc_field = false) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        const uint8_t b = (zero_crc_field && i >= 8u && i < 12u) ? 0u : data[i];
        crc ^= b;
        for (int k = 0; k < 8; ++k) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

void ipf_push_bit(std::vector<uint8_t>& bits, uint8_t bit) {
    bits.push_back(bit & 1u);
}

void ipf_push_mfm_byte(std::vector<uint8_t>& bits, uint8_t mfm_byte, uint8_t& prev_data_bit) {
    for (int i = 7; i >= 0; --i) {
        ipf_push_bit(bits, (mfm_byte >> i) & 1u);
    }
    prev_data_bit = mfm_byte & 1u;
}

void ipf_encode_data_byte(std::vector<uint8_t>& bits, uint8_t data_byte, uint8_t& prev_data_bit) {
    for (int i = 7; i >= 0; --i) {
        const uint8_t d = (data_byte >> i) & 1u;
        const uint8_t c = (prev_data_bit == 0 && d == 0) ? 1u : 0u;
        ipf_push_bit(bits, c);
        ipf_push_bit(bits, d);
        prev_data_bit = d;
    }
}

struct IpfImgeRecord {
    uint32_t track = 0;
    uint32_t side = 0;
    uint32_t density = 2;
    uint32_t start_bit_pos = 0;
    uint32_t track_bits = 0;
    uint32_t block_count = 0;
    uint32_t track_flags = 0;
    uint32_t data_key = 0;
};

struct IpfDataRecord {
    uint32_t data_key = 0;
    uint32_t data_len = 0;
    size_t payload_off = 0;
};

}  // namespace

bool is_ipf_data(const uint8_t* data, size_t size) {
    return data && size >= 12u &&
           data[0] == 'C' && data[1] == 'A' && data[2] == 'P' && data[3] == 'S';
}

bool decode_ipf(const uint8_t* data, size_t size, std::vector<IpfTrack>& out_tracks) {
    out_tracks.clear();
    if (!is_ipf_data(data, size)) return false;

    std::vector<IpfImgeRecord> images;
    std::vector<IpfDataRecord> data_records;

    size_t pos = 0;
    bool seen_caps = false;
    while (pos + 12u <= size) {
        const uint8_t* rec = data + pos;
        const uint32_t rec_len = ipf_read_be32(rec + 4u);
        const uint32_t rec_crc = ipf_read_be32(rec + 8u);
        if (rec_len < 12u || pos + rec_len > size) {
            return false;
        }
        if (ipf_crc32(rec, rec_len, true) != rec_crc) {
            return false;
        }

        if (std::memcmp(rec, "CAPS", 4) == 0) {
            seen_caps = true;
        } else if (std::memcmp(rec, "IMGE", 4) == 0 && rec_len >= 68u) {
            IpfImgeRecord im;
            im.track = ipf_read_be32(rec + 12u);
            im.side = ipf_read_be32(rec + 16u);
            im.density = ipf_read_be32(rec + 20u);
            im.start_bit_pos = ipf_read_be32(rec + 36u);
            im.track_bits = ipf_read_be32(rec + 48u);
            im.block_count = ipf_read_be32(rec + 52u);
            im.track_flags = ipf_read_be32(rec + 60u);
            im.data_key = ipf_read_be32(rec + 64u);
            images.push_back(im);
        } else if (std::memcmp(rec, "DATA", 4) == 0 && rec_len >= 28u) {
            const uint32_t dlen = ipf_read_be32(rec + 12u);
            const uint32_t dcrc = ipf_read_be32(rec + 20u);
            const uint32_t dkey = ipf_read_be32(rec + 24u);
            const size_t payload_off = pos + rec_len;
            if (payload_off + dlen > size) {
                return false;
            }
            if (dlen > 0u && ipf_crc32(data + payload_off, dlen, false) != dcrc) {
                return false;
            }
            data_records.push_back(IpfDataRecord{dkey, dlen, payload_off});
            pos += dlen;
        }
        pos += rec_len;
    }

    if (!seen_caps || images.empty()) return false;

    for (const auto& im : images) {
        if (im.track >= 84u || im.side > 1u) continue;

        const IpfDataRecord* drec = nullptr;
        for (const auto& dr : data_records) {
            if (dr.data_key == im.data_key) {
                drec = &dr;
                break;
            }
        }
        if (!drec || static_cast<uint64_t>(im.block_count) * 32ull > drec->data_len) continue;

        const uint8_t* payload = data + drec->payload_off;
        const size_t plen = drec->data_len;

        constexpr uint32_t kMaxIpfTrackBits = 512000u;
        std::vector<uint8_t> track_bits;
        track_bits.reserve(std::min<uint32_t>(std::max<uint32_t>(im.track_bits, 100400u), kMaxIpfTrackBits));
        uint8_t prev_data_bit = 0;

        for (uint32_t b = 0; b < im.block_count; ++b) {
            const uint8_t* blk = payload + b * 32u;
            const uint32_t blk_data_bits = ipf_read_be32(blk + 0u);
            const uint32_t blk_gap_bits = ipf_read_be32(blk + 4u);
            const uint32_t blk_enc = ipf_read_be32(blk + 16u);
            const uint32_t blk_flags = ipf_read_be32(blk + 20u);
            const uint32_t gap_default = ipf_read_be32(blk + 24u);
            const uint32_t data_off = ipf_read_be32(blk + 28u);

            const size_t bits_before_blk = track_bits.size();
            const bool count_in_bits = (blk_enc == 2u) && ((blk_flags & 0x04u) != 0u);

            if (data_off < plen) {
                size_t sp = data_off;
                while (sp < plen) {
                    const uint8_t hdr = payload[sp++];
                    if (hdr == 0u) break;
                    const uint8_t ctype = hdr & 0x1Fu;
                    const uint8_t sz_bytes = (hdr >> 5) & 0x07u;
                    if (sp + sz_bytes > plen) break;
                    uint32_t count = 0;
                    for (uint8_t k = 0; k < sz_bytes; ++k) {
                        count = (count << 8) | payload[sp++];
                    }
                    const uint64_t byte_len64 = count_in_bits ? ((static_cast<uint64_t>(count) + 7ull) / 8ull) : static_cast<uint64_t>(count);
                    const uint64_t total_bits64 = count_in_bits ? static_cast<uint64_t>(count) : (byte_len64 * 8ull);
                    if (total_bits64 > kMaxIpfTrackBits) break;
                    const uint32_t byte_len = static_cast<uint32_t>(byte_len64);
                    const uint32_t total_bits = static_cast<uint32_t>(total_bits64);

                    if (ctype == 1u || ctype == 4u) {
                        // Sync (1) or Raw MFM (4)
                        if (byte_len > plen - sp) break;
                        for (uint32_t bi = 0; bi < total_bits; ++bi) {
                            const uint8_t byte_v = payload[sp + (bi / 8u)];
                            const uint8_t bit = (byte_v >> (7u - (bi & 7u))) & 1u;
                            ipf_push_bit(track_bits, bit);
                            prev_data_bit = bit;
                        }
                        sp += byte_len;
                    } else if (ctype == 2u) {
                        // Data (2): plain bytes to be MFM-encoded
                        if (byte_len > plen - sp) break;
                        for (uint32_t i = 0; i < byte_len; ++i) {
                            ipf_encode_data_byte(track_bits, payload[sp + i], prev_data_bit);
                        }
                        sp += byte_len;
                    } else if (ctype == 3u) {
                        // Gap (3)
                        const uint8_t fill = static_cast<uint8_t>(gap_default & 0xFFu);
                        for (uint32_t bi = 0; bi < total_bits; ++bi) {
                            const uint8_t bit = (fill >> (7u - (bi & 7u))) & 1u;
                            ipf_push_bit(track_bits, bit);
                            prev_data_bit = bit;
                        }
                    } else if (ctype == 5u) {
                        // Fuzzy / weak bits (5) — pseudo-random weak-bit pattern
                        uint32_t prng = static_cast<uint32_t>((total_bits * 0x9E3779B9u) ^ (b * 0x85EBCA6Bu) ^ 0xC2B2AE35u);
                        if (prng == 0u) prng = 0x12345678u;
                        for (uint32_t bi = 0; bi < total_bits; ++bi) {
                            prng ^= prng << 13;
                            prng ^= prng >> 17;
                            prng ^= prng << 5;
                            const uint8_t bit = static_cast<uint8_t>(prng & 1u);
                            ipf_push_bit(track_bits, bit);
                            prev_data_bit = bit;
                        }
                    } else {
                        break;
                    }
                }
            }

            // Ensure block reaches expected data_bits + gap_bits
            const size_t target_blk_bits = static_cast<size_t>(blk_data_bits) + static_cast<size_t>(blk_gap_bits);
            while (track_bits.size() - bits_before_blk < target_blk_bits) {
                ipf_push_mfm_byte(track_bits, 0xAAu, prev_data_bit);
            }
            if (target_blk_bits > 0u && track_bits.size() - bits_before_blk > target_blk_bits) {
                track_bits.resize(bits_before_blk + target_blk_bits);
            }
        }

        if (im.track_bits > 0u) {
            while (track_bits.size() < im.track_bits) {
                ipf_push_mfm_byte(track_bits, 0xAAu, prev_data_bit);
            }
            track_bits.resize(im.track_bits);
        }
        if (track_bits.size() < 32u) continue;

        const size_t nbits = track_bits.size();
        const size_t start_rot = (im.start_bit_pos % nbits);
        const size_t num_words = (nbits + 15u) / 16u;

        // 1 revolution = 200ms = 1,418,758 CPU cycles at 7.09379 MHz (~113 cycles per MFM byte).
        const double byte_cycles_f = 1418758.0 / (static_cast<double>(num_words) * 2.0);
        const uint8_t byte_cycles = static_cast<uint8_t>(
            std::clamp<uint32_t>(static_cast<uint32_t>(byte_cycles_f + 0.5), 80u, 180u));

        IpfTrack out;
        out.track = static_cast<uint8_t>(im.track);
        out.side = static_cast<uint8_t>(im.side);
        out.track_bits = static_cast<uint32_t>(nbits);
        out.mfm_words.resize(num_words);
        out.byte_cycles.assign(num_words, byte_cycles);

        for (size_t w = 0; w < num_words; ++w) {
            uint16_t word = 0;
            for (size_t k = 0; k < 16u; ++k) {
                const size_t idx = (start_rot + w * 16u + k) % nbits;
                word = static_cast<uint16_t>((word << 1) | track_bits[idx]);
            }
            out.mfm_words[w] = word;
        }
        if ((nbits & 15u) != 0u) {
            out.raw_bits.resize(nbits);
            for (size_t i = 0; i < nbits; ++i) {
                out.raw_bits[i] = track_bits[(start_rot + i) % nbits];
            }
        }
        out_tracks.push_back(std::move(out));
    }

    return !out_tracks.empty();
}

}  // namespace amiga
