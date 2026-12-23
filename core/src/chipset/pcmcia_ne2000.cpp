#include "amiga/pcmcia_ne2000.hpp"

#include <algorithm>
#include <cstring>

namespace amiga {

namespace {

uint32_t decode_io_reg(uint32_t offset) {
    // Gayle PCMCIA maps odd 8-bit ISA/NE2000 registers at +64 KB ($A30000) on even offsets.
    if ((offset & 0x10000u) != 0u) {
        return (offset & 0x1Eu) | 1u;
    }
    return offset & 0x1Fu;
}

uint8_t ne2000_mcast_hash(const uint8_t* mac) {
    uint32_t crc = 0xFFFFFFFFu;
    for (int i = 0; i < 6; ++i) {
        uint8_t cur = mac[i];
        for (int b = 0; b < 8; ++b) {
            const bool carry = ((crc >> 31) ^ (cur & 1u)) != 0u;
            crc <<= 1;
            if (carry) crc ^= 0x04C11DB7u;
            cur >>= 1;
        }
    }
    return static_cast<uint8_t>(crc >> 26);
}

}  // namespace

PcmciaNe2000::PcmciaNe2000() {
    slirp_.set_rx_callback([this](const uint8_t* data, size_t len) {
        enqueue_rx_frame(data, len);
    });
    init_cis_and_prom();
    soft_reset_nic();
}

PcmciaNe2000::~PcmciaNe2000() {
    slirp_.reset();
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
            slirp_.reset();
            rx_queue_.clear();
        } else {
            soft_reset_nic();
        }
    }
}

void PcmciaNe2000::reset() {
    slirp_.reset();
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
    slirp_.set_guest_mac(par_);
    mar_.fill(0);
    cntr0_ = 0;
    cntr1_ = 0;
    cntr2_ = 0;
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
            case 0x0Du: { const uint8_t v = cntr0_; cntr0_ = 0; return v; }    // CNTR0
            case 0x0Eu: { const uint8_t v = cntr1_; cntr1_ = 0; return v; }    // CNTR1
            case 0x0Fu: { const uint8_t v = cntr2_; cntr2_ = 0; return v; }    // CNTR2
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
    if (page == 3u) {
        return 0x00u;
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
        advance_rsar(1u);
        const uint8_t lo = (rsar_ < sram_.size()) ? sram_[rsar_] : 0xFFu;
        advance_rsar(1u);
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
                deliver_pending_rx();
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
            slirp_.set_guest_mac(par_);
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
            slirp_.handle_eth(sram_.data() + start, len);
        }
    }
    tsr_ = 0x01u;  // PTX
    isr_ |= 0x02u; // PTX
}

bool PcmciaNe2000::enqueue_rx_frame(const uint8_t* data, size_t len) {
    if (!inserted_ || len < 14u || len > 1518u) return false;
    const bool promisc = (rcr_ & 0x10u) != 0u;
    if (!promisc) {
        const bool is_bcast = (data[0] == 0xFFu && data[1] == 0xFFu && data[2] == 0xFFu &&
                               data[3] == 0xFFu && data[4] == 0xFFu && data[5] == 0xFFu);
        const bool is_mcast = !is_bcast && ((data[0] & 0x01u) != 0u);
        const bool is_unicast_self = (std::memcmp(data, par_.data(), 6) == 0);
        if (is_bcast) {
            if ((rcr_ & 0x04u) == 0u && rcr_ != 0u) return false;
        } else if (is_mcast) {
            if ((rcr_ & 0x08u) == 0u) return false;
            const uint8_t h = ne2000_mcast_hash(data);
            if ((mar_[h >> 3] & (1u << (h & 7u))) == 0u) return false;
        } else if (!is_unicast_self) {
            return false;
        }
    }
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
    if (curr_ < pstart_ || curr_ >= pstop_) curr_ = pstart_;
    if (bnry_ < pstart_ || bnry_ >= pstop_) bnry_ = pstart_;
    const size_t packet_bytes = len + 4u;  // 4-byte NE2000 RX header
    const uint16_t pages_needed = static_cast<uint16_t>((packet_bytes + 255u) / 256u);
    const uint16_t ring_pages = static_cast<uint16_t>(pstop_ - pstart_);
    if (pages_needed >= ring_pages) return false;

    const uint16_t free_pages = (curr_ >= bnry_)
                                    ? static_cast<uint16_t>(ring_pages - (curr_ - bnry_))
                                    : static_cast<uint16_t>(bnry_ - curr_);
    if (free_pages <= pages_needed) {
        isr_ |= 0x10u;  // OVW (Overwrite Warning)
        if (cntr2_ < 0xFFu) ++cntr2_;  // Missed packet counter
        return false;
    }

    uint16_t next_page16 = static_cast<uint16_t>(curr_) + pages_needed;
    if (next_page16 >= pstop_) {
        next_page16 = static_cast<uint16_t>(pstart_) + (next_page16 - pstop_);
    }
    const uint8_t next_page = static_cast<uint8_t>(next_page16);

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
    slirp_.poll();
}

}  // namespace amiga
