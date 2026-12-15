#include "amiga/pcmcia_ne2000.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

namespace amiga {

namespace {

constexpr uint32_t kGuestIp = 0x0A00020Fu;   // 10.0.2.15
constexpr uint32_t kGatewayIp = 0x0A000202u; // 10.0.2.2
constexpr uint32_t kDnsIp = 0x0A000203u;     // 10.0.2.3
constexpr uint32_t kPublicDnsIp = 0x08080808u; // 8.8.8.8
constexpr uint32_t kSubnetMask = 0xFFFFFF00u;
constexpr uint8_t kGatewayMac[6] = {0x52, 0x54, 0x00, 0x12, 0x35, 0x02};

uint16_t read_be16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

uint32_t read_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

void write_be16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[1] = static_cast<uint8_t>(v & 0xFFu);
}

void write_be32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[3] = static_cast<uint8_t>(v & 0xFFu);
}

uint16_t ip_checksum(const uint8_t* data, size_t len, uint32_t init = 0) {
    uint32_t sum = init;
    for (size_t i = 0; i + 1 < len; i += 2) {
        sum += read_be16(data + i);
    }
    if ((len & 1u) != 0) {
        sum += static_cast<uint32_t>(data[len - 1]) << 8;
    }
    while ((sum >> 16) != 0) {
        sum = (sum & 0xFFFFu) + (sum >> 16);
    }
    return static_cast<uint16_t>(~sum & 0xFFFFu);
}

uint16_t l4_checksum(uint32_t src_ip, uint32_t dst_ip, uint8_t proto,
                     const uint8_t* payload, size_t len) {
    uint32_t sum = 0;
    sum += (src_ip >> 16) & 0xFFFFu;
    sum += src_ip & 0xFFFFu;
    sum += (dst_ip >> 16) & 0xFFFFu;
    sum += dst_ip & 0xFFFFu;
    sum += proto;
    sum += static_cast<uint32_t>(len);
    return ip_checksum(payload, len, sum);
}

void set_nonblocking_nosigpipe(int fd) {
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
#ifdef SO_NOSIGPIPE
    const int one = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
}

uint32_t decode_io_reg(uint32_t offset) {
    // Gayle PCMCIA maps odd 8-bit ISA/NE2000 registers at +64 KB ($A30000) on even offsets.
    if ((offset & 0x10000u) != 0u) {
        return (offset & 0x1Eu) | 1u;
    }
    return offset & 0x1Fu;
}

}  // namespace

PcmciaNe2000::PcmciaNe2000() {
    init_cis_and_prom();
    soft_reset_nic();
}

PcmciaNe2000::~PcmciaNe2000() {
    close_all_sockets();
}

void PcmciaNe2000::init_cis_and_prom() {
    cis_.clear();
    auto push_tuple = [&](uint8_t code, std::initializer_list<uint8_t> body) {
        cis_.push_back(code);
        cis_.push_back(static_cast<uint8_t>(body.size()));
        for (uint8_t b : body) cis_.push_back(b);
    };

    // CISTPL_DEVICE: no common memory / 250ns
    push_tuple(0x01, {0x00, 0x00, 0xFF});
    // CISTPL_VERS_1: AmigaEmu PCMCIA NE2000 Ethernet
    cis_.push_back(0x15);
    const std::initializer_list<uint8_t> vers_hdr = {0x04, 0x01};
    const char* strings[] = {"AmigaEmu", "PCMCIA NE2000", "Ethernet"};
    std::vector<uint8_t> vers_body(vers_hdr);
    for (const char* s : strings) {
        for (const char* p = s; *p; ++p) vers_body.push_back(static_cast<uint8_t>(*p));
        vers_body.push_back(0x00);
    }
    vers_body.push_back(0xFF);
    cis_.push_back(static_cast<uint8_t>(vers_body.size()));
    cis_.insert(cis_.end(), vers_body.begin(), vers_body.end());

    // CISTPL_MANFID: 0x0101 (NE2000 / Linksys / D-Link compatible), 0x0000
    push_tuple(0x20, {0x01, 0x01, 0x00, 0x00});
    // CISTPL_FUNCID: Network Adapter (0x06)
    push_tuple(0x21, {0x06, 0x00});
    // CISTPL_FUNCE: LAN Node ID (MAC address)
    push_tuple(0x22, {0x04, 0x06, mac_[0], mac_[1], mac_[2], mac_[3], mac_[4], mac_[5]});
    // CISTPL_CONFIG: TPCC_RADR = 0x03F8, last index = 0x20
    push_tuple(0x1A, {0x01, 0x20, 0xF8, 0x03, 0x01});
    // CISTPL_CFTABLE_ENTRY: index 0x20, default, I/O 16-bit, 5 addr lines (32 bytes), IRQ mask
    push_tuple(0x1B, {0xE0, 0x41, 0x99, 0x01, 0x55, 0x65, 0x30, 0xFF, 0xFF});
    // CISTPL_END
    cis_.push_back(0xFF);

    // Populate NE2000 PROM at 0x0000..0x001F (doubled bytes as on 16-bit NE2000)
    sram_.fill(0);
    for (size_t i = 0; i < 6; ++i) {
        sram_[i * 2] = mac_[i];
        sram_[i * 2 + 1] = mac_[i];
    }
    // NE2000 signature 0x57, 0x57 at PROM offsets 14 and 15 (bytes 28..31)
    sram_[28] = 0x57;
    sram_[29] = 0x57;
    sram_[30] = 0x57;
    sram_[31] = 0x57;
}

void PcmciaNe2000::set_inserted(bool inserted) {
    if (inserted_ != inserted) {
        inserted_ = inserted;
        status_changed_ = true;
        if (!inserted_) {
            close_all_sockets();
            rx_queue_.clear();
        } else {
            soft_reset_nic();
        }
    }
}

