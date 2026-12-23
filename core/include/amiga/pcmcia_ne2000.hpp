#pragma once

#include "amiga/slirp_net.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace amiga {

/// Hardware emulation of an Amiga PCMCIA NE2000 (DP8390) Ethernet card
/// with PCMCIA Attribute Memory (CIS) and a built-in user-space SLIRP/NAT stack
/// bridging Ethernet frames onto macOS POSIX UDP/TCP sockets.
class PcmciaNe2000 {
public:
    PcmciaNe2000();
    ~PcmciaNe2000();

    PcmciaNe2000(const PcmciaNe2000&) = delete;
    PcmciaNe2000& operator=(const PcmciaNe2000&) = delete;

    void set_inserted(bool inserted);
    bool inserted() const { return inserted_; }

    /// Set whether host networking (POSIX sockets) is allowed; can be disabled in pure unit tests.
    void set_host_net_enabled(bool enabled) { slirp_.set_host_net_enabled(enabled); }

    void reset();

    /// Called once per video frame (~50 Hz) to poll host sockets and deliver RX packets.
    void poll();

    /// Returns true when the card asserts its PCMCIA IREQ line (active interrupt).
    bool irq_pending() const;

    /// Returns true if the card has a pending card-insertion/removal status change.
    bool status_changed() const { return status_changed_; }
    void clear_status_changed() { status_changed_ = false; }

    /// PCMCIA Attribute Memory ($A00000-$A1FFFF): CIS tuples & Configuration registers.
    uint8_t read_attr8(uint32_t offset) const;
    void write_attr8(uint32_t offset, uint8_t val);

    /// PCMCIA I/O Space ($A20000-$A3FFFF or Common Memory when configured): DP8390 registers.
    uint8_t read_io8(uint32_t offset);
    uint16_t read_io16(uint32_t offset);
    void write_io8(uint32_t offset, uint8_t val);
    void write_io16(uint32_t offset, uint16_t val);

    /// Inject a raw Ethernet frame into the card's RX ring (useful for tests & SLIRP).
    bool enqueue_rx_frame(const uint8_t* data, size_t len);

    const std::array<uint8_t, 6>& mac_address() const { return mac_; }

private:
    void init_cis_and_prom();
    void soft_reset_nic();
    void advance_rsar(uint16_t step);
    void handle_tx_packet();
    void deliver_pending_rx();
    bool write_rx_ring(const uint8_t* data, size_t len);

    bool inserted_ = false;
    bool status_changed_ = false;

    std::array<uint8_t, 6> mac_{0x02, 0x00, 0x41, 0x4D, 0x49, 0x47};  // 02:00:41:4D:49:47 ("AMIG")
    std::vector<uint8_t> cis_;
    uint8_t cor_ = 0;   // PCMCIA Configuration Option Register
    uint8_t ccsr_ = 0;  // PCMCIA Card Configuration & Status Register

    // DP8390 / NE2000 state (16 KB local SRAM at 0x4000..0x7FFF + 32B PROM at 0x0000..0x001F)
    std::array<uint8_t, 0x8000> sram_{};
    uint8_t cr_ = 0x21;    // STP | RD2
    uint8_t pstart_ = 0x46;
    uint8_t pstop_ = 0x80;
    uint8_t bnry_ = 0x46;
    uint8_t tpsr_ = 0x40;
    uint16_t tbcr_ = 0;
    uint8_t tsr_ = 0;
    uint8_t isr_ = 0x80;   // RST
    uint8_t imr_ = 0;
    uint16_t rsar_ = 0;
    uint16_t rbcr_ = 0;
    uint8_t rcr_ = 0;
    uint8_t rsr_ = 0;
    uint8_t tcr_ = 0;
    uint8_t dcr_ = 0;
    uint8_t curr_ = 0x47;
    std::array<uint8_t, 6> par_{};
    std::array<uint8_t, 8> mar_{};
    uint8_t cntr0_ = 0;
    uint8_t cntr1_ = 0;
    uint8_t cntr2_ = 0;

    std::deque<std::vector<uint8_t>> rx_queue_;
    SlirpNet slirp_;
};

}  // namespace amiga
