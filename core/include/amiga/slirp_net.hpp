#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace amiga {

/// Shared user-space SLIRP/NAT stack bridging Ethernet frames onto macOS POSIX UDP/TCP/ICMP sockets.
class SlirpNet {
public:
    SlirpNet() = default;
    ~SlirpNet();

    SlirpNet(const SlirpNet&) = delete;
    SlirpNet& operator=(const SlirpNet&) = delete;

    void set_host_net_enabled(bool enabled) { host_net_enabled_ = enabled; }
    bool host_net_enabled() const { return host_net_enabled_; }

    void set_guest_mac(const std::array<uint8_t, 6>& mac) { guest_mac_ = mac; }
    const std::array<uint8_t, 6>& guest_mac() const { return guest_mac_; }

    void set_rx_callback(std::function<void(const uint8_t*, size_t)> cb) { rx_cb_ = std::move(cb); }

    void reset();
    void poll();
    void handle_eth(const uint8_t* frame, size_t len);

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
        uint32_t guest_seq = 0;
        uint32_t host_seq = 0;
        uint32_t guest_ack = 0;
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

    void handle_arp(const uint8_t* frame, size_t len);
    void handle_ipv4(const uint8_t* ip, size_t len);
    void handle_icmp(const uint8_t* ip, size_t ihl, size_t total_len);
    void handle_udp(const uint8_t* ip, size_t ihl, size_t total_len);
    void handle_dhcp(const uint8_t* udp_payload, size_t len);
    void handle_tcp(const uint8_t* ip, size_t ihl, size_t total_len);
    void send_eth(const uint8_t* dst_mac, uint16_t ethertype, const uint8_t* payload, size_t len);
    void send_ipv4(uint32_t src_ip, uint32_t dst_ip, uint8_t proto, const uint8_t* payload, size_t len);
    void send_tcp_seg(TcpSession& s, uint8_t flags, const uint8_t* payload, size_t len);
    void close_all_sockets();

    bool host_net_enabled_ = true;
    std::array<uint8_t, 6> guest_mac_{0x02, 0x00, 0x41, 0x4D, 0x49, 0x47};
    std::function<void(const uint8_t*, size_t)> rx_cb_;
    std::vector<UdpSession> udp_sessions_;
    std::vector<TcpSession> tcp_sessions_;
    std::vector<IcmpSession> icmp_sessions_;
    uint32_t next_tcp_isn_ = 0x100000u;
};

}  // namespace amiga