void PcmciaNe2000::reset() {
    close_all_sockets();
    rx_queue_.clear();
    cor_ = 0;
    ccsr_ = 0;
    status_changed_ = inserted_;
    soft_reset_nic();
}

void PcmciaNe2000::soft_reset_nic() {
    cr_ = 0x21;  // STP | RD2
    pstart_ = 0x46;
    pstop_ = 0x80;
    bnry_ = 0x46;
    curr_ = 0x47;
    tpsr_ = 0x40;
    tbcr_ = 0;
    tsr_ = 0;
    isr_ = 0x80;  // RST
    imr_ = 0;
    rsar_ = 0;
    rbcr_ = 0;
    rcr_ = 0;
    rsr_ = 0;
    tcr_ = 0;
    dcr_ = 0;
    par_ = mac_;
    mar_.fill(0);
}

bool PcmciaNe2000::irq_pending() const {
    return inserted_ && ((isr_ & imr_) != 0);
}

uint8_t PcmciaNe2000::read_attr8(uint32_t offset) const {
    if (!inserted_) return 0xFF;
    const uint32_t off = offset & 0x1FFFFu;
    if (off == 0x03F8u || off == 0x07F0u) return cor_;
    if (off == 0x03FAu || off == 0x07F4u) return static_cast<uint8_t>(ccsr_ | (irq_pending() ? 0x02u : 0x00u));
    // PCMCIA CIS sits on even byte addresses in Attribute Memory
    if ((off & 1u) == 0u) {
        const size_t idx = off >> 1;
        if (idx < cis_.size()) return cis_[idx];
    }
    return 0xFF;
}

void PcmciaNe2000::write_attr8(uint32_t offset, uint8_t val) {
    if (!inserted_) return;
    const uint32_t off = offset & 0x1FFFFu;
    if (off == 0x03F8u || off == 0x07F0u) {
        cor_ = val;
        if ((val & 0x80u) != 0u) {
            soft_reset_nic();
        }
    } else if (off == 0x03FAu || off == 0x07F4u) {
        ccsr_ = val;
    }
}

uint8_t PcmciaNe2000::read_io8(uint32_t offset) {
    if (!inserted_) return 0xFF;
    const uint32_t reg = decode_io_reg(offset);

    // Reset port (0x18..0x1F)
    if (reg >= 0x18u) {
        soft_reset_nic();
        return 0xFF;
    }

    // Remote DMA Data Port (0x10..0x17)
    if (reg >= 0x10u) {
        const uint8_t val = (rsar_ < sram_.size()) ? sram_[rsar_] : 0xFFu;
        const uint16_t step = (dcr_ & 0x01u) ? 2u : 1u;
        advance_rsar(step);
        if (rbcr_ > 0) {
            rbcr_ = (rbcr_ > step) ? static_cast<uint16_t>(rbcr_ - step) : 0u;
            if (rbcr_ == 0) {
                isr_ |= 0x40u;  // RDC (Remote DMA Complete)
            }
        }
        return val;
    }

    if (reg == 0x00u) return cr_;

    const uint8_t page = static_cast<uint8_t>((cr_ >> 6) & 0x3u);
    if (page == 0u) {
        switch (reg) {
            case 0x01u: return static_cast<uint8_t>(rsar_ & 0xFFu);        // CLDA0
            case 0x02u: return static_cast<uint8_t>((rsar_ >> 8) & 0xFFu); // CLDA1
            case 0x03u: return bnry_;
            case 0x04u: return tsr_;
            case 0x05u: return 0u;    // NCR
            case 0x06u: return 0u;    // FIFO
            case 0x07u: return isr_;
            case 0x08u: return static_cast<uint8_t>(rsar_ & 0xFFu);        // CRDA0
            case 0x09u: return static_cast<uint8_t>((rsar_ >> 8) & 0xFFu); // CRDA1
            case 0x0Au: return 0u;
            case 0x0Bu: return 0u;
            case 0x0Cu: return rsr_;
            case 0x0Du: return 0u;    // CNTR0
            case 0x0Eu: return 0u;    // CNTR1
            case 0x0Fu: return 0u;    // CNTR2
            default: return 0xFFu;
        }
    }
    if (page == 1u) {
        if (reg >= 0x01u && reg <= 0x06u) return par_[reg - 1u];
        if (reg == 0x07u) return curr_;
        if (reg >= 0x08u && reg <= 0x0Fu) return mar_[reg - 8u];
        return 0xFFu;
    }
    if (page == 2u) {
        switch (reg) {
            case 0x01u: return pstart_;
            case 0x02u: return pstop_;
            case 0x04u: return tpsr_;
            case 0x0Cu: return rcr_;
            case 0x0Du: return tcr_;
            case 0x0Eu: return dcr_;
            case 0x0Fu: return imr_;
            default: return 0xFFu;
        }
    }
    return 0xFFu;
}

void PcmciaNe2000::advance_rsar(uint16_t step) {
    const uint32_t rstart = static_cast<uint32_t>(pstart_) << 8;
    const uint32_t rstop = static_cast<uint32_t>(pstop_) << 8;
    const bool in_ring = (pstop_ > pstart_ && rsar_ >= rstart && rsar_ < rstop);
    uint32_t next = static_cast<uint32_t>(rsar_) + step;
    if (in_ring && next >= rstop) {
        next = rstart + (next - rstop);
    }
    rsar_ = static_cast<uint16_t>(next & 0x7FFFu);
}

