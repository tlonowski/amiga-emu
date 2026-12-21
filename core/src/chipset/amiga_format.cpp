#include "amiga/amiga_format.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <vector>

#include <fcntl.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <TargetConditionals.h>
#if TARGET_OS_OSX
#include <sys/disk.h>
#include <sys/ioctl.h>
#endif
#endif

namespace amiga {

namespace {

void wr_be32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[3] = static_cast<uint8_t>(v & 0xFFu);
}

uint32_t rd_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

void compute_amigados_days_mins_ticks(uint32_t& days, uint32_t& mins, uint32_t& ticks) {
    const std::time_t now = std::time(nullptr);
    // AmigaDOS epoch: 1978-01-01 00:00:00 UTC (2922 days after Unix epoch 1970-01-01)
    const int64_t unix_sec = static_cast<int64_t>(now);
    const int64_t amiga_sec = std::max<int64_t>(0, unix_sec - 252460800LL);
    days = static_cast<uint32_t>(amiga_sec / 86400LL);
    const uint32_t rem = static_cast<uint32_t>(amiga_sec % 86400LL);
    mins = rem / 60u;
    ticks = (rem % 60u) * 50u;
}

uint32_t rdb_checksum(const uint8_t* blk512, uint32_t num_longs) {
    uint32_t sum = 0;
    for (uint32_t i = 0; i < num_longs; ++i) {
        if (i == 2u) continue;
        sum += rd_be32(blk512 + i * 4u);
    }
    return static_cast<uint32_t>(-static_cast<int32_t>(sum));
}

uint32_t fs_block_checksum(const uint8_t* blk512, uint32_t csum_long_idx) {
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 128u; ++i) {
        if (i == csum_long_idx) continue;
        sum += rd_be32(blk512 + i * 4u);
    }
    return static_cast<uint32_t>(-static_cast<int32_t>(sum));
}

void write_bootblock(uint8_t* bb1024, uint32_t dostype, uint32_t root_blk) {
    std::memset(bb1024, 0, 1024);
    wr_be32(bb1024 + 0, dostype);
    wr_be32(bb1024 + 8, root_blk);
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 256u; ++i) {
        if (i == 1u) continue;
        const uint32_t w = rd_be32(bb1024 + i * 4u);
        const uint32_t prev = sum;
        sum += w;
        if (sum < prev) ++sum;
    }
    wr_be32(bb1024 + 4, ~sum);
}

void write_root_block(uint8_t* blk512,
                      const std::string& vol_name,
                      const std::vector<uint32_t>& bm_pages,
                      uint32_t bm_ext_blk) {
    std::memset(blk512, 0, 512);
    wr_be32(blk512 + 0, 2u);            // T_HEADER
    wr_be32(blk512 + 12, 72u);          // ht_size
    wr_be32(blk512 + 312, 0xFFFFFFFFu); // bm_flag = valid (-1)

    const size_t inline_pages = std::min<size_t>(bm_pages.size(), 25u);
    for (size_t i = 0; i < inline_pages; ++i) {
        wr_be32(blk512 + 316 + i * 4u, bm_pages[i]);
    }
    wr_be32(blk512 + 416, bm_ext_blk);  // bm_ext

    uint32_t days = 0, mins = 0, ticks = 0;
    compute_amigados_days_mins_ticks(days, mins, ticks);
    wr_be32(blk512 + 420, days);
    wr_be32(blk512 + 424, mins);
    wr_be32(blk512 + 428, ticks);

    std::string clean = vol_name.empty() ? "AmigaSD" : vol_name;
    if (clean.size() > 30u) clean.resize(30u);
    blk512[432] = static_cast<uint8_t>(clean.size());
    std::memcpy(blk512 + 433, clean.data(), clean.size());

    wr_be32(blk512 + 472, days);
    wr_be32(blk512 + 476, mins);
    wr_be32(blk512 + 480, ticks);
    wr_be32(blk512 + 484, days);
    wr_be32(blk512 + 488, mins);
    wr_be32(blk512 + 492, ticks);
    wr_be32(blk512 + 508, 1u);          // ST_ROOT
    wr_be32(blk512 + 20, fs_block_checksum(blk512, 5u));
}

class MediaWriter {
public:
    ~MediaWriter() { close(); }

