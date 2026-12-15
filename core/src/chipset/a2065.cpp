#include "amiga/a2065.hpp"

#include <algorithm>
#include <cstring>

namespace amiga {

namespace {
constexpr uint16_t CSR0_ERR  = 0x8000u;
constexpr uint16_t CSR0_MISS = 0x1000u;
constexpr uint16_t CSR0_RINT = 0x0400u;
constexpr uint16_t CSR0_TINT = 0x0200u;
constexpr uint16_t CSR0_IDON = 0x0100u;
constexpr uint16_t CSR0_INTR = 0x0080u;
constexpr uint16_t CSR0_INEA = 0x0040u;
constexpr uint16_t CSR0_RXON = 0x0020u;
constexpr uint16_t CSR0_TXON = 0x0010u;
constexpr uint16_t CSR0_TDMD = 0x0008u;
constexpr uint16_t CSR0_STOP = 0x0004u;
constexpr uint16_t CSR0_STRT = 0x0002u;
constexpr uint16_t CSR0_INIT = 0x0001u;
}  // namespace

A2065Ethernet::A2065Ethernet() {
    slirp_.set_guest_mac(mac_);
    slirp_.set_rx_callback([this](const uint8_t* data, size_t len) {
        enqueue_rx_frame(data, len);
    });
    reset();
}

A2065Ethernet::~A2065Ethernet() {
    slirp_.reset();
}

void A2065Ethernet::set_inserted(bool inserted) {
    if (inserted_ == inserted) return;
    inserted_ = inserted;
    if (!inserted_) {
        slirp_.reset();
        rx_queue_.clear();
        configured_ = false;
        shut_up_ = false;
        base_addr_ = 0;
    }
}

void A2065Ethernet::reset() {
    slirp_.reset();
    rx_queue_.clear();
    configured_ = false;
    shut_up_ = false;
    base_addr_ = 0;
    config_hi_ = 0;
    sram_.fill(0);
    csr_ = {CSR0_STOP, 0, 0, 0};
    rap_ = 0;
    mode_ = 0;
    rx_ring_addr_ = 0;
    tx_ring_addr_ = 0;
    rx_ring_len_ = 1;
    tx_ring_len_ = 1;
    rx_idx_ = 0;
    tx_idx_ = 0;
    slirp_.set_guest_mac(mac_);
}

bool A2065Ethernet::irq_pending() const {
    return inserted_ && ((csr_[0] & CSR0_INEA) != 0u) && ((csr_[0] & CSR0_INTR) != 0u);
}

uint8_t A2065Ethernet::read_autoconfig8(uint32_t offset) const {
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
        case 0x04: return nibble(0x70u, true, true);    // Product 112 (A2065)
        case 0x06: return nibble(0x70u, false, true);
        case 0x08: return nibble(0x00u, true, true);    // Flags
        case 0x0A: return nibble(0x00u, false, true);
        case 0x10: return nibble(0x02u, true, true);    // Manufacturer 0x0202 (Commodore)
        case 0x12: return nibble(0x02u, false, true);
        case 0x14: return nibble(0x02u, true, true);
        case 0x16: return nibble(0x02u, false, true);
        case 0x18: return nibble(0x00u, true, true);    // Serial: 0x00801234 (MAC low 3B = 80:12:34)
        case 0x1A: return nibble(0x00u, false, true);
        case 0x1C: return nibble(mac_[3], true, true);
        case 0x1E: return nibble(mac_[3], false, true);
        case 0x20: return nibble(mac_[4], true, true);
        case 0x22: return nibble(mac_[4], false, true);
        case 0x24: return nibble(mac_[5], true, true);
        case 0x26: return nibble(mac_[5], false, true);
        default: return 0xFFu;
    }
}