uint16_t PcmciaNe2000::read_io16(uint32_t offset) {
    if (!inserted_) return 0xFFFFu;
    const uint32_t reg = decode_io_reg(offset);
    if (reg >= 0x10u && reg < 0x18u) {
        const uint8_t hi = (rsar_ < sram_.size()) ? sram_[rsar_] : 0xFFu;
        const uint8_t lo = ((rsar_ + 1u) < sram_.size()) ? sram_[rsar_ + 1u] : 0xFFu;
        advance_rsar(2u);
        if (rbcr_ > 0) {
            rbcr_ = (rbcr_ > 2u) ? static_cast<uint16_t>(rbcr_ - 2u) : 0u;
            if (rbcr_ == 0) {
                isr_ |= 0x40u;
            }
        }
        return static_cast<uint16_t>((static_cast<uint16_t>(hi) << 8) | lo);
    }
    const uint8_t hi = read_io8(offset);
    const uint8_t lo = read_io8(offset + 1u);
    return static_cast<uint16_t>((static_cast<uint16_t>(hi) << 8) | lo);
}

void PcmciaNe2000::write_io8(uint32_t offset, uint8_t val) {
    if (!inserted_) return;
    const uint32_t reg = decode_io_reg(offset);

    // Reset port (0x18..0x1F)
    if (reg >= 0x18u) {
        soft_reset_nic();
        return;
    }

    // Remote DMA Data Port (0x10..0x17)
    if (reg >= 0x10u) {
        if (rsar_ >= 0x4000u && rsar_ < sram_.size()) {
            sram_[rsar_] = val;
        }
        const uint16_t step = (dcr_ & 0x01u) ? 2u : 1u;
        rsar_ = static_cast<uint16_t>((rsar_ + step) & 0x7FFFu);
        if (rbcr_ > 0) {
            rbcr_ = (rbcr_ > step) ? static_cast<uint16_t>(rbcr_ - step) : 0u;
            if (rbcr_ == 0) {
                isr_ |= 0x40u;  // RDC
            }
        }
        return;
    }

    if (reg == 0x00u) {
        const bool start = (val & 0x02u) != 0u;
        const bool stop = (val & 0x01u) != 0u;
        cr_ = val;
        if (stop) {
            isr_ |= 0x80u;  // RST
        } else if (start) {
            isr_ &= ~0x80u;
            deliver_pending_rx();
        }
        if ((val & 0x04u) != 0u) {  // TXP
            handle_tx_packet();
            cr_ &= ~0x04u;
        }
        return;
    }

    const uint8_t page = static_cast<uint8_t>((cr_ >> 6) & 0x3u);
    if (page == 0u) {
        switch (reg) {
            case 0x01u: pstart_ = val; break;
            case 0x02u: pstop_ = val; break;
            case 0x03u:
                bnry_ = val;
                break;
            case 0x04u: tpsr_ = val; break;
            case 0x05u: tbcr_ = static_cast<uint16_t>((tbcr_ & 0xFF00u) | val); break;
            case 0x06u: tbcr_ = static_cast<uint16_t>((tbcr_ & 0x00FFu) | (static_cast<uint16_t>(val) << 8)); break;
            case 0x07u: isr_ &= ~val; break;  // Write 1 to clear
            case 0x08u: rsar_ = static_cast<uint16_t>((rsar_ & 0xFF00u) | val); break;
            case 0x09u: rsar_ = static_cast<uint16_t>((rsar_ & 0x00FFu) | (static_cast<uint16_t>(val) << 8)); break;
            case 0x0Au: rbcr_ = static_cast<uint16_t>((rbcr_ & 0xFF00u) | val); break;
            case 0x0Bu: rbcr_ = static_cast<uint16_t>((rbcr_ & 0x00FFu) | (static_cast<uint16_t>(val) << 8)); break;
            case 0x0Cu: rcr_ = val; break;
            case 0x0Du: tcr_ = val; break;
            case 0x0Eu: dcr_ = val; break;
            case 0x0Fu: imr_ = val; break;
            default: break;
        }
        return;
    }
    if (page == 1u) {
        if (reg >= 0x01u && reg <= 0x06u) {
            par_[reg - 1u] = val;
        } else if (reg == 0x07u) {
            curr_ = val;
        } else if (reg >= 0x08u && reg <= 0x0Fu) {
            mar_[reg - 8u] = val;
        }
    }
}

void PcmciaNe2000::write_io16(uint32_t offset, uint16_t val) {
    if (!inserted_) return;
    const uint32_t reg = decode_io_reg(offset);
    if (reg >= 0x10u && reg < 0x18u) {
        if (rsar_ >= 0x4000u && rsar_ < sram_.size()) {
            sram_[rsar_] = static_cast<uint8_t>(val >> 8);
        }
        if ((rsar_ + 1u) >= 0x4000u && (rsar_ + 1u) < sram_.size()) {
            sram_[rsar_ + 1u] = static_cast<uint8_t>(val & 0xFFu);
        }
        rsar_ = static_cast<uint16_t>((rsar_ + 2u) & 0x7FFFu);
        if (rbcr_ > 0) {
            rbcr_ = (rbcr_ > 2u) ? static_cast<uint16_t>(rbcr_ - 2u) : 0u;
            if (rbcr_ == 0) {
                isr_ |= 0x40u;
            }
        }
        return;
    }
    write_io8(offset, static_cast<uint8_t>(val >> 8));
    write_io8(offset + 1u, static_cast<uint8_t>(val & 0xFFu));
}

void PcmciaNe2000::handle_tx_packet() {
    const uint32_t start = static_cast<uint32_t>(tpsr_) << 8;
    const size_t len = std::min<size_t>(tbcr_, 1518u);
    if (start >= 0x4000u && start + len <= sram_.size() && len >= 14u) {
        // Loopback mode (TCR bits 2..1 != 0)
        if ((tcr_ & 0x06u) != 0u) {
            enqueue_rx_frame(sram_.data() + start, len);
        } else {
            slirp_handle_eth(sram_.data() + start, len);
        }
    }
    tsr_ = 0x01u;  // PTX
    isr_ |= 0x02u; // PTX
}