    bool open(const std::string& path, uint64_t min_bytes, std::string* err) {
        is_dev_ = (path.rfind("/dev/", 0) == 0);
        fd_ = ::open(path.c_str(), O_RDWR | (is_dev_ ? 0 : O_CREAT), 0644);
        if (fd_ < 0) {
            if (err) *err = std::string("Cannot open ") + path + ": " + std::strerror(errno);
            return false;
        }
        if (is_dev_) {
#if defined(__APPLE__) && TARGET_OS_OSX
            uint32_t blk_sz = 512;
            uint64_t blk_cnt = 0;
            if (::ioctl(fd_, DKIOCGETBLOCKSIZE, &blk_sz) < 0 || blk_sz == 0) blk_sz = 512;
            if (::ioctl(fd_, DKIOCGETBLOCKCOUNT, &blk_cnt) < 0 || blk_cnt == 0) {
                if (err) *err = "Failed to query block device size";
                close();
                return false;
            }
            block_size_ = blk_sz;
            total_bytes_ = blk_cnt * static_cast<uint64_t>(blk_sz);
#else
            if (err) *err = "Raw block devices are only supported on macOS";
            close();
            return false;
#endif
        } else {
            const off_t cur_sz = ::lseek(fd_, 0, SEEK_END);
            total_bytes_ = (cur_sz > 0) ? static_cast<uint64_t>(cur_sz) : 0ull;
            if (total_bytes_ < min_bytes) {
                if (::ftruncate(fd_, static_cast<off_t>(min_bytes)) != 0) {
                    if (err) *err = std::string("Cannot resize image file: ") + std::strerror(errno);
                    close();
                    return false;
                }
                total_bytes_ = min_bytes;
            }
        }
        if (total_bytes_ < min_bytes) {
            if (err) *err = "Target medium is too small";
            close();
            return false;
        }
        return true;
    }

    bool write_at(uint64_t offset, const uint8_t* data, size_t len) {
        if (fd_ < 0 || offset + len > total_bytes_) return false;
        size_t done = 0;
        while (done < len) {
            const ssize_t w = ::pwrite(fd_, data + done, len - done, static_cast<off_t>(offset + done));
            if (w <= 0) return false;
            done += static_cast<size_t>(w);
        }
        return true;
    }

    bool zero_range(uint64_t offset, uint64_t len) {
        std::vector<uint8_t> zeros(64u * 1024u, 0);
        uint64_t done = 0;
        while (done < len) {
            const size_t chunk = static_cast<size_t>(std::min<uint64_t>(zeros.size(), len - done));
            if (!write_at(offset + done, zeros.data(), chunk)) return false;
            done += chunk;
        }
        return true;
    }

    uint64_t total_bytes() const { return total_bytes_; }

    void close() {
        if (fd_ >= 0) {
            ::fsync(fd_);
            ::close(fd_);
            fd_ = -1;
        }
    }

private:
    int fd_ = -1;
    bool is_dev_ = false;
    uint32_t block_size_ = 512;
    uint64_t total_bytes_ = 0;
};

