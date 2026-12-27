#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace amiga {

class Bus;

/// Hardware emulation of Village Tronic Picasso II (Zorro II, Cirrus Logic CL-GD5428)
/// and Picasso IV (Zorro III/II, Cirrus Logic CL-GD5446 + PCI bridge/FlickerFixer).
///
/// Register & bridge mapping adapted from Amiberry/WinUAE `gfxboard.cpp` (GPLv2+)
/// and Cirrus Logic CL-GD54xx SVGA/BitBLT core adapted from QEMU `cirrus_vga.c` (MIT).
class PicassoDevice {
public:
    enum class Model : uint8_t {
        PicassoII = 0,  // Zorro II: Prod 11 (2 MB VRAM) + Prod 12 (64 KB regs), GD5428 ($98)
        PicassoIV = 1,  // Zorro III (32 MB, Prod 24) / Zorro II (4 MB, Prod 24/23), GD5446 ($B8)
    };

    enum class PixelFormat : uint8_t {
        Clut8 = 0,
        Rgb555 = 1,
        Rgb565 = 2,
        Rgb24 = 3,
        Bgra32 = 4,
    };

    static constexpr uint32_t kPicasso2VramSize = 2u * 1024u * 1024u;
    static constexpr uint32_t kPicasso2RegSize = 0x00010000u;
    static constexpr uint32_t kPicasso4VramSize = 4u * 1024u * 1024u;
    static constexpr uint32_t kPicasso4Z3BoardSize = 0x02000000u;  // 32 MB

    void set_enabled(bool enabled);
    bool enabled() const { return enabled_; }
    void set_model(Model model);
    Model model() const { return model_; }
    void set_zorro3(bool z3);
    bool zorro3() const { return zorro3_; }
    bool load_p4_rom(const uint8_t* data, size_t size);
    bool has_p4_rom() const { return !p4_rom_.empty(); }

    void reset();

    /// True when card is enabled, relay/flicker-fixer selects RTG, and SVGA mode is active.
    bool active() const { return enabled_ && display_enable_ && monswitch_ && width_ > 0 && height_ > 0; }
    bool screen_off() const { return screen_off_; }
    void on_vblank();
    bool irq_active() const { return enabled_ && model_ == Model::PicassoIV && intreq_; }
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

    void render_frame();

    uint32_t base_addr() const { return base_addr_; }
    uint32_t reg_base_addr() const { return reg_base_addr_; }
    bool configured() const { return configured_; }
    uint32_t vram_size() const { return static_cast<uint32_t>(vram_.size()); }

private:
    bool is_z2_mode() const { return model_ == Model::PicassoII || !zorro3_; }
    uint8_t chip_id() const { return model_ == Model::PicassoIV ? 0xB8u : 0x98u; }

    // Picasso II register address munging (WinUAE gfxboard.cpp mungeaddr)
    uint16_t munge_p2_addr(uint32_t off) const;

    // Cirrus VGA I/O ($3B0..$3DF) & GD5446 MMIO
    uint8_t vga_read8(uint16_t port) const;
    void vga_write8(uint16_t port, uint8_t val);
    void write_gr_reg(uint8_t idx, uint8_t val);
    uint32_t mmio_read(uint32_t off, int size) const;
    void mmio_write(uint32_t off, uint32_t val, int size);

    // Picasso IV Z3 bridge / PCI / FlickerFixer
    uint32_t p4_special_read(uint32_t off, int size) const;
    void p4_special_write(uint32_t off, uint32_t val, int size);

    // Cirrus BitBLT engine (QEMU cirrus_vga.c logic)
    void blt_execute();
    void blt_cpu_start();
    void blt_cpu_feed_byte(uint8_t byte);
    uint32_t apply_rop(uint32_t src, uint32_t dst, uint8_t rop) const;
    void update_display_mode();

    Model model_ = Model::PicassoII;
    bool enabled_ = false;
    bool zorro3_ = false;

    // Autoconfig state (Slot 1 = VRAM or Z3 board, Slot 2 = Z2 registers)
    bool configured_ = false;
    bool shut_up_ = false;
    uint32_t base_addr_ = 0;
    bool reg_configured_ = false;
    bool reg_shut_up_ = false;
    uint32_t reg_base_addr_ = 0;

    std::vector<uint8_t> vram_;
    std::vector<uint32_t> framebuffer_;

    // Display state
    bool monswitch_ = false;
    bool monswitch_reset_ = true;
    bool display_enable_ = false;
    bool screen_off_ = false;
    uint16_t width_ = 0;
    uint16_t height_ = 0;
    uint32_t pitch_ = 0;
    PixelFormat format_ = PixelFormat::Clut8;
    uint32_t fb_offset_ = 0;

    // Cirrus VGA register file
    uint8_t misc_out_ = 0x67u;
    uint8_t sr_index_ = 0;
    uint8_t cr_index_ = 0;
    uint8_t gr_index_ = 0;
    uint8_t ar_index_ = 0;
    mutable bool ar_flip_flop_ = false;
    uint8_t pel_mask_ = 0xFFu;
    mutable uint8_t pel_read_idx_ = 0;
    uint8_t pel_write_idx_ = 0;
    mutable uint8_t pel_comp_ = 0;
    uint8_t dac_state_ = 0;
    uint8_t hidden_dac_ = 0;
    mutable uint8_t dac_counter_ = 0;
    mutable uint8_t input_status1_ = 0;
    std::array<uint8_t, 64> sr_{};
    std::array<uint8_t, 128> cr_{};
    std::array<uint8_t, 64> gr_{};
    std::array<uint8_t, 32> ar_{};
    std::array<uint32_t, 256> clut_{};
    std::array<uint32_t, 16> cursor_clut_{};

    // Picasso IV Z3 bridge / PCI / FlickerFixer registers
    uint8_t p4_bank_ = 0;
    uint8_t p4_flifi_ = 1;
    uint8_t p4_i2c_ = 0xFFu;
    bool intreq_ = false;
    uint32_t p4_mmiobase_ = 0x00200000u;
    std::array<uint8_t, 64> p4_pci_{};
    std::array<uint8_t, 64> cirrus_pci_{};
    std::vector<uint8_t> p4_rom_;
    std::vector<uint8_t> p4_automem_;

    // Hardware cursor (SR10..SR13)
    bool cursor_enable_ = false;
    int32_t cursor_x_ = 0;
    int32_t cursor_y_ = 0;
    uint32_t cursor_w_ = 32;
    uint32_t cursor_h_ = 32;

    // CPU-to-Screen BitBLT state
    bool cpu_blt_active_ = false;
    bool cpu_blt_expand_ = false;
    bool cpu_blt_transparent_ = false;
    bool cpu_blt_invert_ = false;
    uint8_t cpu_blt_rop_ = 0x0Du;
    uint32_t cpu_blt_bpp_ = 1;
    uint32_t cpu_blt_dst_addr_ = 0;
    uint32_t cpu_blt_dst_pitch_ = 0;
    uint32_t cpu_blt_width_bytes_ = 0;
    uint32_t cpu_blt_height_ = 0;
    uint32_t cpu_blt_src_row_bytes_ = 0;
    uint32_t cpu_blt_x_byte_ = 0;
    uint32_t cpu_blt_y_ = 0;
    uint32_t cpu_blt_fg_ = 0;
    uint32_t cpu_blt_bg_ = 0;
};

}  // namespace amiga