bool PcmciaNe2000::enqueue_rx_frame(const uint8_t* data, size_t len) {
    if (!inserted_ || len < 14u || len > 1518u) return false;
    std::vector<uint8_t> pkt(data, data + len);
    if (pkt.size() < 60u) pkt.resize(60u, 0);
    rx_queue_.push_back(std::move(pkt));
    deliver_pending_rx();
    return true;
}

void PcmciaNe2000::deliver_pending_rx() {
    if ((cr_ & 0x01u) != 0u) return;  // NIC stopped
    while (!rx_queue_.empty()) {
        const auto& pkt = rx_queue_.front();
        if (!write_rx_ring(pkt.data(), pkt.size())) {
            break;
        }
        rx_queue_.pop_front();
    }
}

bool PcmciaNe2000::write_rx_ring(const uint8_t* data, size_t len) {
    if (pstop_ <= pstart_ || pstart_ < 0x40u || pstop_ > 0x80u) return false;
    const uint8_t total_len = 0;  // unused
    (void)total_len;
    const size_t packet_bytes = len + 4u;  // 4-byte NE2000 RX header
    const uint8_t pages_needed = static_cast<uint8_t>((packet_bytes + 255u) / 256u);
    const uint8_t ring_pages = static_cast<uint8_t>(pstop_ - pstart_);
    if (pages_needed >= ring_pages) return false;

    uint8_t next_page = static_cast<uint8_t>(curr_ + pages_needed);
    if (next_page >= pstop_) {
        next_page = static_cast<uint8_t>(pstart_ + (next_page - pstop_));
    }

    const uint32_t hdr_addr = static_cast<uint32_t>(curr_) << 8;
    if (hdr_addr + 4u > sram_.size()) return false;

    sram_[hdr_addr + 0] = 0x01u;  // PRX
    sram_[hdr_addr + 1] = next_page;
    sram_[hdr_addr + 2] = static_cast<uint8_t>(packet_bytes & 0xFFu);
    sram_[hdr_addr + 3] = static_cast<uint8_t>((packet_bytes >> 8) & 0xFFu);

    uint32_t dst = hdr_addr + 4u;
    const uint32_t ring_end = static_cast<uint32_t>(pstop_) << 8;
    const uint32_t ring_start = static_cast<uint32_t>(pstart_) << 8;
    for (size_t i = 0; i < len; ++i) {
        if (dst >= ring_end) dst = ring_start;
        sram_[dst++] = data[i];
    }

    curr_ = next_page;
    rsr_ = 0x01u;  // PRX
    isr_ |= 0x01u; // PRX
    return true;
}

