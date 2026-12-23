#pragma once

#include "amiga/bus.hpp"
#include "amiga/a2065.hpp"
#include "amiga/akiko.hpp"
#include "amiga/cd32_fmv.hpp"
#include "amiga/toccata.hpp"
#include "amiga/cia.hpp"
#include "amiga/custom.hpp"
#include "amiga/gayle_ide.hpp"
#include "amiga/hard_drive.hpp"
#include "amiga/pcmcia_ne2000.hpp"
#include "amiga/shared_folder.hpp"
#include "amiga/picasso.hpp"
#include "amiga/model.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace amiga {

class M68k;

/// Amiga 500 24-bit memory map and I/O bus.
class AmigaBus final : public Bus {
public:
    static constexpr size_t CHIP_RAM_SIZE = 1024 * 1024;
    static constexpr size_t A1200_CHIP_RAM_SIZE = 2 * 1024 * 1024;
    static constexpr size_t SLOW_RAM_SIZE = 512 * 1024;
    static constexpr size_t MAX_ROM_SIZE = 512 * 1024;

    AmigaBus(Cia8520& cia_a, Cia8520& cia_b, CustomChips& custom);

    void set_model(AmigaModel model);
    AmigaModel model() const { return model_; }
    void set_a500_chip_ram_512k(bool enabled);
    bool a500_chip_ram_512k() const { return a500_chip_512k_; }
    void set_a500_slow_ram_enabled(bool enabled);
    bool a500_slow_ram_enabled() const { return a500_slow_ram_enabled_; }
    void set_a600_chip_ram_2mb(bool enabled);
    bool a600_chip_ram_2mb() const { return a600_chip_2mb_; }
    size_t chip_ram_size() const { return chip_ram_.size(); }
    size_t slow_ram_size() const { return slow_ram_.size(); }
    void set_fast_ram_mb(uint32_t mb);
    uint32_t fast_ram_mb() const { return static_cast<uint32_t>(fast_ram_.size() / (1024u * 1024u)); }
    void reset();
    void reset_peripherals() override;
    uint32_t take_wait_cycles() override;
    void on_bus_access(uint32_t cycles) override;
    void set_bus_access_callback(std::function<void(uint32_t)> cb) { bus_access_cb_ = std::move(cb); }
    void set_e_clock_phase(uint32_t phase) { e_clock_phase_ = phase % 10u; }
    bool is_data_cacheable(uint32_t addr) const override;
    void invalidate_dcache() override;
    uint32_t translate_dma_addr(uint32_t addr, bool is_write) const override;
    bool load_rom(const uint8_t* data, size_t size);
    bool load_ext_rom(const uint8_t* data, size_t size);
    void clear_ext_rom();

    uint8_t read8(uint32_t addr) override;
    uint16_t read16(uint32_t addr) override;
    uint32_t read32(uint32_t addr) override;

    void write8(uint32_t addr, uint8_t val) override;
    void write16(uint32_t addr, uint16_t val) override;
    void write32(uint32_t addr, uint32_t val) override;

    bool ovl_active() const {
        return (model_ == AmigaModel::CD32) ? cd32_ovl_ : ((cia_a_.port_a() & 0x01u) != 0);
    }
    const uint8_t* chip_ram() const { return chip_ram_.data(); }
    void set_hard_drive(HardDriveController* hd) { hd_ = hd; }
    void set_shared_folder(SharedFolderDevice* sf) { shared_folder_ = sf; }
    void set_whd_folder(SharedFolderDevice* wf) { whd_folder_ = wf; }
    void set_cd_folder(SharedFolderDevice* cf) { cd_folder_ = cf; }
    void set_gayle_ide(GayleIde* ide) { gayle_ide_ = ide; }
    void set_pcmcia_nic(PcmciaNe2000* nic) { pcmcia_nic_ = nic; }
    void set_a2065(A2065Ethernet* nic) { a2065_ = nic; }
    void set_akiko(Akiko* akiko) { akiko_ = akiko; }
    void set_cd32_fmv(Cd32Fmv* fmv) { cd32_fmv_ = fmv; }
    void set_toccata(ToccataAudio* toc) { toccata_ = toc; }
    bool gayle_irq_active() const;
    bool gayle_int6_active() const;
    void set_picasso(PicassoDevice* picasso) { picasso_ = picasso; }
    void set_cpu(M68k* cpu) { cpu_ = cpu; }