void A2065Ethernet::write_autoconfig8(uint32_t offset, uint8_t val) {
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

bool A2065Ethernet::handles_read(uint32_t addr) const {
    return inserted_ && configured_ && addr >= base_addr_ && addr < base_addr_ + 0x10000u;
}

bool A2065Ethernet::handles_write(uint32_t addr) const {
    return handles_read(addr);
}

uint16_t A2065Ethernet::sram_read16(uint16_t lance_addr) const {
    const uint16_t a = lance_addr & 0x7FFEu;
    return static_cast<uint16_t>((static_cast<uint16_t>(sram_[a]) << 8) | sram_[a + 1u]);
}

void A2065Ethernet::sram_write16(uint16_t lance_addr, uint16_t val) {
    const uint16_t a = lance_addr & 0x7FFEu;
    sram_[a] = static_cast<uint8_t>((val >> 8) & 0xFFu);
    sram_[a + 1u] = static_cast<uint8_t>(val & 0xFFu);
}

uint8_t A2065Ethernet::read8(uint32_t addr) {
    if (!handles_read(addr)) return 0xFFu;
    const uint32_t off = addr - base_addr_;
    if (off >= 0x8000u) {
        return sram_[off - 0x8000u];
    }
    const uint16_t w = read16(addr & ~1u);
    return static_cast<uint8_t>((off & 1u) ? (w & 0xFFu) : (w >> 8));
}

uint16_t A2065Ethernet::read16(uint32_t addr) {
    if (!handles_read(addr)) return 0xFFFFu;
    const uint32_t off = addr - base_addr_;
    if (off >= 0x8000u) {
        const uint32_t so = (off - 0x8000u) & 0x7FFEu;
        return static_cast<uint16_t>((static_cast<uint16_t>(sram_[so]) << 8) | sram_[so + 1u]);
    }
    if ((off & 2u) != 0u) {
        return rap_;
    }
    if (rap_ == 0u) {
        const uint16_t irq_bits = CSR0_MISS | CSR0_RINT | CSR0_TINT | CSR0_IDON | 0x4000u | 0x2000u | 0x0800u;
        if ((csr_[0] & irq_bits) != 0u) {
            csr_[0] |= CSR0_INTR;
        } else {
            csr_[0] &= static_cast<uint16_t>(~CSR0_INTR);
        }
    }
    return csr_[rap_ & 3u];
}

void A2065Ethernet::write8(uint32_t addr, uint8_t val) {
    if (!handles_write(addr)) return;
    const uint32_t off = addr - base_addr_;
    if (off >= 0x8000u) {
        sram_[off - 0x8000u] = val;
        return;
    }
    const uint16_t cur = read16(addr & ~1u);
    const uint16_t next = (off & 1u)
        ? static_cast<uint16_t>((cur & 0xFF00u) | val)
        : static_cast<uint16_t>((cur & 0x00FFu) | (static_cast<uint16_t>(val) << 8));
    write16(addr & ~1u, next);
}

void A2065Ethernet::write16(uint32_t addr, uint16_t val) {
    if (!handles_write(addr)) return;
    const uint32_t off = addr - base_addr_;
    if (off >= 0x8000u) {
        const uint32_t so = (off - 0x8000u) & 0x7FFEu;
        sram_[so] = static_cast<uint8_t>((val >> 8) & 0xFFu);
        sram_[so + 1u] = static_cast<uint8_t>(val & 0xFFu);
        return;
    }
    if ((off & 2u) != 0u) {
        rap_ = static_cast<uint8_t>(val & 3u);
        return;
    }
    if (rap_ == 0u) {
        // Write-1-to-clear interrupt/error flags
        const uint16_t w1c = val & (CSR0_MISS | CSR0_RINT | CSR0_TINT | CSR0_IDON | 0x4000u | 0x2000u | 0x0800u);
        csr_[0] &= static_cast<uint16_t>(~w1c);

        if ((val & CSR0_STOP) != 0u) {
            csr_[0] = CSR0_STOP;
            return;
        }
        if ((val & CSR0_INEA) != 0u) {
            csr_[0] |= CSR0_INEA;
        } else {
            csr_[0] &= static_cast<uint16_t>(~CSR0_INEA);
        }
        if ((val & CSR0_INIT) != 0u) {
            csr_[0] &= static_cast<uint16_t>(~CSR0_STOP);
            csr_[0] |= CSR0_INIT;
            handle_init_block();
        }
        if ((val & CSR0_STRT) != 0u) {
            csr_[0] &= static_cast<uint16_t>(~CSR0_STOP);
            csr_[0] |= CSR0_STRT;
            if ((mode_ & 0x0001u) == 0u) csr_[0] |= CSR0_RXON;
            if ((mode_ & 0x0002u) == 0u) csr_[0] |= CSR0_TXON;
            deliver_pending_rx();
        }
        if ((val & CSR0_TDMD) != 0u && (csr_[0] & CSR0_TXON) != 0u) {
            scan_tx_ring();
        }
        const uint16_t irq_bits = CSR0_MISS | CSR0_RINT | CSR0_TINT | CSR0_IDON | 0x4000u | 0x2000u | 0x0800u;
        if ((csr_[0] & irq_bits) != 0u) {
            csr_[0] |= CSR0_INTR;
        } else {
            csr_[0] &= static_cast<uint16_t>(~CSR0_INTR);
        }
    } else if ((csr_[0] & CSR0_STOP) != 0u) {
        csr_[rap_ & 3u] = val;
    }
}

void A2065Ethernet::handle_init_block() {
    const uint16_t init_addr = static_cast<uint16_t>(csr_[1] & 0x7FFEu);
    mode_ = sram_read16(init_addr + 0u);
    std::array<uint8_t, 6> padr{};
    for (int i = 0; i < 6; ++i) {
        padr[static_cast<size_t>(i)] = sram_[(init_addr + 2u + static_cast<uint16_t>(i)) & 0x7FFFu];
    }
    // If driver programmed a non-zero MAC, use it for SLIRP replies
    if ((padr[0] | padr[1] | padr[2] | padr[3] | padr[4] | padr[5]) != 0u) {
        slirp_.set_guest_mac(padr);
    }
    rx_ring_addr_ = sram_read16(init_addr + 16u) & 0x7FF8u;
    const uint16_t rlen_hi = sram_read16(init_addr + 18u);
    rx_ring_len_ = static_cast<uint16_t>(1u << ((rlen_hi >> 13) & 7u));
    tx_ring_addr_ = sram_read16(init_addr + 20u) & 0x7FF8u;
    const uint16_t tlen_hi = sram_read16(init_addr + 22u);
    tx_ring_len_ = static_cast<uint16_t>(1u << ((tlen_hi >> 13) & 7u));
    rx_idx_ = 0;
    tx_idx_ = 0;
    csr_[0] |= CSR0_IDON | CSR0_INTR;
}

void A2065Ethernet::scan_tx_ring() {
    for (uint16_t checked = 0; checked < tx_ring_len_; ++checked) {
        const uint16_t desc = static_cast<uint16_t>((tx_ring_addr_ + tx_idx_ * 8u) & 0x7FF8u);
        const uint16_t tmd0 = sram_read16(desc + 0u);
        const uint16_t tmd1 = sram_read16(desc + 2u);
        const uint16_t tmd2 = sram_read16(desc + 4u);
        if ((tmd1 & 0x8000u) == 0u) {
            break;  // OWN == 0: no more packets to transmit
        }
        const uint16_t buf_addr = tmd0 & 0x7FFFu;
        const size_t len = std::min<size_t>(static_cast<uint16_t>((~tmd2 + 1u) & 0x0FFFu), 1518u);
        if (len >= 14u && static_cast<size_t>(buf_addr) + len <= sram_.size()) {
            if ((mode_ & 0x0004u) != 0u) {
                enqueue_rx_frame(sram_.data() + buf_addr, len);
            } else {
                slirp_.handle_eth(sram_.data() + buf_addr, len);
            }
        }
        sram_write16(desc + 2u, static_cast<uint16_t>(tmd1 & ~0x8000u));  // Clear OWN
        sram_write16(desc + 6u, 0u);
        csr_[0] |= CSR0_TINT | CSR0_INTR;
        tx_idx_ = static_cast<uint16_t>((tx_idx_ + 1u) % tx_ring_len_);
    }
}

bool A2065Ethernet::enqueue_rx_frame(const uint8_t* data, size_t len) {
    if (!inserted_ || len < 14u || len > 1518u) return false;
    std::vector<uint8_t> pkt(data, data + len);
    if (pkt.size() < 60u) pkt.resize(60u, 0);
    rx_queue_.push_back(std::move(pkt));
    deliver_pending_rx();
    return true;
}

void A2065Ethernet::deliver_pending_rx() {
    if ((csr_[0] & CSR0_RXON) == 0u) return;
    while (!rx_queue_.empty()) {
        const auto& pkt = rx_queue_.front();
        if (!write_rx_ring(pkt.data(), pkt.size())) {
            break;
        }
        rx_queue_.pop_front();
    }
}

bool A2065Ethernet::write_rx_ring(const uint8_t* data, size_t len) {
    if (rx_ring_len_ == 0u) return false;
    const uint16_t desc = static_cast<uint16_t>((rx_ring_addr_ + rx_idx_ * 8u) & 0x7FF8u);
    const uint16_t rmd0 = sram_read16(desc + 0u);
    const uint16_t rmd1 = sram_read16(desc + 2u);
    const uint16_t rmd2 = sram_read16(desc + 4u);
    if ((rmd1 & 0x8000u) == 0u) {
        csr_[0] |= CSR0_MISS | CSR0_ERR | CSR0_INTR;
        return false;
    }
    const uint16_t buf_addr = rmd0 & 0x7FFFu;
    const size_t cap = (~rmd2 + 1u) & 0x0FFFu;
    const size_t copy_len = std::min<size_t>(len, cap);
    if (static_cast<size_t>(buf_addr) + copy_len > sram_.size()) return false;
    std::memcpy(sram_.data() + buf_addr, data, copy_len);

    // Clear OWN, set STP|ENP (0x0300), write MCNT (including 4-byte FCS)
    const uint16_t new_rmd1 = static_cast<uint16_t>((rmd1 & ~0x8000u) | 0x0300u);
    sram_write16(desc + 2u, new_rmd1);
    sram_write16(desc + 6u, static_cast<uint16_t>((copy_len + 4u) & 0x0FFFu));
    csr_[0] |= CSR0_RINT | CSR0_INTR;
    rx_idx_ = static_cast<uint16_t>((rx_idx_ + 1u) % rx_ring_len_);
    return true;
}

void A2065Ethernet::poll() {
    if (!inserted_) return;
    deliver_pending_rx();
    slirp_.poll();
}

}  // namespace amiga