void PcmciaNe2000::poll() {
    if (!inserted_) return;
    deliver_pending_rx();
    if (!host_net_enabled_) return;

    // 1. Poll UDP sockets
    for (size_t i = 0; i < udp_sessions_.size();) {
        auto& u = udp_sessions_[i];
        uint8_t buf[1472];
        sockaddr_in from{};
        socklen_t from_len = sizeof(from);
        const ssize_t n = recvfrom(u.fd, buf, sizeof(buf), 0,
                                   reinterpret_cast<sockaddr*>(&from), &from_len);
        if (n > 0) {
            u.idle_ticks = 0;
            std::vector<uint8_t> udp(8u + static_cast<size_t>(n), 0);
            write_be16(udp.data() + 0, u.dst_port);
            write_be16(udp.data() + 2, u.src_port);
            write_be16(udp.data() + 4, static_cast<uint16_t>(udp.size()));
            std::memcpy(udp.data() + 8, buf, static_cast<size_t>(n));
            const uint16_t csum = l4_checksum(u.dst_ip, u.src_ip, 17u, udp.data(), udp.size());
            write_be16(udp.data() + 6, csum == 0 ? 0xFFFFu : csum);
            slirp_send_ipv4(u.dst_ip, u.src_ip, 17u, udp.data(), udp.size());
            ++i;
        } else {
            ++u.idle_ticks;
            if (u.idle_ticks > 3000u) {  // ~60s
                close(u.fd);
                udp_sessions_.erase(udp_sessions_.begin() + static_cast<ptrdiff_t>(i));
            } else {
                ++i;
            }
        }
    }

    // 2. Poll TCP sockets
    for (size_t i = 0; i < tcp_sessions_.size();) {
        auto& t = tcp_sessions_[i];
        pollfd pfd{};
        pfd.fd = t.fd;
        pfd.events = (t.state == TcpSession::State::SynSent) ? POLLOUT : POLLIN;
        const int pr = ::poll(&pfd, 1, 0);
        if (t.state == TcpSession::State::SynSent) {
            if (pr > 0 && (pfd.revents & (POLLOUT | POLLERR | POLLHUP)) != 0) {
                int err = 0;
                socklen_t elen = sizeof(err);
                getsockopt(t.fd, SOL_SOCKET, SO_ERROR, &err, &elen);
                if (err == 0 && (pfd.revents & POLLERR) == 0) {
                    t.state = TcpSession::State::Established;
                    slirp_send_tcp_seg(t, 0x12u, nullptr, 0);  // SYN|ACK
                    t.host_seq += 1u;
                } else {
                    slirp_send_tcp_seg(t, 0x14u, nullptr, 0);  // RST|ACK
                    close(t.fd);
                    tcp_sessions_.erase(tcp_sessions_.begin() + static_cast<ptrdiff_t>(i));
                    continue;
                }
            }
            ++i;
            continue;
        }

        if (t.state == TcpSession::State::InboundSynSent) {
            ++t.idle_ticks;
            if (t.idle_ticks > 1500u) {
                close(t.fd);
                tcp_sessions_.erase(tcp_sessions_.begin() + static_cast<ptrdiff_t>(i));
            } else {
                ++i;
            }
            continue;
        }

        bool erase_me = false;
        if (pr > 0 && (pfd.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            const uint32_t in_flight = t.host_seq - t.guest_ack;
            if (t.guest_win == 0 || in_flight >= t.guest_win) {
                ++t.idle_ticks;
                ++i;
                continue;
            }
            const size_t max_chunk = std::min<size_t>(1400u, static_cast<size_t>(t.guest_win - in_flight));
            uint8_t buf[1400];
            const ssize_t n = recv(t.fd, buf, max_chunk, 0);
            if (n > 0) {
                t.idle_ticks = 0;
                if (t.dst_port == 21u && t.ftp_pasv_pending) {
                    const std::string reply(reinterpret_cast<const char*>(buf), static_cast<size_t>(n));
                    if (reply.rfind("227", 0) == 0) {
                        const size_t lp = reply.find('(');
                        const size_t rp = (lp != std::string::npos) ? reply.find(')', lp) : std::string::npos;
                        if (lp != std::string::npos && rp != std::string::npos) {
                            unsigned a = 0, b = 0, c = 0, d = 0, p1 = 0, p2 = 0;
                            if (std::sscanf(reply.substr(lp + 1, rp - lp - 1).c_str(),
                                            "%u,%u,%u,%u,%u,%u", &a, &b, &c, &d, &p1, &p2) == 6) {
                                t.ftp_pasv_pending = false;
                                const uint32_t pasv_ip = (a << 24) | (b << 16) | (c << 8) | d;
                                const uint16_t pasv_port = static_cast<uint16_t>((p1 << 8) | p2);
                                const uint32_t data_ip = t.ftp_data_ip;
                                const uint16_t data_port = t.ftp_data_port;
                                const uint32_t ctrl_dst_ip = t.dst_ip;
                                const int dfd = socket(AF_INET, SOCK_STREAM, 0);
                                if (dfd >= 0) {
                                    set_nonblocking_nosigpipe(dfd);
                                    sockaddr_in daddr{};
                                    daddr.sin_family = AF_INET;
                                    daddr.sin_port = htons(pasv_port);
                                    daddr.sin_addr.s_addr = htonl(pasv_ip);
                                    const int drc = connect(dfd, reinterpret_cast<const sockaddr*>(&daddr), sizeof(daddr));
                                    if (drc == 0 || errno == EINPROGRESS) {
                                        TcpSession ds;
                                        ds.fd = dfd;
                                        ds.state = TcpSession::State::InboundSynSent;
                                        ds.src_ip = data_ip;
                                        ds.src_port = data_port;
                                        ds.dst_ip = ctrl_dst_ip;
                                        ds.dst_port = 20u;
                                        ds.guest_seq = 0;
                                        ds.host_seq = next_tcp_isn_;
                                        ds.guest_ack = ds.host_seq;
                                        next_tcp_isn_ += 0x10000u;
                                        tcp_sessions_.push_back(ds);
                                        slirp_send_tcp_seg(tcp_sessions_.back(), 0x02u, nullptr, 0);  // SYN
                                        tcp_sessions_.back().host_seq += 1u;
                                    } else {
                                        close(dfd);
                                    }
                                }
                                static constexpr char kPortOk[] = "200 PORT command successful.\r\n";
                                slirp_send_tcp_seg(tcp_sessions_[i], 0x18u,
                                                   reinterpret_cast<const uint8_t*>(kPortOk),
                                                   sizeof(kPortOk) - 1u);
                                tcp_sessions_[i].host_seq += static_cast<uint32_t>(sizeof(kPortOk) - 1u);
                                ++i;
                                continue;
                            }
                        }
                    }
                }
                slirp_send_tcp_seg(t, 0x18u, buf, static_cast<size_t>(n));  // PSH|ACK
                t.host_seq += static_cast<uint32_t>(n);
            } else if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                slirp_send_tcp_seg(t, 0x11u, nullptr, 0);  // FIN|ACK
                t.host_seq += 1u;
                erase_me = true;
            }
        } else {
            ++t.idle_ticks;
            if (t.idle_ticks > 15000u) {
                erase_me = true;
            }
        }
        if (erase_me) {
            close(t.fd);
            tcp_sessions_.erase(tcp_sessions_.begin() + static_cast<ptrdiff_t>(i));
        } else {
            ++i;
        }
    }

    // 3. Poll ICMP echo sockets
    for (size_t i = 0; i < icmp_sessions_.size();) {
        auto& ic = icmp_sessions_[i];
        uint8_t buf[1500];
        sockaddr_in from{};
        socklen_t from_len = sizeof(from);
        const ssize_t n = recvfrom(ic.fd, buf, sizeof(buf), 0,
                                   reinterpret_cast<sockaddr*>(&from), &from_len);
        if (n > 0) {
            ic.idle_ticks = 0;
            const uint8_t* reply_icmp = buf;
            size_t reply_len = static_cast<size_t>(n);
            if (n >= 28 && (buf[0] & 0xF0u) == 0x40u && buf[9] == 1u) {
                const size_t ip_ihl = static_cast<size_t>(buf[0] & 0x0Fu) * 4u;
                if (ip_ihl >= 20u && static_cast<size_t>(n) > ip_ihl) {
                    reply_icmp = buf + ip_ihl;
                    reply_len = static_cast<size_t>(n) - ip_ihl;
                }
            }
            if (reply_len >= 8u && reply_icmp[0] == 0u) {  // Echo Reply
                std::vector<uint8_t> pkt(reply_icmp, reply_icmp + reply_len);
                write_be16(pkt.data() + 4, ic.guest_id);
                pkt[2] = 0u;
                pkt[3] = 0u;
                write_be16(pkt.data() + 2, ip_checksum(pkt.data(), pkt.size()));
                slirp_send_ipv4(ic.dst_ip, ic.src_ip, 1u, pkt.data(), pkt.size());
            }
            ++i;
        } else {
            ++ic.idle_ticks;
            if (ic.idle_ticks > 500u) {
                close(ic.fd);
                icmp_sessions_.erase(icmp_sessions_.begin() + static_cast<ptrdiff_t>(i));
            } else {
                ++i;
            }
        }
    }
}

