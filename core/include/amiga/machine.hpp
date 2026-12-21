#pragma once

#include "amiga/amiga_bus.hpp"
#include "amiga/a2065.hpp"
#include "amiga/akiko.hpp"
#include "amiga/cd32_fmv.hpp"
#include "amiga/toccata.hpp"
#include "amiga/cia.hpp"
#include "amiga/custom.hpp"
#include "amiga/floppy.hpp"
#include "amiga/gayle_ide.hpp"
#include "amiga/hard_drive.hpp"
#include "amiga/pcmcia_ne2000.hpp"
#include "amiga/shared_folder.hpp"
#include "amiga/picasso.hpp"
#include "amiga/m68k.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>

namespace amiga {

/// Top-level Amiga 500 machine tying CPU, bus, CIA-A/B and custom chips together.
class Amiga500 {
public:
    Amiga500();

    void set_model(AmigaModel model);
    AmigaModel model() const { return model_; }
    void set_a500_chip_ram_512k(bool enabled) { bus_.set_a500_chip_ram_512k(enabled); }
    bool a500_chip_ram_512k() const { return bus_.a500_chip_ram_512k(); }
    void set_a500_slow_ram_enabled(bool enabled) { bus_.set_a500_slow_ram_enabled(enabled); }
    bool a500_slow_ram_enabled() const { return bus_.a500_slow_ram_enabled(); }
    void set_a600_chip_ram_2mb(bool enabled) { bus_.set_a600_chip_ram_2mb(enabled); }
    bool a600_chip_ram_2mb() const { return bus_.a600_chip_ram_2mb(); }
    void set_fast_ram_mb(uint32_t mb) { bus_.set_fast_ram_mb(mb); }
    bool load_rom(const uint8_t* data, size_t size);
    bool load_ext_rom(const uint8_t* data, size_t size);
    void clear_ext_rom();
    bool insert_adf(const std::string& path);
    bool insert_adf(size_t unit, const std::string& path);
    void eject_adf();
    void eject_adf(size_t unit);
    void set_floppy_enabled(size_t unit, bool enabled);
    void clear_hdfs();
    size_t add_hdf(const std::string& path);
    void remove_hdf(size_t index);
    void set_native_ide_enabled(bool enabled);
    bool native_ide_enabled() const { return native_ide_enabled_; }
    void set_shared_folder(const std::string& path, const std::string& volume_name = "Mac", bool bootable = false);
    const std::string& shared_folder_path() const { return shared_folder_.shared_folder_path(); }
    void set_whd_folder(const std::string& path, const std::string& volume_name = "WHD", bool bootable = false);
    const std::string& whd_folder_path() const { return whd_folder_.shared_folder_path(); }
    void set_cd_folder(const std::string& path, const std::string& volume_name = "CD0");
    const std::string& cd_folder_path() const { return cd_folder_.shared_folder_path(); }
    void set_rtg_enabled(bool enabled);
    bool rtg_enabled() const { return rtg_enabled_; }
    void set_rtg_card_type(PicassoDevice::Model type);
    PicassoDevice::Model rtg_card_type() const { return rtg_card_type_; }
    bool load_picasso_iv_rom(const uint8_t* data, size_t size);
    bool rtg_active() const;
    uint16_t rtg_width() const;
    uint16_t rtg_height() const;
    const uint32_t* rtg_framebuffer() const;
    void set_pcmcia_nic_inserted(bool inserted) { pcmcia_nic_.set_inserted(inserted); }
    bool pcmcia_nic_inserted() const { return pcmcia_nic_.inserted(); }
    PcmciaNe2000& pcmcia_nic() { return pcmcia_nic_; }
    const PcmciaNe2000& pcmcia_nic() const { return pcmcia_nic_; }
    void set_a2065_inserted(bool inserted) { a2065_.set_inserted(inserted); }
    bool a2065_inserted() const { return a2065_.inserted(); }
    A2065Ethernet& a2065() { return a2065_; }
    const A2065Ethernet& a2065() const { return a2065_; }
    void set_toccata_enabled(bool enabled) { toccata_.set_enabled(enabled); }
    bool toccata_enabled() const { return toccata_.enabled(); }
    ToccataAudio& toccata() { return toccata_; }
    const ToccataAudio& toccata() const { return toccata_; }
    void set_cd32_fmv_enabled(bool enabled) { cd32_fmv_.set_enabled(enabled); }
    bool cd32_fmv_enabled() const { return cd32_fmv_.enabled(); }
    bool load_cd32_fmv_rom(const uint8_t* data, size_t size) { return cd32_fmv_.load_rom(data, size); }
    Cd32Fmv& cd32_fmv() { return cd32_fmv_; }
    const Cd32Fmv& cd32_fmv() const { return cd32_fmv_; }
    void reset();
    void key_event(uint8_t rawkey, bool pressed);
    void type_text(const std::string& text);
    std::string read_clipboard_text() const;
    void set_joystick(bool up, bool down, bool left, bool right, bool fire);
    void set_joystick_port(int port, bool up, bool down, bool left, bool right, bool fire, bool fire2 = false);
    void set_cd32_pad(int port, uint16_t buttons);
    void mouse_move(int32_t dx, int32_t dy);
    void set_mouse_buttons(bool left, bool right);

