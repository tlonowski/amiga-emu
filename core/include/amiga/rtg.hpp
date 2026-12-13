#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace amiga {

class Bus;

/// Virtual Zorro III / Zorro II RTG graphics card (Picasso96 / UAEGFX-style)
/// with linear VRAM, 2D hardware blitter/line acceleration, and hardware cursor.
class RtgDevice {
public:
    enum class PixelFormat : uint32_t {
        Clut8 = 0,
        Rgb565 = 1,
        Rgb555 = 2,
        Argb32 = 3,
        Bgra32 = 4,
        Rgb24 = 5,
    };

    enum class BlitCmd : uint32_t {
        None = 0,
        FillRect = 1,
        BlitRect = 2,
        InvertRect = 3,
        BlitTemplate = 4,
        BlitPattern = 5,
        DrawLine = 6,
    };

    static constexpr uint32_t kZ3VramSize = 8u * 1024u * 1024u;
    static constexpr uint32_t kZ3MmioOffset = 0x00800000u;
    static constexpr uint32_t kZ3BoardSize = 0x01000000u;  // 16 MB Zorro III space

    static constexpr uint32_t kZ2VramSize = 1536u * 1024u;  // 1.5 MB VRAM in 2 MB Z2 board
    static constexpr uint32_t kZ2MmioOffset = 0x001F0000u;
    static constexpr uint32_t kZ2BoardSize = 0x00200000u;  // 2 MB Zorro II space

    static constexpr uint32_t kMmioSize = 0x00010000u;

    void set_enabled(bool enabled);
    bool enabled() const { return enabled_; }
    void set_zorro3(bool z3);
    bool zorro3() const { return zorro3_; }

    void reset();

    /// Returns true when the card is enabled AND AmigaOS has activated an RTG display mode.
    bool active() const { return enabled_ && display_enable_ && width_ > 0 && height_ > 0; }
    uint16_t width() const { return width_; }
    uint16_t height() const { return height_; }
    const uint32_t* framebuffer() const { return framebuffer_.data(); }

    bool handles_autoconfig_read(uint32_t addr, bool is_z3) const;
    bool handles_autoconfig_write(uint32_t addr, bool is_z3) const;
    uint8_t read_autoconfig8(uint32_t offset, bool is_z3) const;
    void write_autoconfig8(uint32_t offset, uint8_t val, bool is_z3);

    bool handles_read(uint32_t addr) const;
    bool handles_write(uint32_t addr) const;

    uint8_t read8(uint32_t addr) const;
    uint16_t read16(uint32_t addr) const;
    uint32_t read32(uint32_t addr) const;

    void write8(uint32_t addr, uint8_t val, Bus& bus);
    void write16(uint32_t addr, uint16_t val, Bus& bus);
    void write32(uint32_t addr, uint32_t val, Bus& bus);

    /// Renders active VRAM + hardware cursor to BGRA-compatible uint32_t framebuffer.
    void render_frame();

    uint32_t base_addr() const { return base_addr_; }
    bool configured() const { return configured_; }
    uint32_t vram_size() const { return static_cast<uint32_t>(vram_.size()); }

private:
    uint32_t mmio_offset() const { return zorro3_ ? kZ3MmioOffset : kZ2MmioOffset; }
    uint32_t board_size() const { return zorro3_ ? kZ3BoardSize : kZ2BoardSize; }

    uint32_t read_mmio32(uint32_t off) const;
    void write_mmio32(uint32_t off, uint32_t val, Bus& bus);
    void execute_blitter(uint32_t cmd, Bus& bus);

    uint32_t read_vram_pixel(uint32_t byte_off, uint32_t bpp) const;
    void write_vram_pixel(uint32_t byte_off, uint32_t bpp, uint32_t val);
    uint32_t apply_rop(uint32_t src, uint32_t dst, uint8_t rop) const;

    bool enabled_ = true;
    bool zorro3_ = true;
    bool configured_ = false;
    bool shut_up_ = false;
    uint32_t base_addr_ = 0;

    std::vector<uint8_t> vram_;
    std::vector<uint32_t> framebuffer_;

    // Display registers
    bool display_enable_ = false;
    uint16_t width_ = 0;
    uint16_t height_ = 0;
    uint32_t pitch_ = 0;
    PixelFormat format_ = PixelFormat::Bgra32;
    uint32_t fb_offset_ = 0;
    uint32_t dpms_ = 0;

    // 2D Blitter / Accelerator registers
    uint32_t blt_src_addr_ = 0;
    uint32_t blt_dst_addr_ = 0;
    uint32_t blt_src_pitch_ = 0;
    uint32_t blt_dst_pitch_ = 0;
    int32_t blt_src_x_ = 0;
    int32_t blt_src_y_ = 0;
    int32_t blt_dst_x_ = 0;
    int32_t blt_dst_y_ = 0;
    uint32_t blt_width_ = 0;
    uint32_t blt_height_ = 0;
    uint32_t blt_fg_color_ = 0;
    uint32_t blt_bg_color_ = 0;
    uint32_t blt_mask_ = 0xFFFFFFFFu;
    uint32_t blt_bpp_ = 4;
    uint32_t blt_rop_ = 0xCCu;  // Standard SRCCOPY

    // Hardware cursor
    bool cursor_enable_ = false;
    int32_t cursor_x_ = 0;
    int32_t cursor_y_ = 0;
    uint32_t cursor_w_ = 16;
    uint32_t cursor_h_ = 16;
    int32_t cursor_hot_x_ = 0;
    int32_t cursor_hot_y_ = 0;
    std::array<uint32_t, 3> cursor_colors_{0x00000000u, 0x00FFFFFFu, 0x00FF0000u};
    std::array<uint8_t, 1024> cursor_data_{};

    // 256-entry CLUT (0x00RRGGBB)
    std::array<uint32_t, 256> clut_{};
};

}  // namespace amiga
