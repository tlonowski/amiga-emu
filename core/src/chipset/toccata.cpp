#include "amiga/toccata.hpp"

#include <algorithm>

namespace amiga {

ToccataAudio::ToccataAudio() {
    reset();
}

void ToccataAudio::set_enabled(bool enabled) {
    if (enabled_ == enabled) return;
    enabled_ = enabled;
    if (!enabled_) {
        configured_ = false;
        shut_up_ = false;
        base_addr_ = 0;
        fifo_irq_ = false;
        std::lock_guard<std::mutex> lk(fifo_mutex_);
        fifo_read_ = fifo_write_ = fifo_count_ = 0;
    }
}

void ToccataAudio::reset() {
    configured_ = false;
    shut_up_ = false;
    base_addr_ = 0;
    config_hi_ = 0;
    status_ctrl_ = 0;
    irq_enable_ = false;
    fifo_irq_ = false;
    iaddr_ = 0;
    ad_regs_.fill(0);
    ad_regs_[8] = 0x00u;   // 8-bit unsigned mono 8 kHz default
    ad_regs_[12] = 0x0Au;  // AD1848 rev A
    phase_acc_ = 0.0;
    cur_l_ = cur_r_ = 0.0f;
    std::lock_guard<std::mutex> lk(fifo_mutex_);
    fifo_read_ = fifo_write_ = fifo_count_ = 0;
}

uint8_t ToccataAudio::read_autoconfig8(uint32_t offset) const {
    if (!autoconfig_active()) return 0xFFu;
    const uint32_t off = offset & 0xFFu;
    auto nibble = [&](uint8_t byte_val, bool high, bool invert) -> uint8_t {
        uint8_t n = high ? static_cast<uint8_t>((byte_val >> 4) & 0x0Fu)
                         : static_cast<uint8_t>(byte_val & 0x0Fu);
        if (invert) n = static_cast<uint8_t>((~n) & 0x0Fu);
        return static_cast<uint8_t>((n << 4) | 0x0Fu);
    };

    switch (off) {
        case 0x00: return nibble(0xC1u, true, false);   // Zorro II, 64 KB
        case 0x02: return nibble(0xC1u, false, false);
        case 0x04: return nibble(0x0Cu, true, true);    // Product 12 (Toccata)
        case 0x06: return nibble(0x0Cu, false, true);
        case 0x08: return nibble(0x00u, true, true);
        case 0x0A: return nibble(0x00u, false, true);
        case 0x10: return nibble(0x47u, true, true);    // Manufacturer 0x4754 (18260 = MacroSystem)
        case 0x12: return nibble(0x47u, false, true);
        case 0x14: return nibble(0x54u, true, true);
        case 0x16: return nibble(0x54u, false, true);
        case 0x18: return nibble(0x00u, true, true);
        case 0x1A: return nibble(0x00u, false, true);
        case 0x24: return nibble(0x01u, true, true);
        case 0x26: return nibble(0x01u, false, true);
        default: return 0xFFu;
    }
}

void ToccataAudio::write_autoconfig8(uint32_t offset, uint8_t val) {
    if (!autoconfig_active()) return;
    const uint32_t off = offset & 0xFFu;
    if (off == 0x48u) {
        base_addr_ = (static_cast<uint32_t>(val) << 16) | (static_cast<uint32_t>(config_hi_) << 24);
        configured_ = true;
    } else if (off == 0x4Au) {
        config_hi_ = static_cast<uint8_t>(val >> 4);
    } else if (off == 0x4Cu) {
        shut_up_ = true;
    }
}

bool ToccataAudio::handles_read(uint32_t addr) const {
    return enabled_ && configured_ && addr >= base_addr_ && addr < base_addr_ + 0x10000u;
}

bool ToccataAudio::handles_write(uint32_t addr) const {
    return handles_read(addr);
}

void ToccataAudio::push_fifo_byte(uint8_t b) {
    std::lock_guard<std::mutex> lk(fifo_mutex_);
    if (fifo_count_ < kFifoCapacity) {
        fifo_[fifo_write_] = b;
        fifo_write_ = (fifo_write_ + 1u) % kFifoCapacity;
        ++fifo_count_;
    }
}

bool ToccataAudio::pop_fifo_byte(uint8_t& out) {
    if (fifo_count_ == 0u) return false;
    out = fifo_[fifo_read_];
    fifo_read_ = (fifo_read_ + 1u) % kFifoCapacity;
    --fifo_count_;
    return true;
}

void ToccataAudio::update_irq() {
    std::lock_guard<std::mutex> lk(fifo_mutex_);
    const bool play_en = (ad_regs_[9] & 0x01u) != 0u;
    fifo_irq_ = irq_enable_ && play_en && (fifo_count_ < 512u);
}

bool ToccataAudio::irq_pending() const {
    return enabled_ && configured_ && fifo_irq_;
}

uint8_t ToccataAudio::read8(uint32_t addr) {
    if (!handles_read(addr)) return 0xFFu;
    const uint32_t off = addr - base_addr_;
    if (off < 0x2000u) {
        // Status register: bit 7 active-low IRQ (0 = IRQ pending, 1 = idle), bit 0 = FIFO empty
        std::lock_guard<std::mutex> lk(fifo_mutex_);
        uint8_t st = fifo_irq_ ? 0x00u : 0x80u;
        if (fifo_count_ == 0u) st |= 0x01u;
        return st;
    }
    if (off >= 0x4000u && off < 0x8000u) {
        if ((off & 1u) == 0u) {
            return iaddr_;
        }
        return ad_regs_[iaddr_ & 0x0Fu];
    }
    return 0x00u;
}

uint16_t ToccataAudio::read16(uint32_t addr) {
    const uint8_t hi = read8(addr);
    const uint8_t lo = read8(addr + 1u);
    return static_cast<uint16_t>((static_cast<uint16_t>(hi) << 8) | lo);
}

void ToccataAudio::write8(uint32_t addr, uint8_t val) {
    if (!handles_write(addr)) return;
    const uint32_t off = addr - base_addr_;
    if (off < 0x2000u) {
        status_ctrl_ = val;
        irq_enable_ = (val & 0x04u) != 0u;
        if ((val & 0x02u) != 0u) {
            std::lock_guard<std::mutex> lk(fifo_mutex_);
            fifo_read_ = fifo_write_ = fifo_count_ = 0;
        }
        update_irq();
        return;
    }
    if (off >= 0x2000u && off < 0x4000u) {
        push_fifo_byte(val);
        update_irq();
        return;
    }
    if (off >= 0x4000u && off < 0x8000u) {
        if ((off & 1u) == 0u) {
            iaddr_ = val & 0x0Fu;
        } else {
            const uint8_t reg = iaddr_ & 0x0Fu;
            if (reg != 12u) {
                ad_regs_[reg] = val;
            }
            update_irq();
        }
    }
}

void ToccataAudio::write16(uint32_t addr, uint16_t val) {
    if (!handles_write(addr)) return;
    const uint32_t off = addr - base_addr_;
    if (off >= 0x2000u && off < 0x4000u) {
        push_fifo_byte(static_cast<uint8_t>((val >> 8) & 0xFFu));
        push_fifo_byte(static_cast<uint8_t>(val & 0xFFu));
        update_irq();
        return;
    }
    write8(addr, static_cast<uint8_t>((val >> 8) & 0xFFu));
    write8(addr + 1u, static_cast<uint8_t>(val & 0xFFu));
}

void ToccataAudio::write32(uint32_t addr, uint32_t val) {
    write16(addr, static_cast<uint16_t>(val >> 16));
    write16(addr + 2u, static_cast<uint16_t>(val & 0xFFFFu));
}

uint32_t ToccataAudio::current_sample_rate() const {
    static constexpr uint32_t kRates[16] = {
        8000u, 5512u, 16000u, 11025u, 27428u, 18900u, 32000u, 22050u,
        8000u, 5512u, 16000u, 11025u, 37800u, 44100u, 48000u, 33075u
    };
    const uint8_t fs = ad_regs_[8] & 0x0Fu;
    return kRates[fs];
}

void ToccataAudio::next_stereo_sample(float& out_l, float& out_r) {
    if (!enabled_ || !configured_ || (ad_regs_[9] & 0x01u) == 0u) {
        out_l = 0.0f;
        out_r = 0.0f;
        return;
    }

    const uint32_t rate = current_sample_rate();
    phase_acc_ += static_cast<double>(rate) / 48000.0;
    while (phase_acc_ >= 1.0) {
        phase_acc_ -= 1.0;
        const uint8_t fmt = ad_regs_[8];
        const bool stereo = (fmt & 0x10u) != 0u;
        const bool is_companded = (fmt & 0x20u) != 0u;
        const bool is_16bit = !is_companded && ((fmt & 0x40u) != 0u);
        const bool big_endian = (fmt & 0x80u) != 0u;
        const bool is_alaw = is_companded && ((fmt & 0x40u) != 0u);

        auto decode_ulaw = [](uint8_t u) -> float {
            u = static_cast<uint8_t>(~u);
            const int sign = (u & 0x80) ? -1 : 1;
            const int exponent = (u >> 4) & 0x07;
            const int mantissa = u & 0x0F;
            const int sample = ((mantissa << 3) + 0x84) << exponent;
            return static_cast<float>(sign * (sample - 0x84)) / 32768.0f;
        };
        auto decode_alaw = [](uint8_t a) -> float {
            a ^= 0x55u;
            const int sign = (a & 0x80) ? 1 : -1;
            int t = (a & 0x0F) << 4;
            const int seg = (a & 0x70) >> 4;
            if (seg == 0) t += 8;
            else if (seg == 1) t += 0x108;
            else t = (t + 0x108) << (seg - 1);
            return static_cast<float>(sign * t) / 32768.0f;
        };

        std::lock_guard<std::mutex> lk(fifo_mutex_);
        const size_t frame_bytes = (is_16bit ? 2u : 1u) * (stereo ? 2u : 1u);
        if (fifo_count_ >= frame_bytes) {
            auto read_sample = [&]() -> float {
                uint8_t b0 = 0, b1 = 0;
                (void)pop_fifo_byte(b0);
                if (is_companded) {
                    return is_alaw ? decode_alaw(b0) : decode_ulaw(b0);
                }
                if (!is_16bit) {
                    return (static_cast<float>(b0) - 128.0f) / 128.0f;
                }
                (void)pop_fifo_byte(b1);
                const int16_t s = big_endian
                    ? static_cast<int16_t>((static_cast<uint16_t>(b0) << 8) | b1)
                    : static_cast<int16_t>((static_cast<uint16_t>(b1) << 8) | b0);
                return static_cast<float>(s) / 32768.0f;
            };
            auto dac_gain = [](uint8_t reg) -> float {
                if ((reg & 0x80u) != 0u) return 0.0f;  // Mute
                const int atten = reg & 0x3Fu;
                if (atten == 0) return 1.0f;
                // AD1848: -1.5 dB per step (10^(-1.5*atten/20))
                return std::pow(10.0f, -0.075f * static_cast<float>(atten));
            };
            const float s_l = read_sample();
            const float s_r = stereo ? read_sample() : s_l;
            cur_l_ = s_l * dac_gain(ad_regs_[6]);
            cur_r_ = s_r * dac_gain(ad_regs_[7]);
            if (irq_enable_ && fifo_count_ < 512u) {
                fifo_irq_ = true;
            }
        } else {
            cur_l_ = 0.0f;
            cur_r_ = 0.0f;
        }
    }
    out_l = cur_l_;
    out_r = cur_r_;
}

}  // namespace amiga