void build_filesystem_metadata(MediaWriter& mw,
                               uint64_t part_byte_off,
                               uint32_t total_blocks,
                               uint32_t reserved_blocks,
                               uint32_t dostype,
                               const std::string& vol_name) {
    const uint32_t alloc_blocks = total_blocks - reserved_blocks;
    const uint32_t bits_per_bm = 127u * 32u;  // 4064 blocks per bitmap page
    const uint32_t num_bm_pages = (alloc_blocks + bits_per_bm - 1u) / bits_per_bm;
    const uint32_t root_blk = total_blocks / 2u;

    std::vector<uint32_t> bm_pages;
    bm_pages.reserve(num_bm_pages);
    for (uint32_t i = 0; i < num_bm_pages; ++i) {
        bm_pages.push_back(root_blk + 1u + i);
    }
    const uint32_t num_ext = (num_bm_pages > 25u) ? ((num_bm_pages - 25u + 126u) / 127u) : 0u;
    const uint32_t first_ext_blk = (num_ext > 0u) ? (root_blk + 1u + num_bm_pages) : 0u;

    // 1. Bootblock
    std::array<uint8_t, 1024> bb{};
    write_bootblock(bb.data(), dostype, root_blk);
    mw.write_at(part_byte_off, bb.data(), bb.size());

    // 2. RootBlock
    std::array<uint8_t, 512> root{};
    write_root_block(root.data(), vol_name, bm_pages, first_ext_blk);
    mw.write_at(part_byte_off + static_cast<uint64_t>(root_blk) * 512ull, root.data(), 512);

    // 3. Bitmap pages (bit=1 free, bit=0 allocated)
    std::vector<uint8_t> bm(512, 0xFFu);
    auto mark_used = [&](uint32_t blk) {
        if (blk < reserved_blocks || blk >= total_blocks) return;
        const uint32_t rel = blk - reserved_blocks;
        const uint32_t page = rel / bits_per_bm;
        const uint32_t in_page = rel % bits_per_bm;
        const uint32_t lw = in_page / 32u;
        const uint32_t bit = in_page % 32u;
        if (page < num_bm_pages) {
            // Handled per page below
            (void)lw;
            (void)bit;
        }
    };
    (void)mark_used;

    for (uint32_t p = 0; p < num_bm_pages; ++p) {
        std::fill(bm.begin(), bm.end(), 0xFFu);
        std::memset(bm.data(), 0, 4);  // Checksum slot
        const uint32_t page_start_rel = p * bits_per_bm;
        const uint32_t page_end_rel = std::min<uint32_t>(alloc_blocks, page_start_rel + bits_per_bm);
        // Mark out-of-range bits at end of last page as used (0)
        if (page_end_rel - page_start_rel < bits_per_bm) {
            for (uint32_t b = page_end_rel - page_start_rel; b < bits_per_bm; ++b) {
                const uint32_t lw = 1u + (b / 32u);
                const uint32_t bit = b % 32u;
                uint32_t v = rd_be32(bm.data() + lw * 4u);
                v &= ~(1u << bit);
                wr_be32(bm.data() + lw * 4u, v);
            }
        }
        auto clear_if_in_page = [&](uint32_t abs_blk) {
            if (abs_blk < reserved_blocks) return;
            const uint32_t rel = abs_blk - reserved_blocks;
            if (rel >= page_start_rel && rel < page_end_rel) {
                const uint32_t b = rel - page_start_rel;
                const uint32_t lw = 1u + (b / 32u);
                const uint32_t bit = b % 32u;
                uint32_t v = rd_be32(bm.data() + lw * 4u);
                v &= ~(1u << bit);
                wr_be32(bm.data() + lw * 4u, v);
            }
        };
        clear_if_in_page(root_blk);
        for (uint32_t bp : bm_pages) clear_if_in_page(bp);
        for (uint32_t e = 0; e < num_ext; ++e) clear_if_in_page(first_ext_blk + e);

        wr_be32(bm.data(), fs_block_checksum(bm.data(), 0u));
        mw.write_at(part_byte_off + static_cast<uint64_t>(bm_pages[p]) * 512ull, bm.data(), 512);
    }

    // 4. BitmapExtension blocks if > 25 bitmap pages
    for (uint32_t e = 0; e < num_ext; ++e) {
        std::array<uint8_t, 512> ext{};
        const size_t start_idx = 25u + static_cast<size_t>(e) * 127u;
        const size_t cnt = std::min<size_t>(127u, bm_pages.size() - start_idx);
        for (size_t i = 0; i < cnt; ++i) {
            wr_be32(ext.data() + i * 4u, bm_pages[start_idx + i]);
        }
        const uint32_t next_ext = (e + 1u < num_ext) ? (first_ext_blk + e + 1u) : 0u;
        wr_be32(ext.data() + 127u * 4u, next_ext);
        mw.write_at(part_byte_off + static_cast<uint64_t>(first_ext_blk + e) * 512ull, ext.data(), 512);
    }
}

}  // namespace

