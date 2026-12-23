#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace amiga {

class AtapiCdrom;

/// Commodore Amiga CD32 Akiko chip ($B80000-$B8FFFF):
/// - Chip ID ($C0CACAFE)
/// - Chunky-to-Planar (C2P) hardware ($B80038)
/// - 1 KB I2C NVRAM (24C08 EEPROM) ($B80030)
/// - CD-ROM DMA / Command Controller ($B80004-$B80028) backed by AtapiCdrom
class Akiko {
public:
    Akiko() { nvram_.fill(0xFFu); }
    void set_cdrom(AtapiCdrom* cdrom) { cdrom_ = cdrom; toc_sent_ = false; }
    void set_chip_ram(uint8_t* chip_ram, size_t chip_size) {
        chip_ram_ = chip_ram;
        chip_size_ = chip_size;
    }
    void set_nvram_path(const std::string& path);

    void reset();
    void tick(uint32_t cycles);
    void tick_frame() { if (cd_activity_frames_ > 0) --cd_activity_frames_; }
    bool cd_active() const { return cd_activity_frames_ > 0 || dma_active_; }

    uint8_t read8(uint32_t addr);
    uint16_t read16(uint32_t addr);
    uint32_t read32(uint32_t addr);
    void write8(uint32_t addr, uint8_t val);
    void write16(uint32_t addr, uint16_t val);
    void write32(uint32_t addr, uint32_t val);

    bool irq_pending() const {
        uint32_t req = intreq_;
        if ((config_ & 0x08000000u) != 0u && rx_avail_ > 0u) req |= 0x10000000u;
        if ((config_ & 0x10000000u) != 0u && tx_head_ == tx_tail_) req |= 0x08000000u;
        return (req & intena_) != 0u;
    }

    // C2P state exposed for diagnostics/tests
    const std::array<uint32_t, 1024 / 4>& nvram_words() const { return nvram_words_dummy_; }
    const std::array<uint8_t, 1024>& nvram() const { return nvram_; }

    struct StateSnapshot {
        uint32_t intreq = 0;
        uint32_t intena = 0;
        uint32_t dma_base = 0;
        uint32_t subcode_base = 0;
        uint32_t tx_addr = 0;
        uint32_t rx_addr = 0;
        uint8_t rx_head = 0;
        uint8_t rx_tail = 0;
        uint16_t rx_avail = 0;
        uint8_t tx_head = 0;
        uint8_t tx_tail = 0;
        uint32_t config = 0;
        uint16_t dma_enable_mask = 0;
        uint8_t dma_active = 0;
        uint32_t dma_cur_lba = 0;
        uint32_t dma_end_lba = 0;
        uint8_t dma_seq = 0;
        uint8_t dma_slot = 0;
        uint32_t dma_cycle_accum = 0;
        uint8_t toc_sent = 0;
        std::array<uint32_t, 8> c2p_buf{};
        uint8_t c2p_write_idx = 0;
        uint8_t c2p_read_idx = 0;
        std::array<uint8_t, 1024> nvram{};
    };
    StateSnapshot capture_state() const;
    void restore_state(const StateSnapshot& s);

private:
    void c2p_write(uint32_t val);
    uint32_t c2p_read();

    void i2c_write(uint8_t val);
    uint8_t i2c_read() const;
    void load_nvram();
    void save_nvram() const;

    void process_cd_tx();
    void pump_cd_dma();
    void push_rx_packet(const uint8_t* data, size_t len);
    void set_rx_tail(uint8_t new_tail);
    uint8_t read_chip8(uint32_t addr) const;
    void write_chip8(uint32_t addr, uint8_t val);

    AtapiCdrom* cdrom_ = nullptr;
    uint8_t* chip_ram_ = nullptr;
    size_t chip_size_ = 0;

    // Interrupt & DMA / Ring Buffer registers
    uint32_t intreq_ = 0;
    uint32_t intena_ = 0;
    uint32_t dma_base_ = 0;
    uint32_t subcode_base_ = 0;
    uint32_t tx_addr_ = 0;
    uint32_t rx_addr_ = 0;
    uint8_t rx_head_ = 0;
    uint8_t rx_tail_ = 0;
    uint16_t rx_avail_ = 0;
    uint8_t tx_head_ = 0;
    uint8_t tx_tail_ = 0;
    uint32_t config_ = 0;
    uint16_t dma_enable_mask_ = 0;
    bool dma_active_ = false;
    uint32_t dma_cur_lba_ = 0;
    uint32_t dma_end_lba_ = 0;
    uint8_t dma_seq_ = 0;
    uint8_t dma_slot_ = 0;
    uint32_t dma_cycle_accum_ = 0;
    uint8_t cd_activity_frames_ = 0;
    bool toc_sent_ = false;
    std::string last_disc_path_;

    // C2P 8x32-bit transpose buffer
    std::array<uint32_t, 8> c2p_buf_{};
    uint8_t c2p_write_idx_ = 0;
    uint8_t c2p_read_idx_ = 0;

    // 1 KB I2C 24C08 NVRAM
    std::string nvram_path_;
    std::array<uint8_t, 1024> nvram_{};
    std::array<uint32_t, 256> nvram_words_dummy_{};
    enum class I2cState { Idle, DevAddr, WordAddr, WriteData, ReadData };
    I2cState i2c_state_ = I2cState::Idle;
    uint8_t i2c_prev_ = 0xC0u;
    uint8_t i2c_shift_ = 0;
    uint8_t i2c_bit_ = 0;
    uint8_t i2c_dev_addr_ = 0;
    uint8_t i2c_word_addr_ = 0;
    bool i2c_sda_out_ = true;
    uint8_t i2c_out_byte_ = 0xFFu;
};

}  // namespace amiga
