/*
 * Village Tronic Picasso II / Picasso IV & Cirrus Logic CL-GD5428 / CL-GD5446
 *
 * Zorro II / Zorro III bridge & register map adapted from:
 *   Amiberry / WinUAE gfxboard.cpp (GPLv2+, Toni Wilen et al.)
 * Cirrus Logic CL-GD54xx SVGA & BitBLT engine adapted from:
 *   QEMU hw/display/cirrus_vga.c (MIT License, Fabrice Bellard / QEMU contributors)
 */

#include "amiga/picasso.hpp"
#include "amiga/bus.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace amiga {

namespace {

bool p4_trace_enabled() {
    static const bool enabled = std::getenv("AMI_PICASSO_IV_TRACE") != nullptr;
    return enabled;
}

void trace_p4_vram_write(uint32_t off, unsigned size, uint32_t value) {
    if (!p4_trace_enabled() || off < 0x00800000u || off >= 0x01800000u) return;
    const uint32_t vram_off = off & 0x003FFFFFu;
    if (vram_off >= 0x003F8000u && vram_off < 0x003F8400u) {
        static unsigned glyph_writes = 0;
        if (glyph_writes++ < 800u)
            std::fprintf(stderr, "[PIV] glyph-write off=%08x size=%u value=%08x\n", off, size, value);
    }
    static unsigned counts[4][3]{};
    const unsigned bank = (off - 0x00800000u) / 0x00400000u;
    const unsigned width = size == 1u ? 0u : (size == 2u ? 1u : 2u);
    if (counts[bank][width]++ < 4u) {
        std::fprintf(stderr, "[PIV] vram-write off=%08x size=%u value=%08x\n", off, size, value);
    }
}

inline uint32_t pack_host_bgra(uint8_t r, uint8_t g, uint8_t b) {
    return 0xFF000000u | (static_cast<uint32_t>(r) << 16) |
           (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
}

inline uint16_t bswap16(uint16_t v) {
    return static_cast<uint16_t>((v >> 8) | (v << 8));
}

}  // namespace

void PicassoDevice::set_enabled(bool enabled) {
    if (enabled_ != enabled) {
        enabled_ = enabled;
        reset();
    }
}

void PicassoDevice::set_model(Model model) {
    if (model_ != model) {
        model_ = model;
        reset();
    }
}

void PicassoDevice::set_zorro3(bool z3) {
    if (zorro3_ != z3) {
        zorro3_ = z3;
        reset();
    }
}

bool PicassoDevice::load_p4_rom(const uint8_t* data, size_t size) {
    if (!data || size < 16384u) {
        p4_rom_.clear();
        p4_automem_.clear();
        return false;
    }
    p4_rom_.assign(data, data + size);
    p4_automem_.assign(0x10000u, 0xFFu);
    // Zorro III autoconfig header from offset 192..223
    for (uint32_t i = 0; i < 32u && (192u + i) < size; ++i) {
        p4_automem_[i * 2u] = p4_rom_[192u + i];
    }
    // DiagArea ROM loader from offset 256..8191 mapped to even bytes starting at 0x0200
    for (uint32_t i = 0; i < (8192u - 256u) && (256u + i) < size; ++i) {
        p4_automem_[0x0200u + i * 2u] = p4_rom_[256u + i];
    }
    return true;
}

void PicassoDevice::reset() {
    configured_ = false;
    shut_up_ = false;
    base_addr_ = 0;
    reg_configured_ = false;
    reg_shut_up_ = false;
    reg_base_addr_ = 0;

    monswitch_ = false;
    monswitch_reset_ = true;
    display_enable_ = false;
    screen_off_ = false;
    width_ = 0;
    height_ = 0;
    pitch_ = 0;
    format_ = PixelFormat::Clut8;
    fb_offset_ = 0;

    misc_out_ = 0x67u;
    sr_index_ = 0;
    cr_index_ = 0;
    gr_index_ = 0;
    ar_index_ = 0;
    ar_flip_flop_ = false;
    pel_mask_ = 0xFFu;
    pel_read_idx_ = 0;
    pel_write_idx_ = 0;
    pel_comp_ = 0;
    dac_state_ = 0;
    hidden_dac_ = 0;
    dac_counter_ = 0;
    input_status1_ = 0;

    sr_.fill(0);
    cr_.fill(0);
    gr_.fill(0);
    ar_.fill(0);
    clut_.fill(0);
    cursor_clut_.fill(0);
    cursor_clut_[15] = 0x00FFFFFFu;

    // Cirrus power-on defaults (GD5428 for Picasso II, GD5446 for Picasso IV)
    sr_[0x0Au] = 0x18u;
    sr_[0x0Fu] = (model_ == Model::PicassoIV) ? 0x98u : 0x18u;
    cr_[0x11u] = 0x20u;  // Vertical interrupt disabled at reset (bit 5 = 1)
    cr_[0x27u] = chip_id();
    if (model_ == Model::PicassoIV) {
        // Default CR51 bit 3 = 1 (PAL bypass at reset) so monswitch_ doesn't deadlock on first RTG switch.
        cr_[0x51u] = 0x08u;
    }

    // Picasso IV Zorro III PCI bridge defaults (from WinUAE gfxboard.cpp)
    p4_bank_ = 0;
    p4_flifi_ = 1;
    p4_i2c_ = 0xFFu;
    intreq_ = false;
    p4_mmiobase_ = 0x00200000u;
    p4_pci_.fill(0);
    p4_pci_[0x02u] = 2u;  // Bridge version
    p4_pci_[0x08u] = 4u;  // Bridge revision
    cirrus_pci_.fill(0);
    // Cirrus GD5446 PCI ID (big-endian Z3 PCI bridge order from WinUAE gfxboard.cpp):
    // device 0x00B8, vendor 0x1013 -> 0x00B81013
    cirrus_pci_[0x00u] = 0x00u; cirrus_pci_[0x01u] = 0xB8u;
    cirrus_pci_[0x02u] = 0x10u; cirrus_pci_[0x03u] = 0x13u;
    cirrus_pci_[0x04u] = 0x02u;
    cirrus_pci_[0x08u] = 0x03u;
    cirrus_pci_[0x0Bu] = 68u;    // class/rev
    // BAR0 (VRAM) & BAR1 (MMIO = 0x00200000)
    cirrus_pci_[0x10u] = 0x00u; cirrus_pci_[0x13u] = 0x00u;
    cirrus_pci_[0x15u] = 0x20u;

    cursor_enable_ = false;
    cursor_x_ = 0;
    cursor_y_ = 0;
    cursor_w_ = 32;
    cursor_h_ = 32;
    cpu_blt_active_ = false;

    if (enabled_) {
        const uint32_t target = (model_ == Model::PicassoIV) ? kPicasso4VramSize : kPicasso2VramSize;
        if (vram_.size() != target) {
            vram_.assign(target, 0);
        } else {
            std::fill(vram_.begin(), vram_.end(), 0);
        }
    } else {
        vram_.clear();
    }
    framebuffer_.clear();
}

bool PicassoDevice::handles_autoconfig_read(uint32_t addr, bool is_z3) const {
    if (!enabled_) return false;
    if (is_z2_mode()) {
        if (is_z3) return false;
        const bool slot1 = !configured_ && !shut_up_;
        const bool slot2 = !reg_configured_ && !reg_shut_up_;
        if (!slot1 && !slot2) return false;
        return addr >= 0x00E80000u && addr < 0x00E90000u;
    }
    if (!is_z3 || configured_ || shut_up_) return false;
    return addr >= 0xFF000000u && addr < 0xFF010000u;
}

bool PicassoDevice::handles_autoconfig_write(uint32_t addr, bool is_z3) const {
    return handles_autoconfig_read(addr, is_z3);
}

uint8_t PicassoDevice::read_autoconfig8(uint32_t offset, bool is_z3) const {
    if (is_z2_mode() && !is_z3) {
        const bool configuring_ram = (!configured_ && !shut_up_);
        const uint8_t er_type = configuring_ram
                                    ? ((model_ == Model::PicassoIV) ? 0xC7u : 0xC6u)  // 4 MB / 2 MB
                                    : 0xC1u;  // 64 KB Registers
        const uint8_t product = configuring_ram
                                    ? ((model_ == Model::PicassoIV) ? 0x18u : 0x0Bu)
                                    : ((model_ == Model::PicassoIV) ? 0x17u : 0x0Cu);
        const uint32_t reg = offset & ~2u;
        const bool is_low = (offset & 2u) != 0;
        uint8_t val = 0x00u;
        switch (reg) {
            case 0x00: return is_low ? static_cast<uint8_t>((er_type & 0x0Fu) << 4)
                                     : static_cast<uint8_t>(er_type & 0xF0u);
            case 0x04: val = product; break;
            case 0x08: val = 0x00u; break;
            case 0x10: val = 0x08u; break;  // Manufacturer $0877 (2167 = Village Tronic)
            case 0x14: val = 0x77u; break;
            case 0x24: val = 0x01u; break;
            default:   val = 0x00u; break;
        }
        const uint8_t nibble = is_low ? static_cast<uint8_t>((val & 0x0Fu) << 4)
                                      : static_cast<uint8_t>(val & 0xF0u);
        return static_cast<uint8_t>((~nibble) & 0xF0u);
    }

    // Zorro III AutoConfig at $FF000000: Picasso IV
    if (!p4_rom_.empty()) {
        const uint32_t idx = ((offset & 0xFCu) >> 1) | ((offset & 0x100u) ? 1u : 0u);
        return (idx < 32u) ? p4_rom_[192u + idx] : 0xFFu;
    }
    const uint8_t er_type = 0x81u;
    const uint8_t reg = static_cast<uint8_t>(offset & 0xFFu);
    const bool is_low = (offset & 0x100u) != 0;
    uint8_t val = 0x00u;
    switch (reg) {
        case 0x00: return is_low ? static_cast<uint8_t>((er_type & 0x0Fu) << 4)
                                 : static_cast<uint8_t>(er_type & 0xF0u);
        case 0x04: val = 0x18u; break;  // Product 24
        case 0x08: val = 0x20u; break;  // ERTF_EXTENDED (32 MB)
        case 0x10: val = 0x08u; break;  // Manufacturer $0877
        case 0x14: val = 0x77u; break;
        case 0x24: val = 0x01u; break;
        default:   val = 0x00u; break;
    }
    const uint8_t nibble = is_low ? static_cast<uint8_t>((val & 0x0Fu) << 4)
                                  : static_cast<uint8_t>(val & 0xF0u);
    return static_cast<uint8_t>((~nibble) & 0xF0u);
}

void PicassoDevice::write_autoconfig8(uint32_t offset, uint8_t val, bool is_z3) {
    if (is_z2_mode() && !is_z3) {
        if (!configured_ && !shut_up_) {
            if (offset == 0x48u) {
                base_addr_ = static_cast<uint32_t>(val) << 16;
                configured_ = true;
            } else if (offset == 0x4Cu) {
                shut_up_ = true;
            }
        } else if (!reg_configured_ && !reg_shut_up_) {
            if (offset == 0x48u) {
                reg_base_addr_ = static_cast<uint32_t>(val) << 16;
                reg_configured_ = true;
            } else if (offset == 0x4Cu) {
                reg_shut_up_ = true;
            }
        }
        return;
    }

    if (is_z3) {
        if (offset == 0x44u) {
            base_addr_ = (base_addr_ & 0x00FF0000u) | (static_cast<uint32_t>(val) << 24);
            configured_ = true;
            if (p4_trace_enabled()) std::fprintf(stderr, "[PIV] autoconfig base=%08x\n", base_addr_);
        } else if (offset == 0x45u || offset == 0x48u) {
            base_addr_ = (base_addr_ & 0xFF000000u) | (static_cast<uint32_t>(val) << 16);
        } else if (offset == 0x4Cu) {
            shut_up_ = true;
        }
    }
}

bool PicassoDevice::handles_read(uint32_t addr) const {
    if (!enabled_) return false;
    if (is_z2_mode()) {
        if (configured_ && addr >= base_addr_ && addr < base_addr_ + vram_.size()) return true;
        if (reg_configured_ && addr >= reg_base_addr_ && addr < reg_base_addr_ + kPicasso2RegSize) return true;
        return false;
    }
    if (!configured_) return false;
    return addr >= base_addr_ && addr < base_addr_ + kPicasso4Z3BoardSize;
}

bool PicassoDevice::handles_write(uint32_t addr) const {
    return handles_read(addr);
}

uint16_t PicassoDevice::munge_p2_addr(uint32_t off) const {
    off &= 0xFFFFu;
    if (off >= 0x2000u) return 0;
    if (off >= 0x1000u) {
        if ((off & 0x0FFFu) < 0x03B0u) return 0;
        ++off;
    }
    off &= 0x0FFFu;
    if (off == 0x0102u || off < 0x03B0u || off > 0x03DFu) return 0;
    return static_cast<uint16_t>(off);
}

uint8_t PicassoDevice::read8(uint32_t addr) const {
    if (is_z2_mode()) {
        if (configured_ && addr >= base_addr_ && addr < base_addr_ + vram_.size()) {
            return vram_[addr - base_addr_];
        }
        if (reg_configured_ && addr >= reg_base_addr_ && addr < reg_base_addr_ + kPicasso2RegSize) {
            const uint16_t port = munge_p2_addr(addr - reg_base_addr_);
            return port ? vga_read8(port) : 0x00u;
        }
        return 0xFFu;
    }

    // Picasso IV Z3 32 MB map (WinUAE gfxboard.cpp):
    // +$00000000..+$005FFFFF: Special (PCI bridge / FlickerFixer / MMIO)
    // +$00600000..+$007FFFFF: PICASSOIV_REG (VGA I/O)
    // +$00800000..+$00BFFFFF: PICASSOIV_VRAM2 (4 MB, direct BE / 8-bit unswapped)
    // +$00C00000..+$00FFFFFF: PICASSOIV_VRAM2 + 0x400000 (4 MB, word-swapped)
    // +$01000000..+$013FFFFF: PICASSOIV_VRAM1 (4 MB, direct)
    // +$01400000..+$017FFFFF: PICASSOIV_VRAM1 + 0x400000 (4 MB, word-swapped)
    const uint32_t off = addr - base_addr_;
    if (off < 0x00600000u) {
        return static_cast<uint8_t>(p4_special_read(off, 1) & 0xFFu);
    }
    if (off < 0x00800000u) {
        const uint16_t port = static_cast<uint16_t>(off & 0x0FFFu);
        return (port >= 0x03B0u && port <= 0x03DFu) ? vga_read8(port) : 0xFFu;
    }
    const uint32_t voff = off & 0x003FFFFFu;
    const bool word_swap = ((off & 0x00400000u) != 0u);
    const uint32_t idx = word_swap ? (voff ^ 1u) : voff;
    return (idx < vram_.size()) ? vram_[idx] : 0xFFu;
}

uint16_t PicassoDevice::read16(uint32_t addr) const {
    if (is_z2_mode()) {
        if (configured_ && addr >= base_addr_ && addr + 1u < base_addr_ + vram_.size()) {
            const uint32_t off = addr - base_addr_;
            return static_cast<uint16_t>((static_cast<uint16_t>(vram_[off]) << 8) | vram_[off + 1u]);
        }
        return static_cast<uint16_t>((static_cast<uint16_t>(read8(addr)) << 8) | read8(addr + 1u));
    }

    const uint32_t off = addr - base_addr_;
    if (off < 0x00600000u) {
        return static_cast<uint16_t>(p4_special_read(off, 2) & 0xFFFFu);
    }
    if (off < 0x00800000u) {
        return static_cast<uint16_t>((static_cast<uint16_t>(read8(addr)) << 8) | read8(addr + 1u));
    }
    const uint32_t voff = off & 0x003FFFFFu;
    const bool word_swap = ((off & 0x00400000u) != 0u);
    const uint32_t base_v = voff;
    if (base_v + 1u >= vram_.size()) return 0xFFFFu;
    const uint16_t val = static_cast<uint16_t>((static_cast<uint16_t>(vram_[base_v]) << 8) | vram_[base_v + 1u]);
    return word_swap ? bswap16(val) : val;
}

uint32_t PicassoDevice::read32(uint32_t addr) const {
    if (is_z2_mode()) {
        if (configured_ && addr >= base_addr_ && addr + 3u < base_addr_ + vram_.size()) {
            const uint32_t off = addr - base_addr_;
            return (static_cast<uint32_t>(vram_[off]) << 24) |
                   (static_cast<uint32_t>(vram_[off + 1u]) << 16) |
                   (static_cast<uint32_t>(vram_[off + 2u]) << 8) |
                   static_cast<uint32_t>(vram_[off + 3u]);
        }
        return (static_cast<uint32_t>(read16(addr)) << 16) | read16(addr + 2u);
    }

    const uint32_t off = addr - base_addr_;
    if (off < 0x00600000u) {
        return p4_special_read(off, 4);
    }
    if (off < 0x00800000u) {
        return (static_cast<uint32_t>(read16(addr)) << 16) | read16(addr + 2u);
    }
    const uint32_t voff = off & 0x003FFFFFu;
    const bool word_swap = ((off & 0x00400000u) != 0u);
    if (voff + 3u >= vram_.size()) return 0xFFFFFFFFu;
    const uint32_t val = (static_cast<uint32_t>(vram_[voff]) << 24) |
                         (static_cast<uint32_t>(vram_[voff + 1u]) << 16) |
                         (static_cast<uint32_t>(vram_[voff + 2u]) << 8) |
                         static_cast<uint32_t>(vram_[voff + 3u]);
    if (word_swap) return ((val & 0x00FF00FFu) << 8) | ((val & 0xFF00FF00u) >> 8);
    return val;
}

void PicassoDevice::write8(uint32_t addr, uint8_t val, Bus& /*bus*/) {
    if (is_z2_mode()) {
        if (configured_ && addr >= base_addr_ && addr < base_addr_ + vram_.size()) {
            if (cpu_blt_active_) {
                blt_cpu_feed_byte(val);
            } else {
                vram_[addr - base_addr_] = val;
            }
            return;
        }
        if (reg_configured_ && addr >= reg_base_addr_ && addr < reg_base_addr_ + kPicasso2RegSize) {
            const uint32_t off = addr - reg_base_addr_;
            // Picasso II monitor switch relay by address upper nibble (WinUAE gfxboard.cpp):
            // $8000/$A000 -> RTG ON, $9000/$B000 -> RTG OFF (regardless of byte value!)
            if (off >= 0x8000u) {
                const uint32_t idx = off >> 12;
                if (idx == 0x08u || idx == 0x0Au) {
                    monswitch_ = true;
                    update_display_mode();
                } else if (idx == 0x09u || idx == 0x0Bu) {
                    monswitch_ = false;
                    update_display_mode();
                }
                return;
            }
            const uint16_t port = munge_p2_addr(off);
            if (port) {
                vga_write8(port, val);
            }
            return;
        }
        return;
    }

    // Picasso IV Zorro III
    const uint32_t off = addr - base_addr_;
    if (off < 0x00600000u) {
        p4_special_write(off, val, 1);
        return;
    }
    if (off < 0x00800000u) {
        const uint16_t port = static_cast<uint16_t>(off & 0x0FFFu);
        if (port >= 0x03B0u && port <= 0x03DFu) {
            vga_write8(port, val);
        }
        return;
    }
    trace_p4_vram_write(off, 1, val);
    if (cpu_blt_active_) {
        blt_cpu_feed_byte(val);
        return;
    }
    const uint32_t voff = off & 0x003FFFFFu;
    const bool word_swap = ((off & 0x00400000u) != 0u);
    const uint32_t idx = word_swap ? (voff ^ 1u) : voff;
    if (idx < vram_.size()) vram_[idx] = val;
}

void PicassoDevice::write16(uint32_t addr, uint16_t val, Bus& bus) {
    if (is_z2_mode()) {
        if (configured_ && addr >= base_addr_ && addr + 1u < base_addr_ + vram_.size()) {
            if (cpu_blt_active_) {
                blt_cpu_feed_byte(static_cast<uint8_t>(val >> 8));
                blt_cpu_feed_byte(static_cast<uint8_t>(val & 0xFFu));
            } else {
                const uint32_t off = addr - base_addr_;
                vram_[off] = static_cast<uint8_t>(val >> 8);
                vram_[off + 1u] = static_cast<uint8_t>(val & 0xFFu);
            }
            return;
        }
        write8(addr, static_cast<uint8_t>(val >> 8), bus);
        write8(addr + 1u, static_cast<uint8_t>(val & 0xFFu), bus);
        return;
    }

    const uint32_t off = addr - base_addr_;
    if (off < 0x00600000u) {
        p4_special_write(off, val, 2);
        return;
    }
    if (off < 0x00800000u) {
        write8(addr, static_cast<uint8_t>(val >> 8), bus);
        write8(addr + 1u, static_cast<uint8_t>(val & 0xFFu), bus);
        return;
    }
    trace_p4_vram_write(off, 2, val);
    const uint32_t voff = off & 0x003FFFFFu;
    const bool word_swap = ((off & 0x00400000u) != 0u);
    if (cpu_blt_active_) {
        const uint16_t feed = word_swap ? bswap16(val) : val;
        blt_cpu_feed_byte(static_cast<uint8_t>(feed >> 8));
        blt_cpu_feed_byte(static_cast<uint8_t>(feed & 0xFFu));
        return;
    }
    const uint32_t base_v = voff;
    if (base_v + 1u >= vram_.size()) return;
    const uint16_t out = word_swap ? bswap16(val) : val;
    vram_[base_v] = static_cast<uint8_t>(out >> 8);
    vram_[base_v + 1u] = static_cast<uint8_t>(out & 0xFFu);
}

void PicassoDevice::write32(uint32_t addr, uint32_t val, Bus& bus) {
    if (is_z2_mode()) {
        if (configured_ && addr >= base_addr_ && addr + 3u < base_addr_ + vram_.size()) {
            if (cpu_blt_active_) {
                blt_cpu_feed_byte(static_cast<uint8_t>((val >> 24) & 0xFFu));
                blt_cpu_feed_byte(static_cast<uint8_t>((val >> 16) & 0xFFu));
                blt_cpu_feed_byte(static_cast<uint8_t>((val >> 8) & 0xFFu));
                blt_cpu_feed_byte(static_cast<uint8_t>(val & 0xFFu));
            } else {
                const uint32_t off = addr - base_addr_;
                vram_[off] = static_cast<uint8_t>((val >> 24) & 0xFFu);
                vram_[off + 1u] = static_cast<uint8_t>((val >> 16) & 0xFFu);
                vram_[off + 2u] = static_cast<uint8_t>((val >> 8) & 0xFFu);
                vram_[off + 3u] = static_cast<uint8_t>(val & 0xFFu);
            }
            return;
        }
        write16(addr, static_cast<uint16_t>(val >> 16), bus);
        write16(addr + 2u, static_cast<uint16_t>(val & 0xFFFFu), bus);
        return;
    }

    const uint32_t off = addr - base_addr_;
    if (off < 0x00600000u) {
        p4_special_write(off, val, 4);
        return;
    }
    if (off < 0x00800000u) {
        write16(addr, static_cast<uint16_t>(val >> 16), bus);
        write16(addr + 2u, static_cast<uint16_t>(val & 0xFFFFu), bus);
        return;
    }
    trace_p4_vram_write(off, 4, val);
    const uint32_t voff = off & 0x003FFFFFu;
    const bool word_swap = ((off & 0x00400000u) != 0u);
    if (cpu_blt_active_) {
        uint32_t feed = val;
        if (word_swap) feed = ((val & 0x00FF00FFu) << 8) | ((val & 0xFF00FF00u) >> 8);
        blt_cpu_feed_byte(static_cast<uint8_t>((feed >> 24) & 0xFFu));
        blt_cpu_feed_byte(static_cast<uint8_t>((feed >> 16) & 0xFFu));
        blt_cpu_feed_byte(static_cast<uint8_t>((feed >> 8) & 0xFFu));
        blt_cpu_feed_byte(static_cast<uint8_t>(feed & 0xFFu));
        return;
    }
    if (voff + 3u >= vram_.size()) return;
    uint32_t out = val;
    if (word_swap) out = ((val & 0x00FF00FFu) << 8) | ((val & 0xFF00FF00u) >> 8);
    vram_[voff] = static_cast<uint8_t>((out >> 24) & 0xFFu);
    vram_[voff + 1u] = static_cast<uint8_t>((out >> 16) & 0xFFu);
    vram_[voff + 2u] = static_cast<uint8_t>((out >> 8) & 0xFFu);
    vram_[voff + 3u] = static_cast<uint8_t>(out & 0xFFu);
}

uint32_t PicassoDevice::p4_special_read(uint32_t off, int size) const {
    const uint32_t addr2 = off & 0xFFFFu;
    if (off >= 0x00400000u) {
        if (addr2 >= 0x0800u && addr2 < 0x0840u) {
            if (size == 1 && addr2 == 0x0802u) return 2u;  // Bridge version
            if (size == 1 && addr2 == 0x0808u) return 4u;  // Bridge revision
            const uint32_t idx = addr2 - 0x0800u;
            uint32_t v = 0;
            for (int i = 0; i < size && idx + i < 64u; ++i) {
                v = (v << 8) | p4_pci_[idx + i];
            }
            return v;
        }
        if (addr2 >= 0x1000u && addr2 < 0x1040u) {
            const uint32_t idx = addr2 - 0x1000u;
            uint32_t v = 0;
            for (int i = 0; i < size && idx + i < 64u; ++i) {
                v = (v << 8) | cirrus_pci_[idx + i];
            }
            return v;
        }
        return 0;
    }

    if ((p4_bank_ & 0x04u) != 0u && off >= p4_mmiobase_ && off < p4_mmiobase_ + 0x8000u) {
        const uint32_t moff = off - p4_mmiobase_;
        uint32_t v = 0;
        for (int i = 0; i < size; ++i) {
            v = (v << 8) | (mmio_read(moff + static_cast<uint32_t>(i), 1) & 0xFFu);
        }
        return v;
    }

    if (size > 1) {
        uint32_t v = 0;
        for (int i = 0; i < size; ++i) {
            v = (v << 8) | (p4_special_read(off + static_cast<uint32_t>(i), 1) & 0xFFu);
        }
        return v;
    }
    if (!(p4_bank_ & 0x02u) && !p4_rom_.empty() && off < 0x20000u) {
        if (off < 0x4000u && !(p4_bank_ & 0x80u)) {
            return p4_automem_[off];
        }
        const uint32_t foff = (off >> 1) + ((p4_bank_ & 0x80u) ? 0x10000u : 0u);
        return (foff < p4_rom_.size()) ? p4_rom_[foff] : 0xFFu;
    }
    if (off == 0u) return p4_bank_;
    if (off == 0x0404u) return 0x7Cu;  // FLIFI revision + AGA
    if (off == 0x0406u) {
        uint8_t v = p4_i2c_ & 3u;
        if (v & 1u) v |= 4u;
        if (v & 2u) v |= 0x80u;
        return v;
    }
    if (off == 0x0408u) return intreq_ ? 0x80u : 0x00u;  // intreq
    return 0u;
}

void PicassoDevice::on_vblank() {
    if (!enabled_ || model_ != Model::PicassoIV) return;
    if (!(cr_[0x11u] & 0x20u) && (cr_[0x11u] & 0x10u)) {
        intreq_ = true;
    }
}

void PicassoDevice::p4_special_write(uint32_t off, uint32_t val, int size) {
    const uint32_t addr2 = off & 0xFFFFu;
    if (off >= 0x00400000u) {
        if (addr2 >= 0x0800u && addr2 < 0x0840u) {
            const uint32_t idx = addr2 - 0x0800u;
            for (int i = 0; i < size && idx + i < 64u; ++i) {
                p4_pci_[idx + i] = static_cast<uint8_t>((val >> ((size - 1 - i) * 8)) & 0xFFu);
            }
        } else if (addr2 >= 0x1000u && addr2 < 0x1040u) {
            const uint32_t idx = addr2 - 0x1000u;
            for (int i = 0; i < size && idx + i < 64u; ++i) {
                cirrus_pci_[idx + i] = static_cast<uint8_t>((val >> ((size - 1 - i) * 8)) & 0xFFu);
            }
            // Handle PCI BAR0/BAR1 size probing (0xFFFFFFFF) and BAR1 MMIO relocation
            auto pci_be32 = [&](uint32_t off4) -> uint32_t {
                return (static_cast<uint32_t>(cirrus_pci_[off4]) << 24) |
                       (static_cast<uint32_t>(cirrus_pci_[off4 + 1u]) << 16) |
                       (static_cast<uint32_t>(cirrus_pci_[off4 + 2u]) << 8) |
                       static_cast<uint32_t>(cirrus_pci_[off4 + 3u]);
            };
            auto set_pci_be32 = [&](uint32_t off4, uint32_t v) {
                cirrus_pci_[off4] = static_cast<uint8_t>(v >> 24);
                cirrus_pci_[off4 + 1u] = static_cast<uint8_t>((v >> 16) & 0xFFu);
                cirrus_pci_[off4 + 2u] = static_cast<uint8_t>((v >> 8) & 0xFFu);
                cirrus_pci_[off4 + 3u] = static_cast<uint8_t>(v & 0xFFu);
            };
            if (idx <= 0x13u && idx + static_cast<uint32_t>(size) > 0x10u) {
                const uint32_t bar0 = pci_be32(0x10u);
                set_pci_be32(0x10u, (bar0 == 0xFFFFFFFFu) ? 0xFE000000u : (bar0 & 0xFE000000u));
            }
            if (idx <= 0x17u && idx + static_cast<uint32_t>(size) > 0x14u) {
                const uint32_t bar1 = pci_be32(0x14u);
                if (bar1 == 0xFFFFFFFFu) {
                    set_pci_be32(0x14u, 0xFFFF8000u);
                } else {
                    const uint32_t aligned = bar1 & 0xFFFF8000u;
                    set_pci_be32(0x14u, aligned);
                    if ((aligned & 0x003F8000u) != 0u) {
                        p4_mmiobase_ = aligned & 0x003F8000u;
                    }
                }
            }
        }
        return;
    }

    if ((p4_bank_ & 0x04u) != 0u && off >= p4_mmiobase_ && off < p4_mmiobase_ + 0x8000u) {
        const uint32_t moff = off - p4_mmiobase_;
        for (int i = 0; i < size; ++i) {
            const uint8_t b = static_cast<uint8_t>((val >> ((size - 1 - i) * 8)) & 0xFFu);
            mmio_write(moff + static_cast<uint32_t>(i), b, 1);
        }
        return;
    }

    if (size > 1) {
        for (int i = 0; i < size; ++i) {
            const uint8_t b = static_cast<uint8_t>((val >> ((size - 1 - i) * 8)) & 0xFFu);
            p4_special_write(off + static_cast<uint32_t>(i), b, 1);
        }
        return;
    }

    const uint8_t b = static_cast<uint8_t>(val & 0xFFu);
    if (off == 0u) {
        p4_bank_ = b;
        if (p4_trace_enabled()) std::fprintf(stderr, "[PIV] bank=%02x\n", b);
    } else if (off == 0x0404u) {
        p4_flifi_ = b;
        monswitch_ = ((p4_flifi_ & 1u) == 0u) || ((cr_[0x51u] & 0x08u) == 0u);
        monswitch_reset_ = false;
        update_display_mode();
        if (p4_trace_enabled()) std::fprintf(stderr, "[PIV] flifi=%02x cr51=%02x switch=%d active=%d\n", b, cr_[0x51u], monswitch_, active());
    } else if (off == 0x0406u) {
        p4_i2c_ = b;
    } else if (off == 0x0408u) {
        intreq_ = false;
    }
}

uint8_t PicassoDevice::vga_read8(uint16_t port) const {
    switch (port) {
        case 0x03C0u: return ar_index_;
        case 0x03C1u: return ar_[ar_index_ & 0x1Fu];
        case 0x03C2u: return intreq_ ? 0x90u : 0x10u;
        case 0x03C4u: return sr_index_;
        case 0x03C5u: {
            if ((sr_index_ & 0x1Fu) == 0x10u) return sr_[0x10u];
            if ((sr_index_ & 0x1Fu) == 0x11u) return sr_[0x11u];
            const uint8_t idx = sr_index_ & 0x3Fu;
            if (idx == 0x06u) return (sr_[0x06u] == 0x12u) ? 0x12u : 0x0Fu;
            return sr_[idx];
        }
        case 0x03C6u:
            if (dac_counter_ >= 4u) {
                dac_counter_ = 0u;
                return hidden_dac_;
            }
            ++dac_counter_;
            return pel_mask_;
        case 0x03C7u:
            dac_counter_ = 0u;
            return dac_state_;
        case 0x03C8u:
            dac_counter_ = 0u;
            return pel_write_idx_;
        case 0x03C9u: {
            dac_counter_ = 0u;
            const uint32_t rgb = (sr_[0x12u] & 0x02u)
                                     ? cursor_clut_[pel_read_idx_ & 0x0Fu]
                                     : clut_[pel_read_idx_];
            uint8_t val = 0;
            if (pel_comp_ == 0u) val = static_cast<uint8_t>((rgb >> 18) & 0x3Fu);
            else if (pel_comp_ == 1u) val = static_cast<uint8_t>((rgb >> 10) & 0x3Fu);
            else val = static_cast<uint8_t>((rgb >> 2) & 0x3Fu);
            if (++pel_comp_ >= 3u) {
                pel_comp_ = 0u;
                ++pel_read_idx_;
            }
            return val;
        }
        case 0x03CCu: return misc_out_;
        case 0x03CEu: return gr_index_;
        case 0x03CFu: {
            const uint8_t idx = gr_index_ & 0x3Fu;
            if (idx == 0x31u) return static_cast<uint8_t>((gr_[idx] & 0xE0u) | (cpu_blt_active_ ? 0x01u : 0u));
            return gr_[idx];
        }
        case 0x03B4u:
        case 0x03D4u: return cr_index_;
        case 0x03B5u:
        case 0x03D5u: {
            const uint8_t idx = cr_index_ & 0x7Fu;
            if (idx == 0x27u) return chip_id();
            return cr_[idx];
        }
        case 0x03BAu:
        case 0x03DAu:
            ar_flip_flop_ = false;
            input_status1_ ^= 0x09u;
            return input_status1_;
        default:
            return 0xFFu;
    }
}

void PicassoDevice::vga_write8(uint16_t port, uint8_t val) {
    switch (port) {
        case 0x03C0u:
            if (!ar_flip_flop_) ar_index_ = val;
            else ar_[ar_index_ & 0x1Fu] = val;
            ar_flip_flop_ = !ar_flip_flop_;
            break;
        case 0x03C2u:
            misc_out_ = val;
            break;
        case 0x03C4u:
            sr_index_ = val;
            break;
        case 0x03C5u: {
            if ((sr_index_ & 0x1Fu) == 0x10u) {
                sr_[0x10u] = val;
                cursor_x_ = (static_cast<int32_t>(val) << 3) | ((sr_index_ >> 5) & 0x07u);
            } else if ((sr_index_ & 0x1Fu) == 0x11u) {
                sr_[0x11u] = val;
                cursor_y_ = (static_cast<int32_t>(val) << 3) | ((sr_index_ >> 5) & 0x07u);
            } else {
                const uint8_t idx = sr_index_ & 0x3Fu;
                sr_[idx] = val;
                if (idx == 0x01u || idx == 0x07u || idx == 0x12u || idx == 0x13u) {
                    update_display_mode();
                    if (model_ == Model::PicassoIV && p4_trace_enabled()) std::fprintf(stderr, "[PIV] SR%02x=%02x mode=%ux%u active=%d\n", idx, val, width_, height_, active());
                }
            }
            break;
        }
        case 0x03C6u:
            if (dac_counter_ >= 4u) {
                dac_counter_ = 0u;
                hidden_dac_ = val;
                update_display_mode();
            } else {
                dac_counter_ = 0u;
                pel_mask_ = val;
            }
            break;
        case 0x03C7u:
            dac_counter_ = 0u;
            pel_read_idx_ = val;
            pel_comp_ = 0u;
            dac_state_ = 0x03u;
            break;
        case 0x03C8u:
            dac_counter_ = 0u;
            pel_write_idx_ = val;
            pel_comp_ = 0u;
            dac_state_ = 0x00u;
            break;
        case 0x03C9u: {
            dac_counter_ = 0u;
            const uint8_t c8 = static_cast<uint8_t>(((val & 0x3Fu) << 2) | ((val & 0x30u) >> 4));
            uint32_t& entry = (sr_[0x12u] & 0x02u)
                                  ? cursor_clut_[pel_write_idx_ & 0x0Fu]
                                  : clut_[pel_write_idx_];
            if (pel_comp_ == 0u) entry = (entry & 0x0000FFFFu) | (static_cast<uint32_t>(c8) << 16);
            else if (pel_comp_ == 1u) entry = (entry & 0x00FF00FFu) | (static_cast<uint32_t>(c8) << 8);
            else entry = (entry & 0x00FFFF00u) | static_cast<uint32_t>(c8);
            if (++pel_comp_ >= 3u) {
                pel_comp_ = 0u;
                ++pel_write_idx_;
            }
            break;
        }
        case 0x03CEu:
            gr_index_ = val;
            break;
        case 0x03CFu:
            write_gr_reg(gr_index_ & 0x3Fu, val);
            break;
        case 0x03B4u:
        case 0x03D4u:
            cr_index_ = val;
            break;
        case 0x03B5u:
        case 0x03D5u: {
            const uint8_t idx = cr_index_ & 0x7Fu;
            if (idx != 0x27u) {
                cr_[idx] = val;
                if (idx == 0x11u && ((val & 0x20u) != 0u || (val & 0x10u) == 0u)) {
                    intreq_ = false;
                }
                if (idx == 0x01u || idx == 0x07u || idx == 0x09u || idx == 0x0Cu || idx == 0x0Du ||
                    idx == 0x12u || idx == 0x13u || idx == 0x17u || idx == 0x1Au || idx == 0x1Bu ||
                    idx == 0x1Du) {
                    update_display_mode();
                } else if (idx == 0x51u && model_ == Model::PicassoIV) {
                    monswitch_ = ((p4_flifi_ & 1u) == 0u) || ((val & 0x08u) == 0u);
                    monswitch_reset_ = false;
                    update_display_mode();
                }
                if (model_ == Model::PicassoIV && p4_trace_enabled() &&
                    (idx == 0x01u || idx == 0x07u || idx == 0x09u || idx == 0x11u || idx == 0x12u || idx == 0x13u || idx == 0x17u || idx == 0x1bu || idx == 0x51u)) {
                    std::fprintf(stderr, "[PIV] CR%02x=%02x mode=%ux%u switch=%d active=%d\n", idx, val, width_, height_, monswitch_, active());
                }
            }
            break;
        }
        default:
            break;
    }
}

uint32_t PicassoDevice::mmio_read(uint32_t off, int size) const {
    const uint32_t reg = off & 0xFFFFu;
    if (reg >= 0x03B0u && reg <= 0x03DFu && size == 1) {
        return vga_read8(static_cast<uint16_t>(reg));
    }
    if (reg >= 0x03A0u && reg <= 0x03CFu && size == 1) {
        return vga_read8(static_cast<uint16_t>(reg + 0x10u));
    }
    const uint32_t breg = (reg >= 0xB800u && reg < 0xB880u) ? (reg - 0xB800u)
                        : (reg >= 0x0100u && reg < 0x0180u) ? (reg - 0x0100u)
                                                            : reg;
    if (breg == 0x40u) return static_cast<uint8_t>((gr_[0x31u] & 0xE0u) | (cpu_blt_active_ ? 0x01u : 0u));
    if (breg < 0x20u) {
        static constexpr uint8_t kMmioToGr[0x20u] = {
            0x00u, 0x10u, 0x12u, 0x14u,
            0x01u, 0x11u, 0x13u, 0x15u,
            0x20u, 0x21u, 0x22u, 0x23u,
            0x24u, 0x25u, 0x26u, 0x27u,
            0x28u, 0x29u, 0x2Au, 0xFFu,
            0x2Cu, 0x2Du, 0x2Eu, 0x2Fu,
            0x30u, 0xFFu, 0x32u, 0x33u,
            0x34u, 0x35u, 0x38u, 0x39u,
        };
        const uint8_t gr_idx = kMmioToGr[breg];
        if (gr_idx != 0xFFu) return gr_[gr_idx];
    }
    return 0u;
}

void PicassoDevice::write_gr_reg(uint8_t idx, uint8_t val) {
    gr_[idx] = val;
    if (model_ == Model::PicassoIV && p4_trace_enabled() && (idx == 0x17u || idx == 0x30u || idx == 0x31u)) {
        std::fprintf(stderr, "[PIV] GR%02x=%02x\n", idx, val);
    }
    if (idx == 0x31u) {
        if ((val & 0x04u) != 0u) {
            cpu_blt_active_ = false;
            gr_[0x31u] &= ~0x07u;
        } else if ((val & 0x02u) != 0u) {
            if ((gr_[0x30u] & 0x04u) != 0u) {
                blt_cpu_start();
            } else {
                blt_execute();
                gr_[0x31u] &= ~0x03u;
            }
        }
    } else if (idx == 0x2Au && (gr_[0x31u] & 0x80u) != 0u) {
        if ((gr_[0x30u] & 0x04u) != 0u) {
            blt_cpu_start();
        } else {
            blt_execute();
            gr_[0x31u] &= ~0x03u;
        }
    }
}

void PicassoDevice::mmio_write(uint32_t off, uint32_t val, int size) {
    if (size > 1) {
        for (int i = 0; i < size; ++i) {
            const uint8_t b = static_cast<uint8_t>((val >> ((size - 1 - i) * 8)) & 0xFFu);
            mmio_write(off + static_cast<uint32_t>(i), b, 1);
        }
        return;
    }
    const uint32_t reg = off & 0xFFFFu;
    const uint8_t b = static_cast<uint8_t>(val & 0xFFu);
    if (reg >= 0x03B0u && reg <= 0x03DFu) {
        vga_write8(static_cast<uint16_t>(reg), b);
        return;
    }
    if (reg >= 0x03A0u && reg <= 0x03CFu) {
        vga_write8(static_cast<uint16_t>(reg + 0x10u), b);
        return;
    }
    const uint32_t breg = (reg >= 0xB800u && reg < 0xB880u) ? (reg - 0xB800u)
                        : (reg >= 0x0100u && reg < 0x0180u) ? (reg - 0x0100u)
                                                            : reg;
    static constexpr uint8_t kMmioToGr[0x20u] = {
        0x00u, 0x10u, 0x12u, 0x14u,  // 0x00..0x03: BG
        0x01u, 0x11u, 0x13u, 0x15u,  // 0x04..0x07: FG
        0x20u, 0x21u, 0x22u, 0x23u,  // 0x08..0x0B: WIDTH, HEIGHT
        0x24u, 0x25u, 0x26u, 0x27u,  // 0x0C..0x0F: DST PITCH, SRC PITCH
        0x28u, 0x29u, 0x2Au, 0xFFu,  // 0x10..0x13: DST ADDR
        0x2Cu, 0x2Du, 0x2Eu, 0x2Fu,  // 0x14..0x17: SRC ADDR, MASK
        0x30u, 0xFFu, 0x32u, 0x33u,  // 0x18..0x1B: MODE, reserved, ROP, MODEEXT
        0x34u, 0x35u, 0x38u, 0x39u,  // 0x1C..0x1F: TRANSP COLOR & MASK
    };
    uint8_t gr_idx = 0xFFu;
    if (breg < 0x20u) gr_idx = kMmioToGr[breg];
    else if (breg == 0x40u) gr_idx = 0x31u;
    if (gr_idx != 0xFFu) {
        write_gr_reg(gr_idx, b);
    }
}

void PicassoDevice::update_display_mode() {
    const bool svga_enabled = (sr_[0x07u] & 0x01u) != 0u;
    const bool screen_off = (sr_[0x01u] & 0x20u) != 0u;

    const uint32_t w = (static_cast<uint32_t>(cr_[0x01u]) + 1u) * 8u;
    uint32_t vde = cr_[0x12u];
    if (cr_[0x07u] & 0x02u) vde |= 0x100u;
    if (cr_[0x07u] & 0x40u) vde |= 0x200u;
    uint32_t h = vde + 1u;
    if ((cr_[0x17u] & 0x04u) != 0u) {
        h *= 2u;
    }
    if ((cr_[0x1Au] & 0x01u) != 0u) {
        h *= 2u;
    }
    if ((cr_[0x09u] & 0x80u) != 0u && h >= 128u) {
        h >>= 1;
    }

    const uint8_t sr07_depth = (sr_[0x07u] >> 1) & 0x07u;
    uint32_t bpp = 1u;
    if (sr07_depth == 0x01u || sr07_depth == 0x03u) {
        bpp = 2u;
        format_ = ((hidden_dac_ & 0x0Fu) == 0x01u || sr07_depth == 0x03u)
                      ? PixelFormat::Rgb565
                      : PixelFormat::Rgb555;
    } else if (sr07_depth == 0x02u) {
        bpp = 3u;
        format_ = PixelFormat::Rgb24;
    } else if (sr07_depth >= 0x04u) {
        bpp = 4u;
        format_ = PixelFormat::Bgra32;
    } else if ((hidden_dac_ & 0xC0u) == 0xC0u) {
        // CL-GD5428 selects 15/16/24-bit modes via hidden DAC while SR07[3:1] stays 0.
        if ((hidden_dac_ & 0x0Fu) == 0x05u) {
            bpp = 3u;
            format_ = PixelFormat::Rgb24;
        } else {
            bpp = 2u;
            format_ = ((hidden_dac_ & 0x0Fu) == 0x01u)
                          ? PixelFormat::Rgb565
                          : PixelFormat::Rgb555;
        }
    } else {
        format_ = PixelFormat::Clut8;
        bpp = 1u;
    }

    const uint32_t cr13 = cr_[0x13u] | ((cr_[0x1Bu] & 0x10u) ? 0x100u : 0u);
    const uint32_t calc_pitch = (cr13 > 0u) ? (cr13 * 8u) : (w * bpp);

    uint32_t start = (static_cast<uint32_t>(cr_[0x0Cu]) << 8) | cr_[0x0Du];
    if (cr_[0x1Bu] & 0x01u) start |= 0x10000u;
    if (cr_[0x1Bu] & 0x04u) start |= 0x20000u;
    if (cr_[0x1Bu] & 0x08u) start |= 0x40000u;
    if (cr_[0x1Du] & 0x80u) start |= 0x80000u;

    width_ = static_cast<uint16_t>(std::min<uint32_t>(w, 2048u));
    height_ = static_cast<uint16_t>(std::min<uint32_t>(h, 1536u));
    pitch_ = calc_pitch;
    fb_offset_ = start * 4u;
    screen_off_ = screen_off;
    display_enable_ = svga_enabled && width_ >= 64u && height_ >= 64u;

    cursor_enable_ = (sr_[0x12u] & 0x01u) != 0u;
    cursor_w_ = (sr_[0x12u] & 0x04u) ? 64u : 32u;
    cursor_h_ = cursor_w_;
}

uint32_t PicassoDevice::apply_rop(uint32_t src, uint32_t dst, uint8_t rop) const {
    // Full 16-entry Cirrus Logic CL-GD54xx BLTROP table (GR32).
    switch (rop) {
        case 0x00u: return 0x00000000u;       // 0
        case 0x05u: return src & dst;         // SRC & DST
        case 0x06u: return dst;               // NOP (leave DST untouched)
        case 0x09u: return src & (~dst);      // SRC & ~DST
        case 0x0Bu: return ~dst;              // ~DST
        case 0x0Du: return src;               // SRC
        case 0x0Eu: return 0xFFFFFFFFu;       // 1
        case 0x50u: return (~src) & dst;      // ~SRC & DST
        case 0x59u: return src ^ dst;         // SRC ^ DST
        case 0x6Du: return src | dst;         // SRC | DST
        case 0x90u: return (~src) | (~dst);   // ~SRC | ~DST
        case 0x95u: return ~(src ^ dst);      // ~(SRC ^ DST)
        case 0xADu: return src | (~dst);      // SRC | ~DST
        case 0xD0u: return ~src;              // ~SRC
        case 0xD6u: return (~src) | dst;      // ~SRC | DST
        case 0xDAu: return (~src) & (~dst);   // ~SRC & ~DST
        default:    return src;
    }
}

void PicassoDevice::blt_cpu_start() {
    if (vram_.empty()) return;
    const uint8_t mode = gr_[0x30u];
    const uint8_t modeext = gr_[0x33u];
    cpu_blt_width_bytes_ = ((static_cast<uint32_t>(gr_[0x21u] & 0x1Fu) << 8) | gr_[0x20u]) + 1u;
    cpu_blt_height_ = ((static_cast<uint32_t>(gr_[0x23u] & 0x1Fu) << 8) | gr_[0x22u]) + 1u;
    cpu_blt_dst_pitch_ = (static_cast<uint32_t>(gr_[0x25u] & 0x1Fu) << 8) | gr_[0x24u];
    cpu_blt_dst_addr_ = ((static_cast<uint32_t>(gr_[0x2Au] & 0x3Fu) << 16) |
                         (static_cast<uint32_t>(gr_[0x29u]) << 8) | gr_[0x28u]) &
                        static_cast<uint32_t>(vram_.size() - 1u);
    cpu_blt_expand_ = (mode & 0x80u) != 0u;
    cpu_blt_transparent_ = (mode & 0x08u) != 0u;
    cpu_blt_invert_ = (modeext & 0x02u) != 0u;
    cpu_blt_rop_ = gr_[0x32u];
    cpu_blt_fg_ = gr_[0x01u] | (static_cast<uint32_t>(gr_[0x11u]) << 8) |
                  (static_cast<uint32_t>(gr_[0x13u]) << 16) | (static_cast<uint32_t>(gr_[0x15u]) << 24);
    cpu_blt_bg_ = gr_[0x00u] | (static_cast<uint32_t>(gr_[0x10u]) << 8) |
                  (static_cast<uint32_t>(gr_[0x12u]) << 16) | (static_cast<uint32_t>(gr_[0x14u]) << 24);
    cpu_blt_bpp_ = 1u;
    if ((mode & 0x30u) == 0x10u) cpu_blt_bpp_ = 2u;
    else if ((mode & 0x30u) == 0x20u) cpu_blt_bpp_ = 3u;
    else if ((mode & 0x30u) == 0x30u) cpu_blt_bpp_ = 4u;

    if (cpu_blt_expand_) {
        const uint32_t width_px = std::max<uint32_t>(1u, cpu_blt_width_bytes_ / cpu_blt_bpp_);
        // Cirrus CPU-to-Screen color-expand scanlines are always 32-bit (DWORD) padded.
        cpu_blt_src_row_bytes_ = ((width_px + 31u) >> 5) * 4u;
    } else {
        cpu_blt_src_row_bytes_ = (cpu_blt_width_bytes_ + 3u) & ~3u;
    }
    cpu_blt_x_byte_ = 0u;
    cpu_blt_y_ = 0u;
    cpu_blt_active_ = (cpu_blt_height_ > 0u && cpu_blt_src_row_bytes_ > 0u);
    if (model_ == Model::PicassoIV && p4_trace_enabled() && width_ >= 1000u && height_ >= 700u) {
        static unsigned trace_cpu_count = 0;
        if (trace_cpu_count++ < 40u) {
            std::fprintf(stderr, "[PIV] cpu-blit dst=%06x pitch=%u width=%u height=%u mode=%02x rop=%02x\n",
                         cpu_blt_dst_addr_, cpu_blt_dst_pitch_, cpu_blt_width_bytes_, cpu_blt_height_, mode, cpu_blt_rop_);
        }
    }
    gr_[0x31u] &= ~0x03u;
}

void PicassoDevice::blt_cpu_feed_byte(uint8_t byte) {
    if (!cpu_blt_active_ || vram_.empty()) return;

    const uint32_t vram_mask = static_cast<uint32_t>(vram_.size() - 1u);
    const uint32_t row_dst = cpu_blt_dst_addr_ + cpu_blt_y_ * cpu_blt_dst_pitch_;
    if (cpu_blt_expand_) {
        const uint32_t start_px = cpu_blt_x_byte_ * 8u;
        const uint32_t max_px = cpu_blt_width_bytes_ / cpu_blt_bpp_;
        const uint32_t skip_left = gr_[0x2Fu] & (cpu_blt_bpp_ == 3u ? 0x1Fu : 0x07u);
        for (uint32_t bit = 0; bit < 8u; ++bit) {
            const uint32_t px = start_px + bit;
            if (px >= max_px) break;
            if (cpu_blt_bpp_ != 3u && px < skip_left) continue;
            const bool bit_set = ((byte >> (7u - bit)) & 1u) != 0u;
            const bool is_fg = cpu_blt_invert_ ? !bit_set : bit_set;
            if (!is_fg && cpu_blt_transparent_) continue;
            const uint32_t color = is_fg
                                       ? ((model_ != Model::PicassoIV && cpu_blt_invert_ && cpu_blt_transparent_) ? cpu_blt_bg_ : cpu_blt_fg_)
                                       : cpu_blt_bg_;
            for (uint32_t b = 0; b < cpu_blt_bpp_; ++b) {
                if (cpu_blt_bpp_ == 3u && px * 3u + b < skip_left) continue;
                const uint32_t d_off = (row_dst + px * cpu_blt_bpp_ + b) & vram_mask;
                const uint8_t s_byte = static_cast<uint8_t>((color >> (b * 8u)) & 0xFFu);
                vram_[d_off] = static_cast<uint8_t>(apply_rop(s_byte, vram_[d_off], cpu_blt_rop_) & 0xFFu);
            }
        }
    } else if (cpu_blt_x_byte_ < cpu_blt_width_bytes_) {
        const uint32_t d_off = (row_dst + cpu_blt_x_byte_) & vram_mask;
        vram_[d_off] = static_cast<uint8_t>(apply_rop(byte, vram_[d_off], cpu_blt_rop_) & 0xFFu);
    }

    if (++cpu_blt_x_byte_ >= cpu_blt_src_row_bytes_) {
        cpu_blt_x_byte_ = 0u;
        if (++cpu_blt_y_ >= cpu_blt_height_) {
            cpu_blt_active_ = false;
        }
    }
}

void PicassoDevice::blt_execute() {
    if (vram_.empty()) return;

    const uint32_t width_bytes = ((static_cast<uint32_t>(gr_[0x21u] & 0x1Fu) << 8) | gr_[0x20u]) + 1u;
    const uint32_t height_lines = ((static_cast<uint32_t>(gr_[0x23u] & 0x1Fu) << 8) | gr_[0x22u]) + 1u;
    const uint32_t dst_pitch = (static_cast<uint32_t>(gr_[0x25u] & 0x1Fu) << 8) | gr_[0x24u];
    const uint32_t src_pitch = (static_cast<uint32_t>(gr_[0x27u] & 0x1Fu) << 8) | gr_[0x26u];
    const uint32_t vram_mask = static_cast<uint32_t>(vram_.size() - 1u);
    const uint32_t dst_addr = ((static_cast<uint32_t>(gr_[0x2Au] & 0x3Fu) << 16) |
                               (static_cast<uint32_t>(gr_[0x29u]) << 8) | gr_[0x28u]) &
                              vram_mask;
    const uint32_t src_addr = ((static_cast<uint32_t>(gr_[0x2Eu] & 0x3Fu) << 16) |
                               (static_cast<uint32_t>(gr_[0x2Du]) << 8) | gr_[0x2Cu]) &
                              vram_mask;

    const uint8_t mode = gr_[0x30u];
    const uint8_t modeext = gr_[0x33u];
    const uint8_t rop = gr_[0x32u];
    if (model_ == Model::PicassoIV && p4_trace_enabled() && width_ >= 1000u && height_ >= 700u) {
        static unsigned trace_blt_count[5]{};
        const unsigned f = static_cast<unsigned>(format_);
        if (trace_blt_count[f]++ < 40u) {
            std::fprintf(stderr, "[PIV] blit src=%06x dst=%06x sp=%u dp=%u width=%u height=%u mode=%02x ext=%02x rop=%02x mask=%02x fg=%02x,%02x,%02x,%02x data=%02x,%02x,%02x,%02x\n",
                         src_addr, dst_addr, src_pitch, dst_pitch, width_bytes, height_lines, mode, modeext, rop, gr_[0x2Fu],
                         gr_[0x01u], gr_[0x11u], gr_[0x13u], gr_[0x15u], vram_[src_addr],
                         vram_[(src_addr + 1u) & vram_mask], vram_[(src_addr + 2u) & vram_mask], vram_[(src_addr + 3u) & vram_mask]);
        }
    }
    const bool backward = (mode & 0x01u) != 0u;
    const bool transparent = (mode & 0x08u) != 0u;
    const bool color_expand = (mode & 0x80u) != 0u;
    const bool pattern = (mode & 0x40u) != 0u;
    const bool solid_fill = (modeext & 0x04u) != 0u && color_expand && pattern;
    const bool invert_expand = (modeext & 0x02u) != 0u;

    const uint32_t fg = gr_[0x01u] | (static_cast<uint32_t>(gr_[0x11u]) << 8) |
                        (static_cast<uint32_t>(gr_[0x13u]) << 16) | (static_cast<uint32_t>(gr_[0x15u]) << 24);
    const uint32_t bg = gr_[0x00u] | (static_cast<uint32_t>(gr_[0x10u]) << 8) |
                        (static_cast<uint32_t>(gr_[0x12u]) << 16) | (static_cast<uint32_t>(gr_[0x14u]) << 24);
    uint32_t bpp = 1u;
    if ((mode & 0x30u) == 0x10u) bpp = 2u;
    else if ((mode & 0x30u) == 0x20u) bpp = 3u;
    else if ((mode & 0x30u) == 0x30u) bpp = 4u;

    const uint16_t transp_color = static_cast<uint16_t>((static_cast<uint16_t>(gr_[0x35u]) << 8) | gr_[0x34u]);
    const uint16_t transp_mask = static_cast<uint16_t>(~((static_cast<uint16_t>(gr_[0x39u]) << 8) | gr_[0x38u]));
    const uint32_t pat_size = (bpp == 1u) ? 64u : (bpp == 2u) ? 128u : 256u;
    const uint32_t pat_base = src_addr & ~(pat_size - 1u);
    const uint32_t width_px = std::max<uint32_t>(1u, width_bytes / bpp);
    const uint32_t expand_src_pitch = (width_px + 7u) >> 3;

    if (p4_trace_enabled() && model_ == Model::PicassoIV && color_expand && !pattern &&
        src_addr == 0x003F8000u && width_px == 145u && height_lines == 17u) {
        static bool dumped[4]{};
        const unsigned f = static_cast<unsigned>(format_);
        if (f < 4u && !dumped[f]) {
            dumped[f] = true;
            for (uint32_t y = 0; y < height_lines; ++y) {
                std::fprintf(stderr, "[PIV] glyph-row format=%u row=%u data=", f, y);
                for (uint32_t x = 0; x < expand_src_pitch; ++x)
                    std::fprintf(stderr, "%02x", vram_[(src_addr + y * expand_src_pitch + x) & vram_mask]);
                std::fputc('\n', stderr);
            }
        }
    }

    const uint32_t skip_left = gr_[0x2Fu] & (bpp == 3u ? 0x1Fu : 0x07u);
    for (uint32_t y = 0; y < height_lines; ++y) {
        const uint32_t row_dst = backward ? (dst_addr - y * dst_pitch) : (dst_addr + y * dst_pitch);
        const uint32_t row_src = backward ? (src_addr - y * src_pitch) : (src_addr + y * src_pitch);
        const uint32_t expand_row_src = backward ? (src_addr - y * expand_src_pitch) : (src_addr + y * expand_src_pitch);
        const uint32_t pat_y = backward ? (7u - (y & 7u)) : (y & 7u);
        const uint8_t mono_pat = (color_expand && pattern && !solid_fill)
                                     ? vram_[((src_addr & ~7u) + pat_y) & vram_mask]
                                     : 0u;
        for (uint32_t bx = 0; bx < width_bytes; ++bx) {
            const uint32_t d_off = (backward ? (row_dst - bx) : (row_dst + bx)) & vram_mask;

            uint8_t s_byte = 0;
            if (solid_fill) {
                s_byte = static_cast<uint8_t>((fg >> ((bx % bpp) * 8u)) & 0xFFu);
            } else if (color_expand) {
                const uint32_t px_raw = bx / bpp;
                const uint32_t px = backward ? (width_px - 1u - px_raw) : px_raw;
                if ((bpp == 3u ? bx : px) < skip_left) continue;
                const uint8_t mono_byte = pattern
                                              ? mono_pat
                                              : vram_[(expand_row_src + (px >> 3)) & vram_mask];
                const bool bit_set = ((mono_byte >> (7u - (px & 7u))) & 1u) != 0u;
                const bool is_fg = invert_expand ? !bit_set : bit_set;
                if (transparent && !is_fg) continue;
                const uint32_t color = is_fg
                                           ? ((model_ != Model::PicassoIV && invert_expand && transparent) ? bg : fg)
                                           : bg;
                s_byte = static_cast<uint8_t>((color >> ((bx % bpp) * 8u)) & 0xFFu);
            } else if (pattern) {
                const uint32_t pat_stride = 8u * bpp;
                const uint32_t pat_x = backward ? (pat_stride - 1u - (bx % pat_stride)) : (bx % pat_stride);
                const uint32_t pat_off = (pat_base + pat_y * pat_stride + pat_x) & vram_mask;
                s_byte = vram_[pat_off];
            } else {
                const uint32_t s_off = (backward ? (row_src - bx) : (row_src + bx)) & vram_mask;
                s_byte = vram_[s_off];
                if (transparent && bpp <= 2u) {
                    if (bpp == 1u) {
                        if ((s_byte & static_cast<uint8_t>(transp_mask)) ==
                            static_cast<uint8_t>(transp_color & transp_mask)) {
                            continue;
                        }
                    } else {
                        const uint32_t px_s = (backward ? (row_src - (bx & ~1u) - 1u) : (row_src + (bx & ~1u))) & vram_mask;
                        if (px_s + 1u < vram_.size()) {
                            const uint16_t p16 = static_cast<uint16_t>(
                                (static_cast<uint16_t>(vram_[px_s + 1u]) << 8) | vram_[px_s]);
                            if ((p16 & transp_mask) == (transp_color & transp_mask)) continue;
                        }
                    }
                }
            }
            vram_[d_off] = static_cast<uint8_t>(apply_rop(s_byte, vram_[d_off], rop) & 0xFFu);
        }
    }
}

void PicassoDevice::render_frame() {
    if (!active() || vram_.empty()) return;

    if (model_ == Model::PicassoIV && p4_trace_enabled()) {
        static uint32_t previous_width = 0, previous_height = 0, previous_pitch = 0, previous_offset = 0;
        static int previous_format = -1;
        if (previous_width != width_ || previous_height != height_ || previous_pitch != pitch_ ||
            previous_offset != fb_offset_ || previous_format != static_cast<int>(format_)) {
            std::fprintf(stderr, "[PIV] framebuffer %ux%u pitch=%u offset=%06x format=%d dac=%02x\n",
                         width_, height_, pitch_, fb_offset_, static_cast<int>(format_), hidden_dac_);
            previous_width = width_; previous_height = height_; previous_pitch = pitch_;
            previous_offset = fb_offset_; previous_format = static_cast<int>(format_);
        }
    }

    const size_t pixels = static_cast<size_t>(width_) * static_cast<size_t>(height_);
    if (framebuffer_.size() != pixels) {
        framebuffer_.resize(pixels);
    }
    if (screen_off_) {
        std::fill(framebuffer_.begin(), framebuffer_.end(), 0xFF000000u);
        return;
    }

    const uint32_t bpp = (format_ == PixelFormat::Clut8) ? 1u
                       : (format_ == PixelFormat::Rgb555 || format_ == PixelFormat::Rgb565) ? 2u
                       : (format_ == PixelFormat::Rgb24) ? 3u : 4u;
    const uint32_t stride = (pitch_ > 0) ? pitch_ : (static_cast<uint32_t>(width_) * bpp);

    for (uint32_t y = 0; y < height_; ++y) {
        const uint32_t row_off = fb_offset_ + y * stride;
        uint32_t* dst = &framebuffer_[static_cast<size_t>(y) * width_];
        if (row_off + static_cast<uint32_t>(width_) * bpp > vram_.size()) {
            std::fill_n(dst, width_, 0xFF000000u);
            continue;
        }
        const uint8_t* src = &vram_[row_off];
        switch (format_) {
            case PixelFormat::Clut8:
                for (uint32_t x = 0; x < width_; ++x) {
                    dst[x] = 0xFF000000u | clut_[src[x] & pel_mask_];
                }
                break;
            case PixelFormat::Rgb565:
                for (uint32_t x = 0; x < width_; ++x) {
                    const uint16_t p = static_cast<uint16_t>((static_cast<uint16_t>(src[x * 2u + 1u]) << 8) | src[x * 2u]);
                    const uint8_t r = static_cast<uint8_t>(((p >> 11) & 0x1Fu) * 255u / 31u);
                    const uint8_t g = static_cast<uint8_t>(((p >> 5) & 0x3Fu) * 255u / 63u);
                    const uint8_t b = static_cast<uint8_t>((p & 0x1Fu) * 255u / 31u);
                    dst[x] = pack_host_bgra(r, g, b);
                }
                break;
            case PixelFormat::Rgb555:
                for (uint32_t x = 0; x < width_; ++x) {
                    const uint16_t p = static_cast<uint16_t>((static_cast<uint16_t>(src[x * 2u + 1u]) << 8) | src[x * 2u]);
                    const uint8_t r = static_cast<uint8_t>(((p >> 10) & 0x1Fu) * 255u / 31u);
                    const uint8_t g = static_cast<uint8_t>(((p >> 5) & 0x1Fu) * 255u / 31u);
                    const uint8_t b = static_cast<uint8_t>((p & 0x1Fu) * 255u / 31u);
                    dst[x] = pack_host_bgra(r, g, b);
                }
                break;
            case PixelFormat::Rgb24:
                for (uint32_t x = 0; x < width_; ++x) {
                    dst[x] = pack_host_bgra(src[x * 3u + 2u], src[x * 3u + 1u], src[x * 3u + 0u]);
                }
                break;
            case PixelFormat::Bgra32:
                for (uint32_t x = 0; x < width_; ++x) {
                    dst[x] = pack_host_bgra(src[x * 4u + 2u], src[x * 4u + 1u], src[x * 4u + 0u]);
                }
                break;
        }
    }

    if (cursor_enable_ && vram_.size() >= 16384u) {
        const bool large = (sr_[0x12u] & 0x04u) != 0u;
        const uint32_t cur_base = static_cast<uint32_t>(vram_.size()) - 16384u +
                                  static_cast<uint32_t>(sr_[0x13u] & (large ? 0x3Cu : 0x3Fu)) * 256u;
        const uint32_t row_stride = large ? 16u : 4u;
        const uint32_t plane1_off = large ? 8u : 128u;
        const uint32_t color0 = 0xFF000000u | cursor_clut_[0];
        const uint32_t color1 = 0xFF000000u | cursor_clut_[15];

        for (uint32_t cy = 0; cy < cursor_h_; ++cy) {
            const int32_t sy = cursor_y_ + static_cast<int32_t>(cy);
            if (sy < 0 || sy >= static_cast<int32_t>(height_)) continue;
            const uint32_t row_off = cur_base + cy * row_stride;
            if (row_off + plane1_off + (large ? 8u : 4u) > vram_.size()) continue;

            uint32_t* dst = &framebuffer_[static_cast<size_t>(sy) * width_];
            for (uint32_t cx = 0; cx < cursor_w_; ++cx) {
                const int32_t sx = cursor_x_ + static_cast<int32_t>(cx);
                if (sx < 0 || sx >= static_cast<int32_t>(width_)) continue;
                const uint32_t byte_idx = cx >> 3;
                const uint32_t bit_shift = 7u - (cx & 7u);
                const uint8_t b0 = (vram_[row_off + byte_idx] >> bit_shift) & 1u;
                const uint8_t b1 = (vram_[row_off + plane1_off + byte_idx] >> bit_shift) & 1u;
                switch (b0 | (b1 << 1)) {
                    case 1: dst[sx] ^= 0x00FFFFFFu; break;
                    case 2: dst[sx] = color0; break;
                    case 3: dst[sx] = color1; break;
                    default: break;
                }
            }
        }
    }
}

}  // namespace amiga