bool format_amiga_media(const std::string& path,
                        AmigaFormatMode mode,
                        const std::string& volume_name,
                        std::string* out_error) {
    const uint64_t kFloppyBytes = 80ull * 2ull * 11ull * 512ull;  // 901,120 B
    const uint64_t kMinHdBytes = 1024ull * 1024ull;                 // 1 MB minimum for RDB HD

    MediaWriter mw;
    const uint64_t min_bytes = (mode == AmigaFormatMode::HardDriveRdbFFS) ? kMinHdBytes : kFloppyBytes;
    if (!mw.open(path, min_bytes, out_error)) {
        return false;
    }

    if (mode == AmigaFormatMode::FloppyOFS || mode == AmigaFormatMode::FloppyFFS) {
        if (!mw.zero_range(0, kFloppyBytes)) {
            if (out_error) *out_error = "Failed to erase floppy sectors";
            return false;
        }
        const uint32_t dostype = (mode == AmigaFormatMode::FloppyFFS) ? 0x444F5301u : 0x444F5300u;
        build_filesystem_metadata(mw, 0, 1760u, 2u, dostype, volume_name);
        return true;
    }

    // HardDriveRdbFFS: cap partition to 2 GiB (4,194,304 sectors) for universal KS 1.3-3.1 FFS safety
    const uint64_t max_hd_bytes = 2ull * 1024ull * 1024ull * 1024ull;
    const uint64_t usable_bytes = std::min<uint64_t>(mw.total_bytes(), max_hd_bytes);
    const uint32_t sectors_per_cyl = 32u;  // 16 KB/cyl
    const uint32_t total_cyls = static_cast<uint32_t>(usable_bytes / (sectors_per_cyl * 512ull));
    if (total_cyls < 8u) {
        if (out_error) *out_error = "Drive too small for RDB partition";
        return false;
    }
    const uint32_t low_cyl = 2u;
    const uint32_t high_cyl = total_cyls - 1u;
    const uint32_t part_blocks = (high_cyl - low_cyl + 1u) * sectors_per_cyl;
    const uint64_t part_byte_off = static_cast<uint64_t>(low_cyl) * sectors_per_cyl * 512ull;

    // Erase RDB area (cylinders 0..1) and partition metadata region
    if (!mw.zero_range(0, part_byte_off + 4096ull)) {
        if (out_error) *out_error = "Failed to clear RDB sectors";
        return false;
    }

    // Sector 0: RDSK
    std::array<uint8_t, 512> rdsk{};
    std::memcpy(rdsk.data(), "RDSK", 4);
    wr_be32(rdsk.data() + 4, 64u);          // size in longs
    wr_be32(rdsk.data() + 12, 7u);          // host_id
    wr_be32(rdsk.data() + 16, 512u);        // block_bytes
    wr_be32(rdsk.data() + 20, 0x17u);       // flags
    wr_be32(rdsk.data() + 24, 0xFFFFFFFFu); // bad_block_list
    wr_be32(rdsk.data() + 28, 1u);          // partition_list -> sector 1
    wr_be32(rdsk.data() + 32, 0xFFFFFFFFu); // filesys_header_list
    wr_be32(rdsk.data() + 36, 0xFFFFFFFFu); // drive_init
    for (int i = 0; i < 6; ++i) wr_be32(rdsk.data() + 40 + i * 4, 0xFFFFFFFFu);
    wr_be32(rdsk.data() + 64, total_cyls);
    wr_be32(rdsk.data() + 68, sectors_per_cyl);
    wr_be32(rdsk.data() + 72, 1u);          // heads
    wr_be32(rdsk.data() + 76, 1u);          // interleave
    wr_be32(rdsk.data() + 80, total_cyls);  // park
    wr_be32(rdsk.data() + 96, total_cyls);  // write_precomp
    wr_be32(rdsk.data() + 100, total_cyls); // reduced_write
    wr_be32(rdsk.data() + 104, 3u);         // step_rate
    wr_be32(rdsk.data() + 128, 0u);         // rdb_blocks_lo
    wr_be32(rdsk.data() + 132, 63u);        // rdb_blocks_hi
    wr_be32(rdsk.data() + 136, low_cyl);
    wr_be32(rdsk.data() + 140, high_cyl);
    wr_be32(rdsk.data() + 144, sectors_per_cyl);
    std::memcpy(rdsk.data() + 160, "AmigaEmu", 8);
    std::memcpy(rdsk.data() + 168, "SD/HDF", 6);
    std::memcpy(rdsk.data() + 184, "1.5", 3);
    wr_be32(rdsk.data() + 8, rdb_checksum(rdsk.data(), 64u));
    if (!mw.write_at(0, rdsk.data(), 512)) return false;

    // Sector 1: PART (DH0:, DOS\1, bootable)
    std::array<uint8_t, 512> part{};
    std::memcpy(part.data(), "PART", 4);
    wr_be32(part.data() + 4, 64u);          // size in longs
    wr_be32(part.data() + 12, 7u);          // host_id
    wr_be32(part.data() + 16, 0xFFFFFFFFu); // next
    wr_be32(part.data() + 20, 1u);          // flags: bit 0 = BOOTABLE
    part[36] = 3u;                          // drive name length ("DH0")
    std::memcpy(part.data() + 37, "DH0", 3);
    // DOS environment vector at +128
    wr_be32(part.data() + 128, 16u);         // table size
    wr_be32(part.data() + 132, 128u);        // size_block (128 longs = 512 B)
    wr_be32(part.data() + 140, 1u);          // surfaces
    wr_be32(part.data() + 144, 1u);          // sectors_per_block
    wr_be32(part.data() + 148, sectors_per_cyl);
    wr_be32(part.data() + 152, 2u);          // reserved blocks
    wr_be32(part.data() + 164, low_cyl);
    wr_be32(part.data() + 168, high_cyl);
    wr_be32(part.data() + 172, 30u);         // num_buffers
    wr_be32(part.data() + 180, 0x00100000u); // max_transfer
    wr_be32(part.data() + 184, 0x7FFFFFFEu); // mask
    wr_be32(part.data() + 188, 0u);          // boot_pri = 0
    wr_be32(part.data() + 192, 0x444F5301u); // DOS\1 (FFS)
    wr_be32(part.data() + 8, rdb_checksum(part.data(), 64u));
    if (!mw.write_at(512, part.data(), 512)) return false;

    // Initialize FFS filesystem inside DH0: partition
    build_filesystem_metadata(mw, part_byte_off, part_blocks, 2u, 0x444F5301u, volume_name);
    return true;
}

}  // namespace amiga