    struct ConfigStateSnapshot {
        uint8_t model = 0;
        uint8_t a500_chip_512k = 0;
        uint8_t a600_chip_2mb = 0;
        uint8_t fast_ram_configured = 0;
        uint8_t fast_ram_shut_up = 0;
        uint32_t fast_ram_base = 0;
        uint8_t gayle_id_shift = 0;
        uint8_t gayle_status = 0;
        uint8_t gayle_intreq = 0;
        uint8_t gayle_intena = 0;
        uint8_t gayle_cfg = 0;
        uint8_t ramsey_ctrl = 0x08u;
        uint8_t gary_coldstart = 0x80u;
        uint8_t gary_toenb = 0x80u;
        uint8_t gary_timeout = 0x00u;
        uint8_t buster_ctrl = 0x0Bu;
        uint8_t rtc_ctrl_d = 0x08u;
        uint8_t rtc_ctrl_e = 0x00u;
        uint8_t rtc_ctrl_f = 0x04u;
        uint8_t rtc_24h = 1;
        std::array<uint8_t, 16> rtc_bank1{};
        std::array<std::array<uint8_t, 16>, 2> rtc_nvram{};
    };

    ConfigStateSnapshot capture_config_state() const {
        ConfigStateSnapshot s;
        s.model = static_cast<uint8_t>(model_);
        s.a500_chip_512k = a500_chip_512k_ ? 1 : 0;
        s.a600_chip_2mb = a600_chip_2mb_ ? 1 : 0;
        s.fast_ram_configured = fast_ram_configured_ ? 1 : 0;
        s.fast_ram_shut_up = fast_ram_shut_up_ ? 1 : 0;
        s.fast_ram_base = fast_ram_base_;
        s.gayle_id_shift = gayle_id_shift_;
        s.gayle_status = gayle_status_;
        s.gayle_intreq = gayle_intreq_;
        s.gayle_intena = gayle_intena_;
        s.gayle_cfg = gayle_cfg_;
        s.ramsey_ctrl = ramsey_ctrl_;
        s.gary_coldstart = gary_coldstart_;
        s.gary_toenb = gary_toenb_;
        s.gary_timeout = gary_timeout_;
        s.buster_ctrl = buster_ctrl_;
        s.rtc_ctrl_d = rtc_ctrl_d_;
        s.rtc_ctrl_e = rtc_ctrl_e_;
        s.rtc_ctrl_f = rtc_ctrl_f_;
        s.rtc_24h = rtc_24h_ ? 1 : 0;
        s.rtc_bank1 = rtc_bank1_;
        s.rtc_nvram = rtc_nvram_;
        return s;
    }

    void restore_config_state(const ConfigStateSnapshot& s) {
        fast_ram_configured_ = s.fast_ram_configured != 0;
        fast_ram_shut_up_ = s.fast_ram_shut_up != 0;
        fast_ram_base_ = s.fast_ram_base;
        gayle_id_shift_ = s.gayle_id_shift;
        gayle_status_ = s.gayle_status;
        gayle_intreq_ = s.gayle_intreq;
        gayle_intena_ = s.gayle_intena;
        gayle_cfg_ = s.gayle_cfg;
        ramsey_ctrl_ = s.ramsey_ctrl;
        gary_coldstart_ = s.gary_coldstart;
        gary_toenb_ = s.gary_toenb;
        gary_timeout_ = s.gary_timeout;
        buster_ctrl_ = s.buster_ctrl;
        rtc_ctrl_d_ = s.rtc_ctrl_d;
        rtc_ctrl_e_ = s.rtc_ctrl_e;
        rtc_ctrl_f_ = s.rtc_ctrl_f;
        rtc_24h_ = s.rtc_24h != 0;
        rtc_bank1_ = s.rtc_bank1;
        rtc_nvram_ = s.rtc_nvram;
    }