void PcmciaNe2000::close_all_sockets() {
    for (const auto& u : udp_sessions_) {
        if (u.fd >= 0) close(u.fd);
    }
    udp_sessions_.clear();
    for (const auto& t : tcp_sessions_) {
        if (t.fd >= 0) close(t.fd);
    }
    tcp_sessions_.clear();
    for (const auto& ic : icmp_sessions_) {
        if (ic.fd >= 0) close(ic.fd);
    }
    icmp_sessions_.clear();
}

void PcmciaNe2000::slirp_handle_eth(const uint8_t* frame, size_t len) {
    if (len < 14u) return;
    const uint16_t ethertype = read_be16(frame + 12);
    if (ethertype == 0x0806u) {
        slirp_handle_arp(frame, len);
    } else if (ethertype == 0x0800u) {
        slirp_handle_ipv4(frame + 14, len - 14u);
    }
}

void PcmciaNe2000::slirp_handle_arp(const uint8_t* frame, size_t len) {
    if (len < 42u) return;
    const uint8_t* arp = frame + 14;
    if (read_be16(arp + 0) != 1u || read_be16(arp + 2) != 0x0800u) return;
    if (read_be16(arp + 6) != 1u) return;  // ARP Request
    const uint32_t target_ip = read_be32(arp + 24);
    if (target_ip != kGatewayIp && target_ip != kDnsIp) return;

    uint8_t reply[28];
    write_be16(reply + 0, 1u);       // Ethernet
    write_be16(reply + 2, 0x0800u);  // IPv4
    reply[4] = 6;
    reply[5] = 4;
    write_be16(reply + 6, 2u);       // ARP Reply
    std::memcpy(reply + 8, kGatewayMac, 6);
    write_be32(reply + 14, target_ip);
    std::memcpy(reply + 18, arp + 8, 6);
    std::memcpy(reply + 24, arp + 14, 4);
    slirp_send_eth(arp + 8, 0x0806u, reply, sizeof(reply));
}

void PcmciaNe2000::slirp_handle_ipv4(const uint8_t* ip, size_t len) {
    if (len < 20u || (ip[0] >> 4) != 4u) return;
    const size_t ihl = static_cast<size_t>(ip[0] & 0x0Fu) * 4u;
    const size_t total_len = read_be16(ip + 2);
    if (ihl < 20u || total_len < ihl || total_len > len) return;
    const uint8_t proto = ip[9];
    if (proto == 1u) {
        slirp_handle_icmp(ip, ihl, total_len);
    } else if (proto == 17u) {
        slirp_handle_udp(ip, ihl, total_len);
    } else if (proto == 6u) {
        slirp_handle_tcp(ip, ihl, total_len);
    }
}

void PcmciaNe2000::slirp_handle_icmp(const uint8_t* ip, size_t ihl, size_t total_len) {
    if (total_len < ihl + 8u) return;
    const uint8_t* icmp = ip + ihl;
    if (icmp[0] != 8u) return;  // Echo Request
    const uint32_t src_ip = read_be32(ip + 12);
    const uint32_t dst_ip = read_be32(ip + 16);
    if (dst_ip == kGatewayIp || dst_ip == kDnsIp) {
        std::vector<uint8_t> reply(icmp, ip + total_len);
        reply[0] = 0u;  // Echo Reply
        reply[2] = 0u;
        reply[3] = 0u;
        const uint16_t csum = ip_checksum(reply.data(), reply.size());
        write_be16(reply.data() + 2, csum);
        slirp_send_ipv4(dst_ip, src_ip, 1u, reply.data(), reply.size());
        return;
    }

    if (!host_net_enabled_ || dst_ip == 0xFFFFFFFFu) return;

    const size_t icmp_len = total_len - ihl;
    const uint16_t guest_id = read_be16(icmp + 4);
    int fd = -1;
    for (auto& ic : icmp_sessions_) {
        if (ic.src_ip == src_ip && ic.dst_ip == dst_ip && ic.guest_id == guest_id) {
            ic.idle_ticks = 0;
            fd = ic.fd;
            break;
        }
    }
    if (fd < 0) {
        fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP);
        if (fd < 0) return;
        const int fl = fcntl(fd, F_GETFL, 0);
        if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
        if (icmp_sessions_.size() >= 16u) {
            close(icmp_sessions_.front().fd);
            icmp_sessions_.erase(icmp_sessions_.begin());
        }
        icmp_sessions_.push_back({fd, src_ip, dst_ip, guest_id, 0u});
    }

    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = htonl(dst_ip);
    sendto(fd, icmp, icmp_len, 0, reinterpret_cast<const sockaddr*>(&dst), sizeof(dst));
}

