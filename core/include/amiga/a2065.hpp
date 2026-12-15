#pragma once

#include "amiga/slirp_net.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace amiga {

/// Commodore A2065 Zorro II Ethernet card (AMD Am7990 LANCE + 32 KB dual-port SRAM),
/// bridged to host networking via the shared user-space SLIRP/NAT stack.
class A2065Ethernet {
public:
    A2065Ethernet();
    ~A2065Ethernet();

    A2065Ethernet(const A2065Ethernet&) = delete;
    A2065Ethernet& operator=(const A2065Ethernet&) = delete;

    void set_inserted(bool inserted);
    bool inserted() const { return inserted_; }

    void set_host_net_enabled(bool enabled) { slirp_.set_host_net_enabled(enabled); }

    void reset();
    void poll();

    bool irq_pending() const;

    bool autoconfig_active() const { return inserted_ && !configured_ && !shut_up_; }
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

    bool enqueue_rx_frame(const uint8_t* data, size_t len);
    const std::array<uint8_t, 6>& mac_address() const { return mac_; }

private:
    uint16_t sram_read16(uint16_t lance_addr) const;
    void sram_write16(uint16_t lance_addr, uint16_t val);
    void handle_init_block();
    void scan_tx_ring();
    void deliver_pending_rx();
    bool write_rx_ring(const uint8_t* data, size_t len);

    bool inserted_ = false;
    bool configured_ = false;
    bool shut_up_ = false;
    uint32_t base_addr_ = 0;
    uint8_t config_hi_ = 0;

    // Commodore A2065 MAC: 00:80:10:80:12:34 (last 3 bytes match AutoConfig serial)
    std::array<uint8_t, 6> mac_{0x00, 0x80, 0x10, 0x80, 0x12, 0x34};
    std::array<uint8_t, 0x8000> sram_{};

    // AMD Am7990 LANCE registers
    std::array<uint16_t, 4> csr_{0x0004u, 0, 0, 0};  // CSR0 = STOP
    uint8_t rap_ = 0;
    uint16_t mode_ = 0;
    uint16_t rx_ring_addr_ = 0;
    uint16_t tx_ring_addr_ = 0;
    uint16_t rx_ring_len_ = 1;
    uint16_t tx_ring_len_ = 1;
    uint16_t rx_idx_ = 0;
    uint16_t tx_idx_ = 0;

    std::deque<std::vector<uint8_t>> rx_queue_;
    SlirpNet slirp_;
};

}  // namespace amiga
