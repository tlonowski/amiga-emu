#include "amiga/rtg.hpp"
#include "amiga/bus.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace amiga {

namespace {

constexpr uint32_t kRtgMagic = 0x41525447u;  // 'ARTG'
constexpr uint32_t kRtgVersion = 0x00010000u;

inline uint32_t pack_host_bgra(uint8_t r, uint8_t g, uint8_t b) {
    return 0xFF000000u | (static_cast<uint32_t>(r) << 16) |
           (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
}

}  // namespace

void RtgDevice::set_enabled(bool enabled) {
    if (enabled_ != enabled) {
        enabled_ = enabled;
        reset();
    }
}

void RtgDevice::set_zorro3(bool z3) {
    if (zorro3_ != z3) {
        zorro3_ = z3;
        reset();
    }
}

void RtgDevice::reset() {
    configured_ = false;
    shut_up_ = false;
    base_addr_ = 0;
    display_enable_ = false;
    width_ = 0;
    height_ = 0;
    pitch_ = 0;
    format_ = PixelFormat::Bgra32;
    fb_offset_ = 0;
    dpms_ = 0;

    blt_src_addr_ = 0;
    blt_dst_addr_ = 0;
    blt_src_pitch_ = 0;
    blt_dst_pitch_ = 0;
    blt_src_x_ = 0;
    blt_src_y_ = 0;
    blt_dst_x_ = 0;
    blt_dst_y_ = 0;
    blt_width_ = 0;
    blt_height_ = 0;
    blt_fg_color_ = 0;
    blt_bg_color_ = 0;
    blt_mask_ = 0xFFFFFFFFu;
    blt_bpp_ = 4;
    blt_rop_ = 0xCCu;

    cursor_enable_ = false;
    cursor_x_ = 0;
    cursor_y_ = 0;
    cursor_w_ = 16;
    cursor_h_ = 16;
    cursor_hot_x_ = 0;
    cursor_hot_y_ = 0;
    cursor_colors_ = {0x00000000u, 0x00FFFFFFu, 0x00FF0000u};
    cursor_data_.fill(0);
    clut_.fill(0);

    if (enabled_) {
        const uint32_t target_vram = zorro3_ ? kZ3VramSize : kZ2VramSize;
        if (vram_.size() != target_vram) {
            vram_.assign(target_vram, 0);
        } else {
            std::fill(vram_.begin(), vram_.end(), 0);
        }
    } else {
        vram_.clear();
    }
    framebuffer_.clear();
}

bool RtgDevice::handles_autoconfig_read(uint32_t addr, bool is_z3) const {
    if (!enabled_ || configured_ || shut_up_ || (is_z3 != zorro3_)) return false;
    if (is_z3) {
        return addr >= 0xFF000000u && addr < 0xFF010000u;
    }
    return addr >= 0x00E80000u && addr < 0x00E90000u;
}

bool RtgDevice::handles_autoconfig_write(uint32_t addr, bool is_z3) const {
    return handles_autoconfig_read(addr, is_z3);
}

uint8_t RtgDevice::read_autoconfig8(uint32_t offset, bool is_z3) const {
    if (is_z3) {
        // Zorro III AutoConfig at $FF000000: 16 MB board (size_code=0, ERTF_EXTENDED=0x20), no MEMLIST
        const uint8_t er_type = 0x80u;  // ERT_ZORROIII
        const uint8_t reg = static_cast<uint8_t>(offset & 0xFFu);
        const bool is_low = (offset & 0x100u) != 0;
        uint8_t val = 0x00u;
        switch (reg) {
            case 0x00: return is_low ? static_cast<uint8_t>((er_type & 0x0Fu) << 4)
                                     : static_cast<uint8_t>(er_type & 0xF0u);
            case 0x04: val = 0x60u; break;  // Product = 96 ('P96')
            case 0x08: val = 0x20u; break;  // ERTF_EXTENDED (16 MB)
            case 0x10: val = 0x07u; break;  // Manufacturer $07DB
            case 0x14: val = 0xDBu; break;
            case 0x24: val = 0x60u; break;  // Serial #96
            default:   val = 0x00u; break;
        }
        const uint8_t nibble = is_low ? static_cast<uint8_t>((val & 0x0Fu) << 4)
                                      : static_cast<uint8_t>(val & 0xF0u);
        return static_cast<uint8_t>((~nibble) & 0xF0u);
    }

    // Zorro II AutoConfig at $E80000: 2 MB board (size_code=6), no MEMLIST
    const uint8_t er_type = 0xC6u;  // ERT_ZORROII | 2 MB
    const uint32_t reg = offset & ~2u;
    const bool is_low = (offset & 2u) != 0;
    uint8_t val = 0x00u;
    switch (reg) {
        case 0x00: return is_low ? static_cast<uint8_t>((er_type & 0x0Fu) << 4)
                                 : static_cast<uint8_t>(er_type & 0xF0u);
        case 0x04: val = 0x60u; break;  // Product = 96
        case 0x08: val = 0x00u; break;
        case 0x10: val = 0x07u; break;  // Manufacturer $07DB
        case 0x14: val = 0xDBu; break;
        case 0x24: val = 0x60u; break;
        default:   val = 0x00u; break;
    }
    const uint8_t nibble = is_low ? static_cast<uint8_t>((val & 0x0Fu) << 4)
                                  : static_cast<uint8_t>(val & 0xF0u);
    return static_cast<uint8_t>((~nibble) & 0xF0u);
}

void RtgDevice::write_autoconfig8(uint32_t offset, uint8_t val, bool is_z3) {
    if (is_z3) {
        if (offset == 0x44u) {
            base_addr_ = (base_addr_ & 0x00FF0000u) | (static_cast<uint32_t>(val) << 24);
            configured_ = true;
        } else if (offset == 0x45u) {
            base_addr_ = (base_addr_ & 0xFF000000u) | (static_cast<uint32_t>(val) << 16);
        } else if (offset == 0x4Cu) {
            shut_up_ = true;
        }
        return;
    }
    if (offset == 0x48u) {
        base_addr_ = static_cast<uint32_t>(val) << 16;
        configured_ = true;
    } else if (offset == 0x4Cu) {
        shut_up_ = true;
    }
}

bool RtgDevice::handles_read(uint32_t addr) const {
    if (!enabled_ || !configured_) return false;
    return addr >= base_addr_ && addr < base_addr_ + board_size();
}

bool RtgDevice::handles_write(uint32_t addr) const {
    return handles_read(addr);
}

uint8_t RtgDevice::read8(uint32_t addr) const {
    const uint32_t off = addr - base_addr_;
    if (off < vram_.size()) {
        return vram_[off];
    }
    const uint32_t mo = mmio_offset();
    if (off >= mo && off < mo + kMmioSize) {
        const uint32_t reg = off - mo;
        const uint32_t w = read_mmio32(reg & ~3u);
        return static_cast<uint8_t>((w >> ((3u - (reg & 3u)) * 8u)) & 0xFFu);
    }
    return 0xFFu;
}

uint16_t RtgDevice::read16(uint32_t addr) const {
    const uint32_t off = addr - base_addr_;
    if (off + 1u < vram_.size()) {
        return static_cast<uint16_t>((static_cast<uint16_t>(vram_[off]) << 8) | vram_[off + 1u]);
    }
    const uint32_t mo = mmio_offset();
    if (off >= mo && off + 1u < mo + kMmioSize) {
        const uint32_t reg = off - mo;
        const uint32_t w = read_mmio32(reg & ~3u);
        return static_cast<uint16_t>((reg & 2u) ? (w & 0xFFFFu) : (w >> 16));
    }
    return static_cast<uint16_t>((static_cast<uint16_t>(read8(addr)) << 8) | read8(addr + 1u));
}

uint32_t RtgDevice::read32(uint32_t addr) const {
    const uint32_t off = addr - base_addr_;
    if (off + 3u < vram_.size()) {
        return (static_cast<uint32_t>(vram_[off]) << 24) |
               (static_cast<uint32_t>(vram_[off + 1u]) << 16) |
               (static_cast<uint32_t>(vram_[off + 2u]) << 8) |
               static_cast<uint32_t>(vram_[off + 3u]);
    }
    const uint32_t mo = mmio_offset();
    if (off >= mo && off + 3u < mo + kMmioSize) {
        return read_mmio32(off - mo);
    }
    return (static_cast<uint32_t>(read16(addr)) << 16) | read16(addr + 2u);
}

void RtgDevice::write8(uint32_t addr, uint8_t val, Bus& bus) {
    const uint32_t off = addr - base_addr_;
    if (off < vram_.size()) {
        vram_[off] = val;
        return;
    }
    const uint32_t mo = mmio_offset();
    if (off >= mo && off < mo + kMmioSize) {
        const uint32_t reg = off - mo;
        const uint32_t aligned = reg & ~3u;
        const uint32_t shift = (3u - (reg & 3u)) * 8u;
        const uint32_t cur = read_mmio32(aligned);
        const uint32_t next = (cur & ~(0xFFu << shift)) | (static_cast<uint32_t>(val) << shift);
        write_mmio32(aligned, next, bus);
    }
}

void RtgDevice::write16(uint32_t addr, uint16_t val, Bus& bus) {
    const uint32_t off = addr - base_addr_;
    if (off + 1u < vram_.size()) {
        vram_[off] = static_cast<uint8_t>(val >> 8);
        vram_[off + 1u] = static_cast<uint8_t>(val & 0xFFu);
        return;
    }
    const uint32_t mo = mmio_offset();
    if (off >= mo && off + 1u < mo + kMmioSize) {
        const uint32_t reg = off - mo;
        const uint32_t aligned = reg & ~3u;
        const uint32_t cur = read_mmio32(aligned);
        const uint32_t next = (reg & 2u)
                                  ? ((cur & 0xFFFF0000u) | val)
                                  : ((static_cast<uint32_t>(val) << 16) | (cur & 0xFFFFu));
        write_mmio32(aligned, next, bus);
        return;
    }
    write8(addr, static_cast<uint8_t>(val >> 8), bus);
    write8(addr + 1u, static_cast<uint8_t>(val & 0xFFu), bus);
}

void RtgDevice::write32(uint32_t addr, uint32_t val, Bus& bus) {
    const uint32_t off = addr - base_addr_;
    if (off + 3u < vram_.size()) {
        vram_[off] = static_cast<uint8_t>((val >> 24) & 0xFFu);
        vram_[off + 1u] = static_cast<uint8_t>((val >> 16) & 0xFFu);
        vram_[off + 2u] = static_cast<uint8_t>((val >> 8) & 0xFFu);
        vram_[off + 3u] = static_cast<uint8_t>(val & 0xFFu);
        return;
    }
    const uint32_t mo = mmio_offset();
    if (off >= mo && off + 3u < mo + kMmioSize) {
        write_mmio32(off - mo, val, bus);
        return;
    }
    write16(addr, static_cast<uint16_t>(val >> 16), bus);
    write16(addr + 2u, static_cast<uint16_t>(val & 0xFFFFu), bus);
}

uint32_t RtgDevice::read_mmio32(uint32_t off) const {
    if (off >= 0x0400u && off < 0x0800u) {
        return clut_[(off - 0x0400u) >> 2];
    }
    if (off >= 0x0800u && off < 0x0C00u) {
        const uint32_t i = off - 0x0800u;
        return (static_cast<uint32_t>(cursor_data_[i]) << 24) |
               (static_cast<uint32_t>(cursor_data_[i + 1u]) << 16) |
               (static_cast<uint32_t>(cursor_data_[i + 2u]) << 8) |
               static_cast<uint32_t>(cursor_data_[i + 3u]);
    }
    switch (off) {
        case 0x0000: return kRtgMagic;
        case 0x0004: return kRtgVersion;
        case 0x0008: return static_cast<uint32_t>(vram_.size());
        case 0x000C: return display_enable_ ? 1u : 0u;
        case 0x0010: return width_;
        case 0x0014: return height_;
        case 0x0018: return pitch_;
        case 0x001C: return static_cast<uint32_t>(format_);
        case 0x0020: return fb_offset_;
        case 0x0024: return dpms_;

        case 0x0100: return blt_src_addr_;
        case 0x0104: return blt_dst_addr_;
        case 0x0108: return blt_src_pitch_;
        case 0x010C: return blt_dst_pitch_;
        case 0x0110: return static_cast<uint32_t>(blt_src_x_);
        case 0x0114: return static_cast<uint32_t>(blt_src_y_);
        case 0x0118: return static_cast<uint32_t>(blt_dst_x_);
        case 0x011C: return static_cast<uint32_t>(blt_dst_y_);
        case 0x0120: return blt_width_;
        case 0x0124: return blt_height_;
        case 0x0128: return blt_fg_color_;
        case 0x012C: return blt_bg_color_;
        case 0x0130: return blt_mask_;
        case 0x0134: return blt_bpp_;
        case 0x0138: return 0u;  // Blitter always idle after synchronous execution
        case 0x013C: return blt_rop_;

        case 0x0200: return cursor_enable_ ? 1u : 0u;
        case 0x0204: return static_cast<uint32_t>(cursor_x_);
        case 0x0208: return static_cast<uint32_t>(cursor_y_);
        case 0x020C: return cursor_w_;
        case 0x0210: return cursor_h_;
        case 0x0214: return static_cast<uint32_t>(cursor_hot_x_);
        case 0x0218: return static_cast<uint32_t>(cursor_hot_y_);
        case 0x021C: return cursor_colors_[0];
        case 0x0220: return cursor_colors_[1];
        case 0x0224: return cursor_colors_[2];
        default: return 0u;
    }
}

void RtgDevice::write_mmio32(uint32_t off, uint32_t val, Bus& bus) {
    if (off >= 0x0400u && off < 0x0800u) {
        clut_[(off - 0x0400u) >> 2] = val & 0x00FFFFFFu;
        return;
    }
    if (off >= 0x0800u && off < 0x0C00u) {
        const uint32_t i = off - 0x0800u;
        cursor_data_[i] = static_cast<uint8_t>((val >> 24) & 0xFFu);
        cursor_data_[i + 1u] = static_cast<uint8_t>((val >> 16) & 0xFFu);
        cursor_data_[i + 2u] = static_cast<uint8_t>((val >> 8) & 0xFFu);
        cursor_data_[i + 3u] = static_cast<uint8_t>(val & 0xFFu);
        return;
    }
    switch (off) {
        case 0x000C: display_enable_ = (val != 0); break;
        case 0x0010: width_ = static_cast<uint16_t>(std::min<uint32_t>(val, 1920u)); break;
        case 0x0014: height_ = static_cast<uint16_t>(std::min<uint32_t>(val, 1200u)); break;
        case 0x0018: pitch_ = val; break;
        case 0x001C: format_ = static_cast<PixelFormat>(std::min<uint32_t>(val, 5u)); break;
        case 0x0020: fb_offset_ = val; break;
        case 0x0024: dpms_ = val; break;

        case 0x0100: blt_src_addr_ = val; break;
        case 0x0104: blt_dst_addr_ = val; break;
        case 0x0108: blt_src_pitch_ = val; break;
        case 0x010C: blt_dst_pitch_ = val; break;
        case 0x0110: blt_src_x_ = static_cast<int32_t>(val); break;
        case 0x0114: blt_src_y_ = static_cast<int32_t>(val); break;
        case 0x0118: blt_dst_x_ = static_cast<int32_t>(val); break;
        case 0x011C: blt_dst_y_ = static_cast<int32_t>(val); break;
        case 0x0120: blt_width_ = val; break;
        case 0x0124: blt_height_ = val; break;
        case 0x0128: blt_fg_color_ = val; break;
        case 0x012C: blt_bg_color_ = val; break;
        case 0x0130: blt_mask_ = val; break;
        case 0x0134: blt_bpp_ = std::clamp<uint32_t>(val, 1u, 4u); break;
        case 0x0138: execute_blitter(val, bus); break;
        case 0x013C: blt_rop_ = val & 0xFFu; break;

        case 0x0200: cursor_enable_ = (val != 0); break;
        case 0x0204: cursor_x_ = static_cast<int32_t>(val); break;
        case 0x0208: cursor_y_ = static_cast<int32_t>(val); break;
        case 0x020C: cursor_w_ = std::clamp<uint32_t>(val, 1u, 64u); break;
        case 0x0210: cursor_h_ = std::clamp<uint32_t>(val, 1u, 64u); break;
        case 0x0214: cursor_hot_x_ = static_cast<int32_t>(val); break;
        case 0x0218: cursor_hot_y_ = static_cast<int32_t>(val); break;
        case 0x021C: cursor_colors_[0] = val & 0x00FFFFFFu; break;
        case 0x0220: cursor_colors_[1] = val & 0x00FFFFFFu; break;
        case 0x0224: cursor_colors_[2] = val & 0x00FFFFFFu; break;
        default: break;
    }
}

uint32_t RtgDevice::read_vram_pixel(uint32_t byte_off, uint32_t bpp) const {
    if (byte_off + bpp > vram_.size()) return 0u;
    switch (bpp) {
        case 1: return vram_[byte_off];
        case 2: return (static_cast<uint32_t>(vram_[byte_off]) << 8) | vram_[byte_off + 1u];
        case 3: return (static_cast<uint32_t>(vram_[byte_off]) << 16) |
                       (static_cast<uint32_t>(vram_[byte_off + 1u]) << 8) |
                       vram_[byte_off + 2u];
        case 4: return (static_cast<uint32_t>(vram_[byte_off]) << 24) |
                       (static_cast<uint32_t>(vram_[byte_off + 1u]) << 16) |
                       (static_cast<uint32_t>(vram_[byte_off + 2u]) << 8) |
                       vram_[byte_off + 3u];
        default: return 0u;
    }
}

void RtgDevice::write_vram_pixel(uint32_t byte_off, uint32_t bpp, uint32_t val) {
    if (byte_off + bpp > vram_.size()) return;
    switch (bpp) {
        case 1:
            vram_[byte_off] = static_cast<uint8_t>(val & 0xFFu);
            break;
        case 2:
            vram_[byte_off] = static_cast<uint8_t>((val >> 8) & 0xFFu);
            vram_[byte_off + 1u] = static_cast<uint8_t>(val & 0xFFu);
            break;
        case 3:
            vram_[byte_off] = static_cast<uint8_t>((val >> 16) & 0xFFu);
            vram_[byte_off + 1u] = static_cast<uint8_t>((val >> 8) & 0xFFu);
            vram_[byte_off + 2u] = static_cast<uint8_t>(val & 0xFFu);
            break;
        case 4:
            vram_[byte_off] = static_cast<uint8_t>((val >> 24) & 0xFFu);
            vram_[byte_off + 1u] = static_cast<uint8_t>((val >> 16) & 0xFFu);
            vram_[byte_off + 2u] = static_cast<uint8_t>((val >> 8) & 0xFFu);
            vram_[byte_off + 3u] = static_cast<uint8_t>(val & 0xFFu);
            break;
        default:
            break;
    }
}

uint32_t RtgDevice::apply_rop(uint32_t src, uint32_t dst, uint8_t rop) const {
    uint32_t out = 0u;
    switch (rop) {
        case 0x00u: out = 0u; break;             // BLACKNESS / CLEAR
        case 0xFFu: out = 0xFFFFFFFFu; break;    // WHITENESS / SET
        case 0xCCu: out = src; break;            // SRCCOPY
        case 0x33u: out = ~src; break;           // NOTSRCCOPY
        case 0x55u: out = ~dst; break;           // DSTINVERT
        case 0x66u: out = src ^ dst; break;      // SRCINVERT (XOR)
        case 0x88u: out = src & dst; break;      // SRCAND
        case 0xEEu: out = src | dst; break;      // SRCPAINT (OR)
        case 0xAAu: out = dst; break;            // NOOP
        default: {
            // General bitwise minterm: rop bits [0..3] select (!s&!d, !s&d, s&!d, s&d)
            const uint32_t m00 = (rop & 0x01u) ? (~src & ~dst) : 0u;
            const uint32_t m01 = (rop & 0x02u) ? (~src & dst) : 0u;
            const uint32_t m10 = (rop & 0x04u) ? (src & ~dst) : 0u;
            const uint32_t m11 = (rop & 0x08u) ? (src & dst) : 0u;
            out = m00 | m01 | m10 | m11;
            break;
        }
    }
    return (dst & ~blt_mask_) | (out & blt_mask_);
}

void RtgDevice::execute_blitter(uint32_t cmd, Bus& bus) {
    if (vram_.empty()) return;
    const uint32_t bpp = blt_bpp_;
    const uint32_t dst_pitch = blt_dst_pitch_;
    const uint32_t src_pitch = blt_src_pitch_;

    switch (static_cast<BlitCmd>(cmd)) {
        case BlitCmd::FillRect: {
            for (uint32_t y = 0; y < blt_height_; ++y) {
                const int32_t dy = blt_dst_y_ + static_cast<int32_t>(y);
                if (dy < 0) continue;
                const uint32_t row_off = blt_dst_addr_ + static_cast<uint32_t>(dy) * dst_pitch;
                for (uint32_t x = 0; x < blt_width_; ++x) {
                    const int32_t dx = blt_dst_x_ + static_cast<int32_t>(x);
                    if (dx < 0) continue;
                    const uint32_t off = row_off + static_cast<uint32_t>(dx) * bpp;
                    if (blt_rop_ == 0xCCu && blt_mask_ == 0xFFFFFFFFu) {
                        write_vram_pixel(off, bpp, blt_fg_color_);
                    } else {
                        const uint32_t dst = read_vram_pixel(off, bpp);
                        write_vram_pixel(off, bpp, apply_rop(blt_fg_color_, dst, static_cast<uint8_t>(blt_rop_)));
                    }
                }
            }
            break;
        }
        case BlitCmd::BlitRect: {
            const bool rev_y = (blt_src_addr_ == blt_dst_addr_) && (blt_dst_y_ > blt_src_y_);
            const bool rev_x = (blt_src_addr_ == blt_dst_addr_) && (blt_dst_y_ == blt_src_y_) && (blt_dst_x_ > blt_src_x_);
            for (uint32_t yi = 0; yi < blt_height_; ++yi) {
                const uint32_t y = rev_y ? (blt_height_ - 1u - yi) : yi;
                const int32_t sy = blt_src_y_ + static_cast<int32_t>(y);
                const int32_t dy = blt_dst_y_ + static_cast<int32_t>(y);
                if (sy < 0 || dy < 0) continue;
                const uint32_t srow = blt_src_addr_ + static_cast<uint32_t>(sy) * src_pitch;
                const uint32_t drow = blt_dst_addr_ + static_cast<uint32_t>(dy) * dst_pitch;
                for (uint32_t xi = 0; xi < blt_width_; ++xi) {
                    const uint32_t x = rev_x ? (blt_width_ - 1u - xi) : xi;
                    const int32_t sx = blt_src_x_ + static_cast<int32_t>(x);
                    const int32_t dx = blt_dst_x_ + static_cast<int32_t>(x);
                    if (sx < 0 || dx < 0) continue;
                    const uint32_t soff = srow + static_cast<uint32_t>(sx) * bpp;
                    const uint32_t doff = drow + static_cast<uint32_t>(dx) * bpp;
                    const uint32_t src = read_vram_pixel(soff, bpp);
                    if (blt_rop_ == 0xCCu && blt_mask_ == 0xFFFFFFFFu) {
                        write_vram_pixel(doff, bpp, src);
                    } else {
                        const uint32_t dst = read_vram_pixel(doff, bpp);
                        write_vram_pixel(doff, bpp, apply_rop(src, dst, static_cast<uint8_t>(blt_rop_)));
                    }
                }
            }
            break;
        }
        case BlitCmd::InvertRect: {
            for (uint32_t y = 0; y < blt_height_; ++y) {
                const int32_t dy = blt_dst_y_ + static_cast<int32_t>(y);
                if (dy < 0) continue;
                const uint32_t row_off = blt_dst_addr_ + static_cast<uint32_t>(dy) * dst_pitch;
                for (uint32_t x = 0; x < blt_width_; ++x) {
                    const int32_t dx = blt_dst_x_ + static_cast<int32_t>(x);
                    if (dx < 0) continue;
                    const uint32_t off = row_off + static_cast<uint32_t>(dx) * bpp;
                    const uint32_t dst = read_vram_pixel(off, bpp);
                    write_vram_pixel(off, bpp, dst ^ blt_mask_);
                }
            }
            break;
        }
        case BlitCmd::BlitTemplate: {
            // 1bpp monochrome mask from Amiga bus address `blt_src_addr_` -> FG / BG (or transparent if rop bit 0 == 1)
            const bool transparent = (blt_rop_ & 0x01u) != 0;
            for (uint32_t y = 0; y < blt_height_; ++y) {
                const int32_t dy = blt_dst_y_ + static_cast<int32_t>(y);
                if (dy < 0) continue;
                const uint32_t srow = blt_src_addr_ + (static_cast<uint32_t>(blt_src_y_) + y) * src_pitch;
                const uint32_t drow = blt_dst_addr_ + static_cast<uint32_t>(dy) * dst_pitch;
                for (uint32_t x = 0; x < blt_width_; ++x) {
                    const int32_t dx = blt_dst_x_ + static_cast<int32_t>(x);
                    if (dx < 0) continue;
                    const uint32_t bit_idx = static_cast<uint32_t>(blt_src_x_) + x;
                    const uint8_t byte_val = bus.read8(srow + (bit_idx >> 3));
                    const bool set = ((byte_val >> (7u - (bit_idx & 7u))) & 1u) != 0;
                    if (!set && transparent) continue;
                    const uint32_t off = drow + static_cast<uint32_t>(dx) * bpp;
                    const uint32_t col = set ? blt_fg_color_ : blt_bg_color_;
                    if (blt_mask_ == 0xFFFFFFFFu) {
                        write_vram_pixel(off, bpp, col);
                    } else {
                        const uint32_t dst = read_vram_pixel(off, bpp);
                        write_vram_pixel(off, bpp, (dst & ~blt_mask_) | (col & blt_mask_));
                    }
                }
            }
            break;
        }
        case BlitCmd::BlitPattern: {
            // 8x8 monochrome pattern from Amiga bus address `blt_src_addr_` (8 bytes)
            const bool transparent = (blt_rop_ & 0x01u) != 0;
            for (uint32_t y = 0; y < blt_height_; ++y) {
                const int32_t dy = blt_dst_y_ + static_cast<int32_t>(y);
                if (dy < 0) continue;
                const uint8_t pat_row = bus.read8(blt_src_addr_ + ((static_cast<uint32_t>(dy)) & 7u));
                const uint32_t drow = blt_dst_addr_ + static_cast<uint32_t>(dy) * dst_pitch;
                for (uint32_t x = 0; x < blt_width_; ++x) {
                    const int32_t dx = blt_dst_x_ + static_cast<int32_t>(x);
                    if (dx < 0) continue;
                    const bool set = ((pat_row >> (7u - (static_cast<uint32_t>(dx) & 7u))) & 1u) != 0;
                    if (!set && transparent) continue;
                    const uint32_t off = drow + static_cast<uint32_t>(dx) * bpp;
                    write_vram_pixel(off, bpp, set ? blt_fg_color_ : blt_bg_color_);
                }
            }
            break;
        }
        case BlitCmd::DrawLine: {
            int32_t x0 = blt_src_x_;
            int32_t y0 = blt_src_y_;
            const int32_t x1 = blt_dst_x_;
            const int32_t y1 = blt_dst_y_;
            const int32_t dx = std::abs(x1 - x0);
            const int32_t sx = (x0 < x1) ? 1 : -1;
            const int32_t dy = -std::abs(y1 - y0);
            const int32_t sy = (y0 < y1) ? 1 : -1;
            int32_t err = dx + dy;
            uint32_t pat_bit = 0;
            const uint16_t line_pat = static_cast<uint16_t>(blt_mask_ & 0xFFFFu);

            while (true) {
                if (x0 >= 0 && y0 >= 0) {
                    if (((line_pat >> (15u - (pat_bit & 15u))) & 1u) != 0) {
                        const uint32_t off = blt_dst_addr_ + static_cast<uint32_t>(y0) * dst_pitch + static_cast<uint32_t>(x0) * bpp;
                        if (blt_rop_ == 0x66u) {
                            write_vram_pixel(off, bpp, read_vram_pixel(off, bpp) ^ blt_fg_color_);
                        } else {
                            write_vram_pixel(off, bpp, blt_fg_color_);
                        }
                    }
                }
                ++pat_bit;
                if (x0 == x1 && y0 == y1) break;
                const int32_t e2 = 2 * err;
                if (e2 >= dy) { err += dy; x0 += sx; }
                if (e2 <= dx) { err += dx; y0 += sy; }
            }
            break;
        }
        default:
            break;
    }
}

void RtgDevice::render_frame() {
    if (!active()) return;

    const size_t total_px = static_cast<size_t>(width_) * static_cast<size_t>(height_);
    if (framebuffer_.size() != total_px) {
        framebuffer_.assign(total_px, 0xFF000000u);
    }
    if (dpms_ != 0) {
        std::fill(framebuffer_.begin(), framebuffer_.end(), 0xFF000000u);
        return;
    }

    const uint32_t bpp = (format_ == PixelFormat::Clut8) ? 1u
                       : (format_ == PixelFormat::Rgb565 || format_ == PixelFormat::Rgb555) ? 2u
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
                    dst[x] = 0xFF000000u | clut_[src[x]];
                }
                break;
            case PixelFormat::Rgb565:
                for (uint32_t x = 0; x < width_; ++x) {
                    const uint16_t p = static_cast<uint16_t>((static_cast<uint16_t>(src[x * 2u]) << 8) | src[x * 2u + 1u]);
                    const uint8_t r = static_cast<uint8_t>(((p >> 11) & 0x1Fu) * 255u / 31u);
                    const uint8_t g = static_cast<uint8_t>(((p >> 5) & 0x3Fu) * 255u / 63u);
                    const uint8_t b = static_cast<uint8_t>((p & 0x1Fu) * 255u / 31u);
                    dst[x] = pack_host_bgra(r, g, b);
                }
                break;
            case PixelFormat::Rgb555:
                for (uint32_t x = 0; x < width_; ++x) {
                    const uint16_t p = static_cast<uint16_t>((static_cast<uint16_t>(src[x * 2u]) << 8) | src[x * 2u + 1u]);
                    const uint8_t r = static_cast<uint8_t>(((p >> 10) & 0x1Fu) * 255u / 31u);
                    const uint8_t g = static_cast<uint8_t>(((p >> 5) & 0x1Fu) * 255u / 31u);
                    const uint8_t b = static_cast<uint8_t>((p & 0x1Fu) * 255u / 31u);
                    dst[x] = pack_host_bgra(r, g, b);
                }
                break;
            case PixelFormat::Argb32:
                for (uint32_t x = 0; x < width_; ++x) {
                    dst[x] = pack_host_bgra(src[x * 4u + 1u], src[x * 4u + 2u], src[x * 4u + 3u]);
                }
                break;
            case PixelFormat::Bgra32:
                for (uint32_t x = 0; x < width_; ++x) {
                    dst[x] = pack_host_bgra(src[x * 4u + 2u], src[x * 4u + 1u], src[x * 4u + 0u]);
                }
                break;
            case PixelFormat::Rgb24:
                for (uint32_t x = 0; x < width_; ++x) {
                    dst[x] = pack_host_bgra(src[x * 3u + 0u], src[x * 3u + 1u], src[x * 3u + 2u]);
                }
                break;
        }
    }

    // Hardware 2-bitplane cursor overlay
    if (cursor_enable_) {
        const int32_t cx0 = cursor_x_ - cursor_hot_x_;
        const int32_t cy0 = cursor_y_ - cursor_hot_y_;
        const uint32_t row_bytes = (cursor_w_ + 7u) >> 3;
        for (uint32_t cy = 0; cy < cursor_h_; ++cy) {
            const int32_t sy = cy0 + static_cast<int32_t>(cy);
            if (sy < 0 || sy >= static_cast<int32_t>(height_)) continue;
            for (uint32_t cx = 0; cx < cursor_w_; ++cx) {
                const int32_t sx = cx0 + static_cast<int32_t>(cx);
                if (sx < 0 || sx >= static_cast<int32_t>(width_)) continue;
                const uint32_t byte_off = cy * row_bytes + (cx >> 3);
                const uint32_t bit = 7u - (cx & 7u);
                if (byte_off + 512u >= cursor_data_.size()) continue;
                const uint32_t p0 = (cursor_data_[byte_off] >> bit) & 1u;
                const uint32_t p1 = (cursor_data_[512u + byte_off] >> bit) & 1u;
                const uint32_t idx = (p1 << 1) | p0;
                if (idx != 0u) {
                    framebuffer_[static_cast<size_t>(sy) * width_ + static_cast<size_t>(sx)] =
                        0xFF000000u | cursor_colors_[idx - 1u];
                }
            }
        }
    }
}

}  // namespace amiga
