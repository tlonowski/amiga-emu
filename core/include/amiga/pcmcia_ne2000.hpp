#pragma once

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
    void set_host_net_enabled(bool enabled) { host_net_enabled_ = enabled; }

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
    struct UdpSession {
        int fd = -1;
        uint32_t src_ip = 0;
        uint16_t src_port = 0;
        uint32_t dst_ip = 0;
        uint16_t dst_port = 0;
        uint32_t idle_ticks = 0;
    };

    struct TcpSession {
        enum class State : uint8_t { SynSent, InboundSynSent, Established, FinWait };
        int fd = -1;
        State state = State::SynSent;
        uint32_t src_ip = 0;
        uint16_t src_port = 0;
        uint32_t dst_ip = 0;
        uint16_t dst_port = 0;
        uint32_t guest_seq = 0;  // Next expected SEQ from Amiga
        uint32_t host_seq = 0;   // Our next SEQ to Amiga
        uint32_t guest_ack = 0;  // Last ACK received from Amiga
        uint16_t guest_win = 8192;
        uint32_t idle_ticks = 0;
        bool ftp_pasv_pending = false;
        uint32_t ftp_data_ip = 0;
        uint16_t ftp_data_port = 0;
    };

    struct IcmpSession {
        int fd = -1;
        uint32_t src_ip = 0;
        uint32_t dst_ip = 0;
        uint16_t guest_id = 0;
        uint32_t idle_ticks = 0;
    };

    void init_cis_and_prom();
    void soft_reset_nic();
    void advance_rsar(uint16_t step);
    void handle_tx_packet();
    void deliver_pending_rx();
    bool write_rx_ring(const uint8_t* data, size_t len);

    // Built-in SLIRP/NAT packet handlers
    void slirp_handle_eth(const uint8_t* frame, size_t len);
    void slirp_handle_arp(const uint8_t* frame, size_t len);
    void slirp_handle_ipv4(const uint8_t* ip, size_t len);
    void slirp_handle_icmp(const uint8_t* ip, size_t ihl, size_t total_len);
    void slirp_handle_udp(const uint8_t* ip, size_t ihl, size_t total_len);
    void slirp_handle_dhcp(const uint8_t* udp_payload, size_t len);
    void slirp_handle_tcp(const uint8_t* ip, size_t ihl, size_t total_len);
    void slirp_send_eth(const uint8_t* dst_mac, uint16_t ethertype, const uint8_t* payload, size_t len);
    void slirp_send_ipv4(uint32_t src_ip, uint32_t dst_ip, uint8_t proto, const uint8_t* payload, size_t len);
    void slirp_send_tcp_seg(TcpSession& s, uint8_t flags, const uint8_t* payload, size_t len);
    void close_all_sockets();

    bool inserted_ = false;
    bool host_net_enabled_ = true;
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

    std::deque<std::vector<uint8_t>> rx_queue_;
    std::vector<UdpSession> udp_sessions_;
    std::vector<TcpSession> tcp_sessions_;
    std::vector<IcmpSession> icmp_sessions_;
    uint32_t next_tcp_isn_ = 0x100000u;
};

}  // namespace amiga