    /// Executes one CPU instruction and advances CIA/custom chip clocks accordingly.
    uint32_t step_instruction();

    /// Runs the machine until one PAL video frame completes.
    void step_frame();

    M68k& cpu() { return cpu_; }
    const M68k& cpu() const { return cpu_; }
    AmigaBus& bus() { return bus_; }
    const AmigaBus& bus() const { return bus_; }
    Cia8520& cia_a() { return cia_a_; }
    Cia8520& cia_b() { return cia_b_; }
    CustomChips& custom() { return custom_; }
    const CustomChips& custom() const { return custom_; }
    FloppyDrive& floppy() { return floppies_[0]; }
    const FloppyDrive& floppy() const { return floppies_[0]; }
    FloppyDrive& floppy(size_t unit) { return floppies_[unit < 4 ? unit : 0]; }
    const FloppyDrive& floppy(size_t unit) const { return floppies_[unit < 4 ? unit : 0]; }
    GayleIde& gayle_ide() { return gayle_ide_; }
    const GayleIde& gayle_ide() const { return gayle_ide_; }
    Akiko& akiko() { return akiko_; }
    const Akiko& akiko() const { return akiko_; }
    const HardDriveController& hd() const { return hd_; }
    PicassoDevice& picasso() { return picasso_; }
    const PicassoDevice& picasso() const { return picasso_; }
    uint32_t led_state() const;
    bool save_arf_file(const std::string& path) const;
    bool load_arf_file(const std::string& path);

private:
    void sync_rtg_routing();
    void sync_cia_a_inputs();
    uint32_t scale_cpu_cycles(uint32_t cpu_cycles);
    uint32_t advance_chipset_cycles(uint32_t cycles);

    AmigaModel model_ = AmigaModel::A500;
    Cia8520 cia_a_;
    Cia8520 cia_b_;
    CustomChips custom_;
    std::array<FloppyDrive, 4> floppies_;
    HardDriveController hd_;
    SharedFolderDevice shared_folder_;
    SharedFolderDevice whd_folder_;
    SharedFolderDevice cd_folder_;
    GayleIde gayle_ide_;
    Akiko akiko_;
    Cd32Fmv cd32_fmv_;
    PcmciaNe2000 pcmcia_nic_;
    A2065Ethernet a2065_;
    ToccataAudio toccata_;
    bool rtg_enabled_ = false;
    bool native_ide_enabled_ = false;
    std::vector<std::string> hdf_paths_;
    PicassoDevice::Model rtg_card_type_ = PicassoDevice::Model::PicassoII;
    PicassoDevice picasso_;
    AmigaBus bus_;
    M68k cpu_;
    uint32_t e_clock_rem_ = 0;
    uint32_t cpu_cycle_rem_ = 0;
    uint32_t step_interleaved_cpu_cycles_ = 0;
    uint32_t step_total_bus_cycles_ = 0;
    bool step_in_progress_ = false;
    std::deque<uint8_t> key_queue_;
    uint32_t key_cooldown_cycles_ = 0;
    bool joy0_fire_ = false;
    bool joy_fire_ = false;
    bool mouse_left_ = false;
    bool mouse_left_physical_ = false;
    uint8_t mouse_left_hold_ = 0;
    bool mouse_right_physical_ = false;
    uint8_t mouse_right_hold_ = 0;
};

}  // namespace amiga