    const std::vector<uint8_t>& chip_ram_vec() const { return chip_ram_; }
    bool cd32_ovl() const { return cd32_ovl_; }
    void set_cd32_ovl(bool v) { cd32_ovl_ = v; }
    const std::vector<uint8_t>& slow_ram_vec() const { return slow_ram_; }
    const std::vector<uint8_t>& mb_fast_ram_vec() const { return mb_fast_ram_; }
    const std::vector<uint8_t>& fast_ram_vec() const { return fast_ram_; }
    const std::vector<uint8_t>& rom_vec() const { return rom_; }
    const std::vector<uint8_t>& ext_rom_vec() const { return ext_rom_; }
    std::vector<uint8_t>& chip_ram_vec_mut() { return chip_ram_; }
    std::vector<uint8_t>& slow_ram_vec_mut() { return slow_ram_; }
    std::vector<uint8_t>& mb_fast_ram_vec_mut() { return mb_fast_ram_; }
    std::vector<uint8_t>& fast_ram_vec_mut() { return fast_ram_; }

private:
    uint8_t read_rom8(uint32_t offset) const;
    uint8_t read8_mapped(uint32_t a, bool& out_mapped);
    bool fast_ram_autoconfig_active() const {
        return !fast_ram_.empty() && !fast_ram_configured_ && !fast_ram_shut_up_;
    }
    bool fast_ram_mapped() const {
        return fast_ram_configured_;
    }
    bool is_zorro3_fast_ram() const {
        return model_ == AmigaModel::A4000 && fast_ram_mb() >= 16u;
    }
    uint8_t read_fast_autoconfig8(uint32_t offset) const;
    uint8_t read_z3_autoconfig8(uint32_t offset) const;
    uint8_t read_rtc8(uint32_t addr) const;
    void write_rtc8(uint32_t addr, uint8_t val);
    void reset_rtc();
    void account_chip_wait(uint32_t normalized_addr, bool is_32bit);
    void account_cia_wait(uint32_t normalized_addr);
    void maybe_trigger_gary_bus_error(uint32_t normalized_addr, bool is_write) const;

    Cia8520& cia_a_;
    Cia8520& cia_b_;
    CustomChips& custom_;
    HardDriveController* hd_ = nullptr;
    SharedFolderDevice* shared_folder_ = nullptr;
    SharedFolderDevice* whd_folder_ = nullptr;
    SharedFolderDevice* cd_folder_ = nullptr;
    uint16_t rom_version_ = 0;

    bool expansion_diag_supported() const { return rom_version_ == 0 || rom_version_ >= 34; }
    bool zorro_slots_supported() const {
        return expansion_diag_supported() && model_ != AmigaModel::A600 && model_ != AmigaModel::CD32;
    }
    GayleIde* gayle_ide_ = nullptr;
    PcmciaNe2000* pcmcia_nic_ = nullptr;
    A2065Ethernet* a2065_ = nullptr;
    Akiko* akiko_ = nullptr;
    Cd32Fmv* cd32_fmv_ = nullptr;
    ToccataAudio* toccata_ = nullptr;
    PicassoDevice* picasso_ = nullptr;
    M68k* cpu_ = nullptr;
    std::function<void(uint32_t)> bus_access_cb_;
    uint32_t e_clock_phase_ = 0;

    std::vector<uint8_t> chip_ram_;
    std::vector<uint8_t> slow_ram_;
    std::vector<uint8_t> mb_fast_ram_;  // A4000 Motherboard Fast RAM ($07000000-$07FFFFFF, 16 MB)
    std::vector<uint8_t> fast_ram_;
    std::vector<uint8_t> rom_;
    std::vector<uint8_t> ext_rom_;
    uint32_t fast_ram_base_ = 0;
    bool fast_ram_configured_ = false;
    bool fast_ram_shut_up_ = false;
    bool a500_chip_512k_ = false;
    bool a500_slow_ram_enabled_ = true;
    bool a600_chip_2mb_ = false;
    bool cd32_ovl_ = true;
    AmigaModel model_ = AmigaModel::A500;
    uint8_t gayle_id_shift_ = 0;
    uint8_t gayle_status_ = 0;
    uint8_t gayle_intreq_ = 0;
    uint8_t gayle_intena_ = 0;
    uint8_t gayle_cfg_ = 0;
    uint8_t ramsey_ctrl_ = 0x08u;
    uint8_t gary_coldstart_ = 0x80u;
    uint8_t gary_toenb_ = 0x80u;
    mutable uint8_t gary_timeout_ = 0x00u;
    uint8_t buster_ctrl_ = 0x0Bu;  // Super Buster rev 11
    uint8_t rtc_ctrl_d_ = 0x08u;
    uint8_t rtc_ctrl_e_ = 0x00u;
    uint8_t rtc_ctrl_f_ = 0x04u;
    bool rtc_24h_ = true;
    bool rtc_hold_active_ = false;
    std::time_t rtc_hold_time_ = 0;
    std::array<uint8_t, 16> rtc_bank1_{};
    std::array<std::array<uint8_t, 16>, 2> rtc_nvram_{};
    uint32_t pending_wait_cycles_ = 0;
    bool suppress_wait_ = false;
    uint16_t last_bus_data_ = 0xFFFFu;
};

}  // namespace amiga