void PcmciaNe2000::slirp_handle_udp(const uint8_t* ip, size_t ihl, size_t total_len) {
    if (total_len < ihl + 8u) return;
    const uint8_t* udp = ip + ihl;
    const uint16_t src_port = read_be16(udp + 0);
    const uint16_t dst_port = read_be16(udp + 2);
    const size_t udp_len = read_be16(udp + 4);
    if (udp_len < 8u || ihl + udp_len > total_len) return;
    const uint8_t* payload = udp + 8;
    const size_t payload_len = udp_len - 8u;

    if (dst_port == 67u && src_port == 68u) {
        slirp_handle_dhcp(payload, payload_len);
        return;
    }
    if (!host_net_enabled_) return;

    const uint32_t src_ip = read_be32(ip + 12);
    const uint32_t dst_ip = read_be32(ip + 16);
    const uint32_t real_dst = (dst_ip == kGatewayIp || dst_ip == kDnsIp) ? kPublicDnsIp : dst_ip;

    int fd = -1;
    for (auto& u : udp_sessions_) {
        if (u.src_port == src_port && u.dst_ip == dst_ip && u.dst_port == dst_port) {
            fd = u.fd;
            u.idle_ticks = 0;
            break;
        }
    }
    if (fd < 0) {
        fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) return;
        set_nonblocking_nosigpipe(fd);
        udp_sessions_.push_back({fd, src_ip, src_port, dst_ip, dst_port, 0});
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(dst_port);
    addr.sin_addr.s_addr = htonl(real_dst);
    (void)sendto(fd, payload, payload_len, 0, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
}

void PcmciaNe2000::slirp_handle_dhcp(const uint8_t* p, size_t len) {
    if (len < 240u || p[0] != 1u) return;  // BOOTREQUEST
    if (read_be32(p + 236) != 0x63825363u) return;  // DHCP magic cookie

    uint8_t msg_type = 0;
    size_t opt_off = 240u;
    while (opt_off < len) {
        const uint8_t code = p[opt_off++];
        if (code == 255u) break;
        if (code == 0u) continue;
        if (opt_off >= len) break;
        const uint8_t olen = p[opt_off++];
        if (opt_off + olen > len) break;
        if (code == 53u && olen >= 1u) msg_type = p[opt_off];
        opt_off += olen;
    }
    if (msg_type != 1u && msg_type != 3u) return;  // DISCOVER or REQUEST
    const uint8_t reply_type = (msg_type == 1u) ? 2u : 5u;  // OFFER or ACK

    std::vector<uint8_t> dhcp(300u, 0);
    dhcp[0] = 2u;  // BOOTREPLY
    dhcp[1] = 1u;  // Ethernet
    dhcp[2] = 6u;
    std::memcpy(dhcp.data() + 4, p + 4, 4);    // xid
    write_be32(dhcp.data() + 16, kGuestIp);    // yiaddr
    write_be32(dhcp.data() + 20, kGatewayIp);  // siaddr
    std::memcpy(dhcp.data() + 28, p + 28, 16); // chaddr
    write_be32(dhcp.data() + 236, 0x63825363u);

    size_t o = 240u;
    dhcp[o++] = 53u; dhcp[o++] = 1u; dhcp[o++] = reply_type;
    dhcp[o++] = 54u; dhcp[o++] = 4u; write_be32(dhcp.data() + o, kGatewayIp); o += 4;
    dhcp[o++] = 51u; dhcp[o++] = 4u; write_be32(dhcp.data() + o, 86400u); o += 4;
    dhcp[o++] = 1u;  dhcp[o++] = 4u; write_be32(dhcp.data() + o, kSubnetMask); o += 4;
    dhcp[o++] = 3u;  dhcp[o++] = 4u; write_be32(dhcp.data() + o, kGatewayIp); o += 4;
    dhcp[o++] = 6u;  dhcp[o++] = 4u; write_be32(dhcp.data() + o, kDnsIp); o += 4;
    dhcp[o++] = 255u;

    std::vector<uint8_t> udp(8u + dhcp.size(), 0);
    write_be16(udp.data() + 0, 67u);
    write_be16(udp.data() + 2, 68u);
    write_be16(udp.data() + 4, static_cast<uint16_t>(udp.size()));
    std::memcpy(udp.data() + 8, dhcp.data(), dhcp.size());
    const uint16_t csum = l4_checksum(kGatewayIp, 0xFFFFFFFFu, 17u, udp.data(), udp.size());
    write_be16(udp.data() + 6, csum == 0 ? 0xFFFFu : csum);
    slirp_send_ipv4(kGatewayIp, 0xFFFFFFFFu, 17u, udp.data(), udp.size());
}

void PcmciaNe2000::slirp_handle_tcp(const uint8_t* ip, size_t ihl, size_t total_len) {
    if (!host_net_enabled_ || total_len < ihl + 20u) return;
    const uint8_t* tcp = ip + ihl;
    const size_t data_off = static_cast<size_t>((tcp[12] >> 4) & 0x0Fu) * 4u;
    if (data_off < 20u || ihl + data_off > total_len) return;

    const uint32_t src_ip = read_be32(ip + 12);
    const uint32_t dst_ip = read_be32(ip + 16);
    const uint16_t src_port = read_be16(tcp + 0);
    const uint16_t dst_port = read_be16(tcp + 2);
    const uint32_t seq = read_be32(tcp + 4);
    const uint8_t flags = tcp[13];
    const uint16_t win = read_be16(tcp + 14);
    const uint8_t* payload = tcp + data_off;
    const size_t payload_len = total_len - ihl - data_off;

    for (size_t i = 0; i < tcp_sessions_.size(); ++i) {
        auto& s = tcp_sessions_[i];
        if (s.src_port == src_port && s.dst_ip == dst_ip && s.dst_port == dst_port) {
            s.idle_ticks = 0;
            s.guest_win = win;
            if ((flags & 0x10u) != 0u) {
                const uint32_t ack = read_be32(tcp + 8);
                if (static_cast<int32_t>(ack - s.guest_ack) > 0) {
                    s.guest_ack = ack;
                }
            }
            if ((flags & 0x04u) != 0u) {  // RST
                close(s.fd);
                tcp_sessions_.erase(tcp_sessions_.begin() + static_cast<ptrdiff_t>(i));
                return;
            }
            if (s.state == TcpSession::State::InboundSynSent) {
                if ((flags & 0x12u) == 0x12u) {  // SYN|ACK from Amiga
                    s.guest_seq = seq + 1u;
                    s.guest_win = win;
                    s.guest_ack = read_be32(tcp + 8);
                    slirp_send_tcp_seg(s, 0x10u, nullptr, 0);  // ACK
                    s.state = TcpSession::State::Established;
                }
                return;
            }
            if (payload_len > 0 && seq == s.guest_seq) {
                if (s.dst_port == 21u && payload_len >= 5u &&
                    (std::memcmp(payload, "PORT ", 5) == 0 || std::memcmp(payload, "port ", 5) == 0)) {
                    const std::string cmd(reinterpret_cast<const char*>(payload), payload_len);
                    unsigned a = 0, b = 0, c = 0, d = 0, p1 = 0, p2 = 0;
                    if (std::sscanf(cmd.c_str() + 5, "%u,%u,%u,%u,%u,%u", &a, &b, &c, &d, &p1, &p2) == 6) {
                        s.ftp_pasv_pending = true;
                        s.ftp_data_ip = (a << 24) | (b << 16) | (c << 8) | d;
                        s.ftp_data_port = static_cast<uint16_t>((p1 << 8) | p2);
                        static constexpr char kPasv[] = "PASV\r\n";
                        (void)send(s.fd, kPasv, sizeof(kPasv) - 1u, 0);
                        s.guest_seq += static_cast<uint32_t>(payload_len);
                        slirp_send_tcp_seg(s, 0x10u, nullptr, 0);  // ACK
                        return;
                    }
                }
                const ssize_t sent = send(s.fd, payload, payload_len, 0);
                if (sent > 0) {
                    s.guest_seq += static_cast<uint32_t>(sent);
                    slirp_send_tcp_seg(s, 0x10u, nullptr, 0);  // ACK
                }
            }
            if ((flags & 0x01u) != 0u) {  // FIN
                s.guest_seq += 1u;
                slirp_send_tcp_seg(s, 0x11u, nullptr, 0);  // FIN|ACK
                close(s.fd);
                tcp_sessions_.erase(tcp_sessions_.begin() + static_cast<ptrdiff_t>(i));
            }
            return;
        }
    }

    if ((flags & 0x02u) != 0u) {  // SYN
        const int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return;
        set_nonblocking_nosigpipe(fd);

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(dst_port);
        addr.sin_addr.s_addr = htonl(dst_ip);
        const int rc = connect(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
        if (rc < 0 && errno != EINPROGRESS) {
            close(fd);
            return;
        }
        TcpSession sess;
        sess.fd = fd;
        sess.state = (rc == 0) ? TcpSession::State::Established : TcpSession::State::SynSent;
        sess.src_ip = src_ip;
        sess.src_port = src_port;
        sess.dst_ip = dst_ip;
        sess.dst_port = dst_port;
        sess.guest_seq = seq + 1u;
        sess.host_seq = next_tcp_isn_;
        sess.guest_ack = sess.host_seq;
        next_tcp_isn_ += 0x10000u;
        sess.guest_win = win;
        tcp_sessions_.push_back(sess);
        if (rc == 0) {
            slirp_send_tcp_seg(tcp_sessions_.back(), 0x12u, nullptr, 0);
            tcp_sessions_.back().host_seq += 1u;
        }
    }
}

void PcmciaNe2000::slirp_send_tcp_seg(TcpSession& s, uint8_t flags,
                                      const uint8_t* payload, size_t len) {
    std::vector<uint8_t> seg(20u + len, 0);
    write_be16(seg.data() + 0, s.dst_port);
    write_be16(seg.data() + 2, s.src_port);
    write_be32(seg.data() + 4, s.host_seq);
    write_be32(seg.data() + 8, s.guest_seq);
    seg[12] = 0x50u;  // 20-byte TCP header
    seg[13] = flags;
    write_be16(seg.data() + 14, 16384u);
    if (len > 0 && payload != nullptr) {
        std::memcpy(seg.data() + 20, payload, len);
    }
    const uint16_t csum = l4_checksum(s.dst_ip, s.src_ip, 6u, seg.data(), seg.size());
    write_be16(seg.data() + 16, csum);
    slirp_send_ipv4(s.dst_ip, s.src_ip, 6u, seg.data(), seg.size());
}

void PcmciaNe2000::slirp_send_ipv4(uint32_t src_ip, uint32_t dst_ip, uint8_t proto,
                                   const uint8_t* payload, size_t len) {
    std::vector<uint8_t> pkt(20u + len, 0);
    pkt[0] = 0x45u;
    write_be16(pkt.data() + 2, static_cast<uint16_t>(pkt.size()));
    pkt[8] = 64u;
    pkt[9] = proto;
    write_be32(pkt.data() + 12, src_ip);
    write_be32(pkt.data() + 16, dst_ip);
    write_be16(pkt.data() + 10, ip_checksum(pkt.data(), 20u));
    if (len > 0 && payload != nullptr) {
        std::memcpy(pkt.data() + 20, payload, len);
    }
    const uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    const uint8_t* dmac = (dst_ip == 0xFFFFFFFFu) ? bcast : par_.data();
    slirp_send_eth(dmac, 0x0800u, pkt.data(), pkt.size());
}

void PcmciaNe2000::slirp_send_eth(const uint8_t* dst_mac, uint16_t ethertype,
                                  const uint8_t* payload, size_t len) {
    std::vector<uint8_t> frame(14u + len, 0);
    std::memcpy(frame.data() + 0, dst_mac, 6);
    std::memcpy(frame.data() + 6, kGatewayMac, 6);
    write_be16(frame.data() + 12, ethertype);
    if (len > 0 && payload != nullptr) {
        std::memcpy(frame.data() + 14, payload, len);
    }
    enqueue_rx_frame(frame.data(), frame.size());
}

uint32_t decode_io_reg(uint32_t offset) {
    // Gayle PCMCIA maps odd 8-bit ISA/NE2000 registers at +64 KB ($A30000) on even offsets.
    if ((offset & 0x10000u) != 0u) {
        return (offset & 0x1Eu) | 1u;
    }
    return offset & 0x1Fu;
}

}  // namespace amiga
