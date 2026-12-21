#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace amiga {

/// Hardware emulation of MacroSystem Toccata Zorro II 16-bit audio card (AD1848 codec + FIFO),
/// compatible with AmigaOS AHI (`toccata.audio` / `toccata.library`).
class ToccataAudio {
public:
    ToccataAudio();

    void set_enabled(bool enabled);
    bool enabled() const { return enabled_; }

    void reset();

    bool autoconfig_active() const { return enabled_ && !configured_ && !shut_up_; }
    bool configured() const { return configured_; }
    uint32_t base_address() const { return base_addr_; }

    uint8_t read_autoconfig8(uint32_t offset) const;
    void write_autoconfig8(uint32_t offset, uint8_t val);

    bool handles_read(uint32_t addr) const;
    bool handles_write(uint32_t addr) const;

    uint8_t read8(uint32_t addr);
    uint16_t read16(uint32_t addr);
    void write8(uint32_t addr, uint8_t val);
    void write16(uint32_t addr, uint16_t val);
    void write32(uint32_t addr, uint32_t val);

    bool irq_pending() const;

    /// Called at 48,000 Hz from CustomChips audio mixer to produce 1 stereo float sample.
    void next_stereo_sample(float& out_l, float& out_r);

private:
    static constexpr size_t kFifoCapacity = 32768u;

    uint32_t current_sample_rate() const;
    void push_fifo_byte(uint8_t b);
    bool pop_fifo_byte(uint8_t& out);
    void update_irq();

    bool enabled_ = false;
    bool configured_ = false;
    bool shut_up_ = false;
    uint32_t base_addr_ = 0;
    uint8_t config_hi_ = 0;

    uint8_t status_ctrl_ = 0x00u;
    bool irq_enable_ = false;
    bool fifo_irq_ = false;

    // AD1848 codec registers (0..15)
    uint8_t iaddr_ = 0;
    std::array<uint8_t, 16> ad_regs_{};

    // Playback FIFO
    mutable std::mutex fifo_mutex_;
    std::array<uint8_t, kFifoCapacity> fifo_{};
    size_t fifo_read_ = 0;
    size_t fifo_write_ = 0;
    size_t fifo_count_ = 0;

    // Resampler state (phase accumulator at 48 kHz)
    double phase_acc_ = 0.0;
    float cur_l_ = 0.0f;
    float cur_r_ = 0.0f;
};

}  // namespace amiga
