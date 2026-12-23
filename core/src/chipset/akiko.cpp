#include "amiga/akiko.hpp"
#include "amiga/atapi_cdrom.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>

namespace amiga {

namespace {

constexpr uint32_t AKIKO_ID = 0xC0CACAFEu;

constexpr uint32_t INT_TXD      = 0x08000000u;
constexpr uint32_t INT_RXD      = 0x10000000u;
constexpr uint32_t INT_DMA_DONE = 0x04000000u;

constexpr uint32_t CFG_DMAEN    = 0x04000000u;
constexpr uint32_t CFG_TXEN     = 0x10000000u;
constexpr uint32_t CFG_RXEN     = 0x08000000u;

uint8_t to_bcd(uint8_t v) {
    return static_cast<uint8_t>(((v / 10u) << 4) | (v % 10u));
}

uint8_t bcd_to_bin(uint8_t b) {
    return static_cast<uint8_t>(((b >> 4) * 10u) + (b & 0x0Fu));
}

uint32_t msf_bcd_to_lba(uint8_t m_bcd, uint8_t s_bcd, uint8_t f_bcd) {
    const uint32_t m = bcd_to_bin(m_bcd);
    const uint32_t s = bcd_to_bin(s_bcd);
    const uint32_t f = bcd_to_bin(f_bcd);
    const uint32_t tot = (m * 60u + s) * 75u + f;
    return (tot >= 150u) ? (tot - 150u) : 0u;
}

}  // namespace

void Akiko::set_nvram_path(const std::string& path) {
    nvram_path_ = path;
    load_nvram();
}

void Akiko::load_nvram() {
    nvram_.fill(0xFFu);
    if (nvram_path_.empty()) return;
    std::ifstream f(nvram_path_, std::ios::binary);
    if (f.is_open()) {
        f.read(reinterpret_cast<char*>(nvram_.data()), static_cast<std::streamsize>(nvram_.size()));
    }
}

void Akiko::save_nvram() const {
    if (nvram_path_.empty()) return;
    std::ofstream f(nvram_path_, std::ios::binary | std::ios::trunc);
    if (f.is_open()) {
        f.write(reinterpret_cast<const char*>(nvram_.data()), static_cast<std::streamsize>(nvram_.size()));
    }
}

void Akiko::reset() {
    intreq_ = 0;
    intena_ = 0;
    dma_base_ = 0;
    subcode_base_ = 0;
    tx_addr_ = 0;
    rx_addr_ = 0;
    rx_head_ = 0;
    rx_tail_ = 0;
    rx_avail_ = 0;
    tx_head_ = 0;
    tx_tail_ = 0;
    config_ = 0;
    dma_enable_mask_ = 0;
    dma_active_ = false;
    dma_cur_lba_ = 0;
    dma_end_lba_ = 0;
    dma_seq_ = 0;
    dma_slot_ = 0;
    dma_cycle_accum_ = 0;
    cd_activity_frames_ = 0;
    toc_sent_ = false;

    c2p_buf_.fill(0);
    c2p_write_idx_ = 0;
    c2p_read_idx_ = 0;

    i2c_state_ = I2cState::Idle;
    i2c_prev_ = 0xC0u;
    i2c_shift_ = 0;
    i2c_bit_ = 0;
    i2c_dev_addr_ = 0;
    i2c_word_addr_ = 0;
    i2c_sda_out_ = true;
    i2c_out_byte_ = 0xFFu;
}

void Akiko::tick(uint32_t cycles) {
    if (cdrom_) {
        // Track disc path changes explicitly; media_changed() can be cleared on reset.
        if (cdrom_->disc_path() != last_disc_path_) {
            last_disc_path_ = cdrom_->disc_path();
            toc_sent_ = false;
        }
        if (cdrom_->media_changed()) {
            toc_sent_ = false;
        }
    }
    if ((config_ & CFG_TXEN) != 0u && tx_head_ != tx_tail_) {
        process_cd_tx();
    }
    if (dma_active_ && (config_ & CFG_DMAEN) != 0u) {
        const uint32_t dma_period = ((config_ & 0x04000000u) != 0u) ? 1000u : 2000u;
        dma_cycle_accum_ += cycles;
        if (dma_cycle_accum_ >= dma_period) {
            dma_cycle_accum_ -= dma_period;
            pump_cd_dma();
        }
    } else {
        dma_cycle_accum_ = 0;
    }
}

void Akiko::c2p_write(uint32_t val) {
    c2p_buf_[c2p_write_idx_ & 7u] = val;
    c2p_write_idx_ = static_cast<uint8_t>((c2p_write_idx_ + 1u) & 7u);
    if (c2p_write_idx_ == 0u) {
        c2p_read_idx_ = 0u;
    }
}

uint32_t Akiko::c2p_read() {
    // Transpose 8 chunky 32-bit words (32 pixels x 8 bits) into 8 planar 32-bit words (bitplanes 0..7).
    const uint8_t bit = static_cast<uint8_t>(c2p_read_idx_ & 7u);
    uint32_t out = 0;
    for (uint32_t w = 0; w < 8u; ++w) {
        const uint32_t c = c2p_buf_[w];
        for (uint32_t b = 0; b < 4u; ++b) {
            const uint8_t pix = static_cast<uint8_t>((c >> ((3u - b) * 8u)) & 0xFFu);
            const uint32_t bit_val = (pix >> bit) & 1u;
            const uint32_t out_bit = 31u - (w * 4u + b);
            out |= (bit_val << out_bit);
        }
    }
    c2p_read_idx_ = static_cast<uint8_t>((c2p_read_idx_ + 1u) & 7u);
    return out;
}

void Akiko::i2c_write(uint8_t val) {
    const bool prev_scl = (i2c_prev_ & 0x80u) != 0u;
    const bool prev_sda = (i2c_prev_ & 0x40u) != 0u;
    const bool scl = (val & 0x80u) != 0u;
    const bool sda = (val & 0x40u) != 0u;
    i2c_prev_ = val;

    // START condition: SDA falls while SCL is high
    if (prev_scl && scl && prev_sda && !sda) {
        i2c_state_ = I2cState::DevAddr;
        i2c_bit_ = 0;
        i2c_shift_ = 0;
        i2c_sda_out_ = true;
        return;
    }
    // STOP condition: SDA rises while SCL is high
    if (prev_scl && scl && !prev_sda && sda) {
        i2c_state_ = I2cState::Idle;
        i2c_bit_ = 0;
        i2c_sda_out_ = true;
        return;
    }

    // Rising edge of SCL samples SDA (or clocks out data in ReadData)
    if (!prev_scl && scl) {
        if (i2c_state_ == I2cState::Idle) return;

        if (i2c_state_ == I2cState::ReadData) {
            if (i2c_bit_ < 8u) {
                i2c_sda_out_ = ((i2c_out_byte_ >> (7u - i2c_bit_)) & 1u) != 0u;
                ++i2c_bit_;
            } else {
                // Master ACK/NACK on 9th clock
                i2c_bit_ = 0;
                if (!sda) {
                    ++i2c_word_addr_;
                    const uint16_t idx = static_cast<uint16_t>(((i2c_dev_addr_ & 0x06u) << 7) | i2c_word_addr_);
                    i2c_out_byte_ = nvram_[idx & 0x3FFu];
                } else {
                    i2c_state_ = I2cState::Idle;
                }
                i2c_sda_out_ = true;
            }
            return;
        }

        if (i2c_bit_ < 8u) {
            i2c_shift_ = static_cast<uint8_t>((i2c_shift_ << 1) | (sda ? 1u : 0u));
            ++i2c_bit_;
            if (i2c_bit_ == 8u) {
                // Prepare ACK on 9th clock
                i2c_sda_out_ = false;
            }
        } else {
            // 9th clock completed (ACK)
            i2c_bit_ = 0;
            i2c_sda_out_ = true;
            switch (i2c_state_) {
                case I2cState::DevAddr:
                    i2c_dev_addr_ = i2c_shift_;
                    if ((i2c_dev_addr_ & 0xF0u) != 0xA0u) {
                        i2c_state_ = I2cState::Idle;
                    } else if ((i2c_dev_addr_ & 0x01u) != 0u) {
                        const uint16_t idx = static_cast<uint16_t>(((i2c_dev_addr_ & 0x06u) << 7) | i2c_word_addr_);
                        i2c_out_byte_ = nvram_[idx & 0x3FFu];
                        i2c_state_ = I2cState::ReadData;
                    } else {
                        i2c_state_ = I2cState::WordAddr;
                    }
                    break;
                case I2cState::WordAddr:
                    i2c_word_addr_ = i2c_shift_;
                    i2c_state_ = I2cState::WriteData;
                    break;
                case I2cState::WriteData: {
                    const uint16_t idx = static_cast<uint16_t>(((i2c_dev_addr_ & 0x06u) << 7) | i2c_word_addr_);
                    nvram_[idx & 0x3FFu] = i2c_shift_;
                    ++i2c_word_addr_;
                    save_nvram();
                    break;
                }
                default:
                    break;
            }
        }
    }
}

uint8_t Akiko::i2c_read() const {
    uint8_t v = i2c_prev_ & 0x80u;
    if (i2c_sda_out_ && (i2c_prev_ & 0x40u) != 0u) {
        v |= 0x40u;
    } else if (i2c_state_ == I2cState::ReadData && i2c_sda_out_) {
        v |= 0x40u;
    }
    return v;
}

uint8_t Akiko::read_chip8(uint32_t addr) const {
    if (!chip_ram_ || chip_size_ == 0u) return 0;
    return chip_ram_[addr % chip_size_];
}

void Akiko::write_chip8(uint32_t addr, uint8_t val) {
    if (!chip_ram_ || chip_size_ == 0u) return;
    chip_ram_[addr % chip_size_] = val;
}

void Akiko::push_rx_packet(const uint8_t* data, size_t len) {
    if ((config_ & CFG_RXEN) == 0u || !chip_ram_ || len == 0u) return;
    uint8_t sum = 0;
    for (size_t i = 0; i < len; ++i) {
        write_chip8(rx_addr_ + rx_head_, data[i]);
        ++rx_head_;
        sum = static_cast<uint8_t>(sum + data[i]);
    }
    const uint8_t cksum = static_cast<uint8_t>(0xFFu - sum);
    write_chip8(rx_addr_ + rx_head_, cksum);
    ++rx_head_;
    rx_avail_ = std::min<uint16_t>(256u, static_cast<uint16_t>(rx_avail_ + len + 1u));
}

void Akiko::set_rx_tail(uint8_t new_tail) {
    if (new_tail == rx_head_ || new_tail == static_cast<uint8_t>(rx_head_ + 1u)) {
        rx_avail_ = 0u;
    } else {
        const uint8_t adv = static_cast<uint8_t>(new_tail - rx_tail_);
        if (adv < 0x80u) {
            rx_avail_ = (rx_avail_ > adv) ? static_cast<uint16_t>(rx_avail_ - adv) : 0u;
        }
    }
    rx_tail_ = new_tail;
}

void Akiko::pump_cd_dma() {
    if (!dma_active_ || (config_ & CFG_DMAEN) == 0u || !cdrom_ || !cdrom_->attached() || !chip_ram_) {
        return;
    }
    if (dma_cur_lba_ >= dma_end_lba_) {
        dma_active_ = false;
        return;
    }

    // cd.device ($00E59998) aborts DMA as ring overflow if <= 2 free-slot bits remain in dma_enable_mask_.
    int free_slots = 0;
    for (int s = 0; s < 16; ++s) {
        if ((dma_enable_mask_ & (1u << s)) != 0u) {
            ++free_slots;
        }
    }
    if (free_slots <= 3) {
        return;
    }

    uint8_t slot = dma_slot_;
    bool found = false;
    for (int s = 0; s < 16; ++s) {
        const uint8_t cand = static_cast<uint8_t>((slot + s) & 0x0Fu);
        if ((dma_enable_mask_ & (1u << cand)) != 0u) {
            slot = cand;
            found = true;
            break;
        }
    }
    if (!found) {
        return;
    }

    const uint32_t read_lba = (dma_cur_lba_ >= 150u) ? (dma_cur_lba_ - 150u) : 0u;
    const uint8_t cdb[12] = {
        0x28u, 0,
        static_cast<uint8_t>(read_lba >> 24),
        static_cast<uint8_t>((read_lba >> 16) & 0xFFu),
        static_cast<uint8_t>((read_lba >> 8) & 0xFFu),
        static_cast<uint8_t>(read_lba & 0xFFu),
        0, 0, 1u, 0, 0, 0
    };
    std::vector<uint8_t> sec_data;
    if (!cdrom_->execute_cdb(cdb, sec_data) || sec_data.size() < 2048u) {
        dma_active_ = false;
        return;
    }

    const uint32_t slot_base = dma_base_ + static_cast<uint32_t>(slot) * 0x1000u;
    write_chip8(slot_base + 0u, 0x00u);
    write_chip8(slot_base + 1u, 0x00u);
    write_chip8(slot_base + 2u, 0x00u);
    write_chip8(slot_base + 3u, dma_seq_ & 0x1Fu);
    for (uint32_t k = 4u; k < 12u; ++k) {
        write_chip8(slot_base + k, 0x00u);
    }
    const uint32_t tot = dma_cur_lba_;
    write_chip8(slot_base + 12u, to_bcd(static_cast<uint8_t>(tot / (75u * 60u))));
    write_chip8(slot_base + 13u, to_bcd(static_cast<uint8_t>((tot / 75u) % 60u)));
    write_chip8(slot_base + 14u, to_bcd(static_cast<uint8_t>(tot % 75u)));
    write_chip8(slot_base + 15u, 0x01u);  // Mode 1
    for (uint32_t k = 0; k < 2048u; ++k) {
        write_chip8(slot_base + 16u + k, sec_data[k]);
    }

    dma_enable_mask_ &= static_cast<uint16_t>(~(1u << slot));
    dma_seq_ = static_cast<uint8_t>((dma_seq_ + 1u) & 0x1Fu);
    dma_slot_ = static_cast<uint8_t>((slot + 1u) & 0x0Fu);
    ++dma_cur_lba_;
    cd_activity_frames_ = 8;
    if (dma_cur_lba_ >= dma_end_lba_) {
        dma_active_ = false;
    }
    intreq_ |= INT_DMA_DONE;
}

void Akiko::process_cd_tx() {
    static constexpr std::array<uint8_t, 16> kTxPacketLen = {
        2, 3, 2, 2, 13, 3, 2, 2, 5, 2, 1, 1, 1, 1, 1, 1
    };
    while (tx_head_ != tx_tail_) {
        const uint8_t avail = static_cast<uint8_t>(tx_head_ - tx_tail_);
        const uint8_t first = read_chip8(tx_addr_ + tx_tail_);
        const uint8_t len = kTxPacketLen[first & 0x0Fu];
        if (avail < len) {
            break;
        }
        std::array<uint8_t, 16> pkt{};
        uint8_t sum = 0;
        for (uint8_t i = 0; i < len; ++i) {
            const uint8_t b = read_chip8(tx_addr_ + static_cast<uint8_t>(tx_tail_ + i));
            pkt[i] = b;
            sum = static_cast<uint8_t>(sum + b);
        }
        tx_tail_ = static_cast<uint8_t>(tx_tail_ + len);
        if (sum != 0xFFu) {
            continue;
        }

        const uint8_t raw_cmd = pkt[0];
        const uint8_t cmd = raw_cmd & 0x0Fu;
        const bool has_disc = (cdrom_ && cdrom_->attached());

        const uint8_t no_disc_status = (cmd == 0x05u || cmd == 0x07u || cmd == 0x0Au) ? 0x01u : 0x99u;
        const uint8_t status_byte = has_disc ? 0x09u : no_disc_status;

        switch (cmd) {
            case 0x01u: {  // Stop
                dma_active_ = false;
                if (cdrom_) {
                    const uint8_t cdb[12] = {0x4Eu};
                    std::vector<uint8_t> dummy;
                    cdrom_->execute_cdb(cdb, dummy);
                }
                const uint8_t resp[2] = {raw_cmd, status_byte};
                push_rx_packet(resp, sizeof(resp));
                break;
            }
            case 0x02u: {  // Pause
                dma_active_ = false;
                if (cdrom_) {
                    const uint8_t cdb[12] = {0x4Bu, 0, 0, 0, 0, 0, 0, 0, 0u, 0, 0, 0};
                    std::vector<uint8_t> dummy;
                    cdrom_->execute_cdb(cdb, dummy);
                }
                const uint8_t resp[2] = {raw_cmd, status_byte};
                push_rx_packet(resp, sizeof(resp));
                break;
            }
            case 0x03u: {  // Read TOC / Pause
                const uint8_t resp[2] = {raw_cmd, status_byte};
                push_rx_packet(resp, sizeof(resp));
                if (has_disc && !toc_sent_) {
                    toc_sent_ = true;
                    auto send_toc = [&](uint8_t ctrl, uint8_t pt, uint32_t lba) {
                        uint8_t t[15]{};
                        t[0] = 0x06u;
                        t[3] = ctrl;
                        t[5] = pt;
                        const uint32_t tot = lba + 150u;
                        t[10] = to_bcd(static_cast<uint8_t>(tot / (75u * 60u)));
                        t[11] = to_bcd(static_cast<uint8_t>((tot / 75u) % 60u));
                        t[12] = to_bcd(static_cast<uint8_t>(tot % 75u));
                        push_rx_packet(t, sizeof(t));
                    };
                    const auto& tracks = cdrom_->tracks();
                    {
                        uint8_t t[15]{}; t[0] = 0x06u; t[3] = 0x41u; t[5] = 0xA0u; t[10] = to_bcd(tracks.front().number); push_rx_packet(t, sizeof(t));
                        t[5] = 0xA1u; t[10] = to_bcd(tracks.back().number); push_rx_packet(t, sizeof(t));
                    }
                    send_toc(0x41u, 0xA2u, cdrom_->total_sectors());
                    for (const auto& trk : tracks) {
                        send_toc(trk.is_audio ? 0x01u : 0x41u, to_bcd(trk.number), trk.start_lba);
                    }
                }
                break;
            }
            case 0x04u: {  // Play / Read
                if (cdrom_ && cdrom_->attached() && len >= 8u) {
                    const uint32_t lba = msf_bcd_to_lba(pkt[1], pkt[2], pkt[3]);
                    const uint32_t end_lba = msf_bcd_to_lba(pkt[4], pkt[5], pkt[6]);
                    const uint32_t count = (end_lba > lba) ? (end_lba - lba) : 1u;
                    const auto& tracks = cdrom_->tracks();
                    bool is_audio = false;
                    for (const auto& t : tracks) {
                        if (lba >= t.start_lba && lba < t.start_lba + t.length_sectors) {
                            is_audio = t.is_audio;
                            break;
                        }
                    }
                    if (is_audio) {
                        dma_active_ = false;
                        const uint8_t cdb[12] = {
                            0x45u, 0,
                            static_cast<uint8_t>(lba >> 24),
                            static_cast<uint8_t>((lba >> 16) & 0xFFu),
                            static_cast<uint8_t>((lba >> 8) & 0xFFu),
                            static_cast<uint8_t>(lba & 0xFFu),
                            0,
                            static_cast<uint8_t>((count >> 8) & 0xFFu),
                            static_cast<uint8_t>(count & 0xFFu),
                            0, 0, 0
                        };
                        std::vector<uint8_t> dummy;
                        cdrom_->execute_cdb(cdb, dummy);
                    } else {
                        auto msf_frames = [](uint8_t m, uint8_t s, uint8_t f) -> uint32_t {
                            return (static_cast<uint32_t>(bcd_to_bin(m)) * 60u + bcd_to_bin(s)) * 75u + bcd_to_bin(f);
                        };
                        dma_cur_lba_ = msf_frames(pkt[1], pkt[2], pkt[3]);
                        dma_end_lba_ = msf_frames(pkt[4], pkt[5], pkt[6]);
                        if (dma_end_lba_ <= dma_cur_lba_) dma_end_lba_ = dma_cur_lba_ + 1u;
                        dma_seq_ = 0;
                        dma_slot_ = 0;
                        dma_cycle_accum_ = 0;
                        dma_active_ = true;
                    }
                }
                const uint8_t resp[2] = {raw_cmd, status_byte};
                push_rx_packet(resp, sizeof(resp));
                break;
            }
            case 0x06u: {  // Subcode Q (CD_QCODEMSF / CD_QCODELSN) -> 16 bytes (15 + checksum)
                uint8_t resp[15]{};
                resp[0] = raw_cmd;
                resp[1] = status_byte;
                resp[2] = 0x00u;
                if (cdrom_ && cdrom_->attached()) {
                    const uint32_t lba = cdrom_->current_lba();
                    const CdTrack* trk = cdrom_->track_for_lba(lba);
                    const uint8_t trk_num = trk ? trk->number : 1u;
                    const bool is_audio = trk ? trk->is_audio : false;
                    const uint32_t trk_start = trk ? trk->start_lba : 0u;
                    const uint32_t rel_lba = (lba >= trk_start) ? (lba - trk_start) : 0u;
                    const uint32_t abs_lba = lba + 150u;
                    auto to_bcd = [](uint32_t v) -> uint8_t {
                        return static_cast<uint8_t>(((v / 10u) << 4) | (v % 10u));
                    };
                    resp[3] = is_audio ? 0x01u : 0x41u;
                    resp[4] = to_bcd(trk_num);
                    resp[5] = 0x01u;
                    resp[6] = to_bcd((rel_lba / 75u) / 60u);
                    resp[7] = to_bcd((rel_lba / 75u) % 60u);
                    resp[8] = to_bcd(rel_lba % 75u);
                    resp[9] = 0x00u;
                    resp[10] = to_bcd((abs_lba / 75u) / 60u);
                    resp[11] = to_bcd((abs_lba / 75u) % 60u);
                    resp[12] = to_bcd(abs_lba % 75u);
                }
                push_rx_packet(resp, sizeof(resp));
                break;
            }
            case 0x07u: {  // Info / Subcode (table[7] = 21 bytes = 20 + checksum)
                uint8_t resp[20]{};
                resp[0] = raw_cmd;
                resp[1] = status_byte;
                push_rx_packet(resp, sizeof(resp));
                break;
            }
            default: {  // 0x05 (LED), 0x08, 0x0A (Door), etc. -> 3 bytes (2 + checksum)
                const uint8_t resp[2] = {raw_cmd, status_byte};
                push_rx_packet(resp, sizeof(resp));
                break;
            }
        }
    }
}

uint32_t Akiko::read32(uint32_t addr) {
    const uint32_t reg = addr & 0xFFFCu;
    switch (reg) {
        case 0x0000u: return AKIKO_ID;
        case 0x0004u: {
            uint32_t req = intreq_ & ~(INT_RXD | INT_TXD);
            if ((config_ & CFG_RXEN) != 0u && rx_avail_ > 0u) req |= INT_RXD;
            if ((config_ & CFG_TXEN) != 0u && tx_head_ == tx_tail_) req |= INT_TXD;
            return req;
        }
        case 0x0008u: return intena_;
        case 0x000Cu: return subcode_base_;
        case 0x0010u: return dma_base_;
        case 0x0014u: return rx_addr_;
        case 0x0018u:
            return (static_cast<uint32_t>(tx_tail_) << 16) |
                   (static_cast<uint32_t>(rx_head_) << 8);
        case 0x001Cu:
            return (static_cast<uint32_t>(tx_head_) << 16) |
                   static_cast<uint32_t>(rx_tail_);
        case 0x0020u: {
            const uint32_t v = static_cast<uint32_t>(dma_enable_mask_) << 16;
            intreq_ &= ~INT_DMA_DONE;
            return v;
        }
        case 0x0024u: return config_;
        case 0x0030u: return static_cast<uint32_t>(i2c_read()) << 24;
        case 0x0038u: return c2p_read();
        default:      return 0;
    }
}

uint16_t Akiko::read16(uint32_t addr) {
    const uint32_t v = read32(addr & ~3u);
    return ((addr & 2u) == 0u) ? static_cast<uint16_t>(v >> 16) : static_cast<uint16_t>(v & 0xFFFFu);
}

uint8_t Akiko::read8(uint32_t addr) {
    const uint32_t v = read32(addr & ~3u);
    const uint32_t shift = (3u - (addr & 3u)) * 8u;
    return static_cast<uint8_t>((v >> shift) & 0xFFu);
}

void Akiko::write32(uint32_t addr, uint32_t val) {
    const uint32_t reg = addr & 0xFFFCu;
    switch (reg) {
        case 0x0004u: intreq_ &= ~val; break;
        case 0x0008u: intena_ = val; break;
        case 0x000Cu: subcode_base_ = val; break;
        case 0x0010u: dma_base_ = val; break;
        case 0x0014u:
            rx_addr_ = val;
            tx_addr_ = val + 0x200u;
            break;
        case 0x001Cu:
            tx_head_ = static_cast<uint8_t>((val >> 16) & 0xFFu);
            set_rx_tail(static_cast<uint8_t>(val & 0xFFu));
            if ((config_ & CFG_TXEN) != 0u && tx_head_ != tx_tail_) {
                process_cd_tx();
            }
            break;
        case 0x0020u:
            if ((val >> 16) != 0u) {
                dma_enable_mask_ |= static_cast<uint16_t>(val >> 16);
            }
            break;
        case 0x0024u:
            config_ = val;
            if ((config_ & CFG_TXEN) != 0u && tx_head_ != tx_tail_) {
                process_cd_tx();
            }
            break;
        case 0x0030u:
            i2c_write(static_cast<uint8_t>(val >> 24));
            break;
        case 0x0038u:
            c2p_write(val);
            break;
        default:
            break;
    }
}

void Akiko::write16(uint32_t addr, uint16_t val) {
    const uint32_t reg = addr & 0xFFFCu;
    // Kickstart/CD32 drivers sometimes touch INTREQ/DMA_ENABLE at word/byte width.
    if (reg == 0x0004u) {
        const uint32_t shift = ((addr & 2u) == 0u) ? 16u : 0u;
        intreq_ &= ~(static_cast<uint32_t>(val) << shift);
        return;
    }
    if (reg == 0x0020u) {
        if ((addr & 2u) == 0u && val != 0u) {
            dma_enable_mask_ |= val;
        }
        return;
    }
    if (reg == 0x0038u) {
        if ((addr & 2u) == 0u) {
            c2p_buf_[c2p_write_idx_ & 7u] = (c2p_buf_[c2p_write_idx_ & 7u] & 0x0000FFFFu) | (static_cast<uint32_t>(val) << 16);
        } else {
            c2p_write((c2p_buf_[c2p_write_idx_ & 7u] & 0xFFFF0000u) | val);
        }
        return;
    }
    const uint32_t cur = read32(reg);
    const uint32_t next = ((addr & 2u) == 0u)
        ? ((cur & 0x0000FFFFu) | (static_cast<uint32_t>(val) << 16))
        : ((cur & 0xFFFF0000u) | val);
    write32(reg, next);
}

void Akiko::write8(uint32_t addr, uint8_t val) {
    const uint32_t reg = addr & 0xFFFCu;
    if (reg == 0x0004u) {
        const uint32_t shift = (3u - (addr & 3u)) * 8u;
        intreq_ &= ~(static_cast<uint32_t>(val) << shift);
        return;
    }
    if (reg == 0x0020u) {
        const uint32_t byte_off = addr & 3u;
        if (byte_off < 2u && val != 0u) {
            const uint16_t mask = (byte_off == 0u) ? static_cast<uint16_t>(val << 8) : static_cast<uint16_t>(val);
            dma_enable_mask_ |= mask;
        }
        return;
    }
    if (reg == 0x0030u && (addr & 3u) == 0u) {
        i2c_write(val);
        return;
    }
    if (reg == 0x001Cu) {
        const uint32_t byte_off = addr & 3u;
        if (byte_off == 1u) {
            tx_head_ = val;
            if ((config_ & CFG_TXEN) != 0u && tx_head_ != tx_tail_) {
                process_cd_tx();
            }
        } else if (byte_off == 3u) {
            set_rx_tail(val);
        }
        return;
    }
    const uint32_t cur = read32(reg);
    const uint32_t shift = (3u - (addr & 3u)) * 8u;
    const uint32_t mask = ~(0xFFu << shift);
    write32(reg, (cur & mask) | (static_cast<uint32_t>(val) << shift));
}

Akiko::StateSnapshot Akiko::capture_state() const {
    StateSnapshot s;
    s.intreq = intreq_;
    s.intena = intena_;
    s.dma_base = dma_base_;
    s.subcode_base = subcode_base_;
    s.tx_addr = tx_addr_;
    s.rx_addr = rx_addr_;
    s.rx_head = rx_head_;
    s.rx_tail = rx_tail_;
    s.rx_avail = rx_avail_;
    s.tx_head = tx_head_;
    s.tx_tail = tx_tail_;
    s.config = config_;
    s.dma_enable_mask = dma_enable_mask_;
    s.dma_active = dma_active_ ? 1u : 0u;
    s.dma_cur_lba = dma_cur_lba_;
    s.dma_end_lba = dma_end_lba_;
    s.dma_seq = dma_seq_;
    s.dma_slot = dma_slot_;
    s.dma_cycle_accum = dma_cycle_accum_;
    s.toc_sent = toc_sent_ ? 1u : 0u;
    s.c2p_buf = c2p_buf_;
    s.c2p_write_idx = c2p_write_idx_;
    s.c2p_read_idx = c2p_read_idx_;
    s.nvram = nvram_;
    return s;
}

void Akiko::restore_state(const StateSnapshot& s) {
    intreq_ = s.intreq;
    intena_ = s.intena;
    dma_base_ = s.dma_base;
    subcode_base_ = s.subcode_base;
    tx_addr_ = s.tx_addr;
    rx_addr_ = s.rx_addr;
    rx_head_ = s.rx_head;
    rx_tail_ = s.rx_tail;
    rx_avail_ = s.rx_avail;
    tx_head_ = s.tx_head;
    tx_tail_ = s.tx_tail;
    config_ = s.config;
    dma_enable_mask_ = s.dma_enable_mask;
    dma_active_ = s.dma_active != 0;
    dma_cur_lba_ = s.dma_cur_lba;
    dma_end_lba_ = s.dma_end_lba;
    dma_seq_ = s.dma_seq;
    dma_slot_ = s.dma_slot;
    dma_cycle_accum_ = s.dma_cycle_accum;
    toc_sent_ = s.toc_sent != 0;
    c2p_buf_ = s.c2p_buf;
    c2p_write_idx_ = s.c2p_write_idx;
    c2p_read_idx_ = s.c2p_read_idx;
    nvram_ = s.nvram;
}

}  // namespace amiga
