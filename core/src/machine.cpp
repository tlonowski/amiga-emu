#include "amiga/machine.hpp"

#include <fstream>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace amiga {

Amiga500::Amiga500()
    : cia_a_(0x01u, 0xFDu),  // OVL high, buttons high, floppy bits dynamically updated
      cia_b_(0xC4u, 0xC4u),  // Parallel printer ready (BUSY=0, POUT=0, SEL=1) + serial CTS/DSR/CD ready (0)
      bus_(cia_a_, cia_b_, custom_),
      cpu_(bus_) {
    cia_a_.set_parallel_handshake(true);
    for (size_t i = 0; i < 4; ++i) {
        floppies_[i].set_select_mask(static_cast<uint8_t>(0x08u << i));
        floppies_[i].set_enabled(i == 0);
        custom_.set_floppy(i, &floppies_[i]);
    }
    bus_.set_hard_drive(&hd_);
    bus_.set_shared_folder(&shared_folder_);
    whd_folder_.set_identity(3, "WHD0");
    bus_.set_whd_folder(&whd_folder_);
    cd_folder_.set_identity(4, "CD0", true);
    bus_.set_cd_folder(&cd_folder_);
    bus_.set_gayle_ide(&gayle_ide_);
    akiko_.set_cdrom(&gayle_ide_.cdrom());
    bus_.set_akiko(&akiko_);
    bus_.set_pcmcia_nic(&pcmcia_nic_);
    bus_.set_a2065(&a2065_);
    bus_.set_toccata(&toccata_);
    custom_.set_toccata(&toccata_);
    bus_.set_cd32_fmv(&cd32_fmv_);
    custom_.set_cd32_fmv(&cd32_fmv_);
    custom_.set_potgo_change_callback([this]() { sync_cia_a_inputs(); });
    bus_.set_cpu(&cpu_);
    bus_.set_bus_access_callback([this](uint32_t access_cpu_cycles) {
        if (!step_in_progress_) return;
        step_interleaved_cpu_cycles_ += access_cpu_cycles;
        const uint32_t wait = bus_.take_wait_cycles();
        const uint32_t scaled = scale_cpu_cycles(access_cpu_cycles);
        step_total_bus_cycles_ += advance_chipset_cycles(scaled + wait);
    });
    sync_rtg_routing();
}

void Amiga500::sync_rtg_routing() {
    if (!rtg_enabled_) {
        picasso_.set_enabled(false);
        bus_.set_picasso(nullptr);
        return;
    }

    picasso_.set_model(rtg_card_type_);
    picasso_.set_zorro3(model_ == AmigaModel::A4000);
    picasso_.set_enabled(true);
    bus_.set_picasso(&picasso_);
}

void Amiga500::set_rtg_enabled(bool enabled) {
    if (rtg_enabled_ != enabled) {
        rtg_enabled_ = enabled;
        sync_rtg_routing();
    }
}

void Amiga500::set_rtg_card_type(PicassoDevice::Model type) {
    if (rtg_card_type_ != type) {
        rtg_card_type_ = type;
        sync_rtg_routing();
    }
}

bool Amiga500::load_picasso_iv_rom(const uint8_t* data, size_t size) {
    return picasso_.load_p4_rom(data, size);
}

bool Amiga500::rtg_active() const {
    return rtg_enabled_ && picasso_.active();
}

uint16_t Amiga500::rtg_width() const {
    return rtg_enabled_ ? picasso_.width() : 0;
}

uint16_t Amiga500::rtg_height() const {
    return rtg_enabled_ ? picasso_.height() : 0;
}

const uint32_t* Amiga500::rtg_framebuffer() const {
    return rtg_enabled_ ? picasso_.framebuffer() : nullptr;
}

void Amiga500::set_model(AmigaModel model) {
    model_ = model;
    bus_.set_model(model);
    custom_.set_ecs(model == AmigaModel::A600 || model == AmigaModel::A1200 || model == AmigaModel::A4000 || model == AmigaModel::CD32);
    custom_.set_aga(model == AmigaModel::A1200 || model == AmigaModel::A4000 || model == AmigaModel::CD32);
    custom_.set_floppy_sound_right_side(model != AmigaModel::A4000);
    if (model == AmigaModel::A4000) {
        cpu_.set_cpu_model(M68k::CpuModel::M68030);
        rtg_enabled_ = true;
        rtg_card_type_ = PicassoDevice::Model::PicassoIV;
    } else if (model == AmigaModel::A1200 || model == AmigaModel::CD32) {
        cpu_.set_cpu_model(M68k::CpuModel::M68EC020);
        rtg_enabled_ = false;
    } else {
        cpu_.set_cpu_model(M68k::CpuModel::M68000);
        rtg_enabled_ = false;
    }
    if (model == AmigaModel::CD32) {
        for (auto& f : floppies_) {
            f.set_enabled(false);
        }
    } else {
        floppies_[0].set_enabled(true);
    }
    sync_rtg_routing();
}

bool Amiga500::load_rom(const uint8_t* data, size_t size) {
    return bus_.load_rom(data, size);
}

bool Amiga500::load_ext_rom(const uint8_t* data, size_t size) {
    return bus_.load_ext_rom(data, size);
}

void Amiga500::clear_ext_rom() {
    bus_.clear_ext_rom();
}

bool Amiga500::insert_adf(const std::string& path) {
    return insert_adf(0, path);
}

bool Amiga500::insert_adf(size_t unit, const std::string& path) {
    if (unit >= floppies_.size()) return false;
    floppies_[unit].set_enabled(true);
    return floppies_[unit].insert_adf_file(path);
}

void Amiga500::eject_adf() {
    eject_adf(0);
}

void Amiga500::eject_adf(size_t unit) {
    if (unit < floppies_.size()) {
        floppies_[unit].eject();
    }
}

void Amiga500::set_floppy_enabled(size_t unit, bool enabled) {
    if (unit < floppies_.size()) {
        floppies_[unit].set_enabled(unit == 0 ? true : enabled);
    }
}

void Amiga500::set_native_ide_enabled(bool enabled) {
    if (native_ide_enabled_ == enabled) return;
    native_ide_enabled_ = enabled;
    const auto saved_paths = hdf_paths_;
    clear_hdfs();
    for (const auto& p : saved_paths) {
        add_hdf(p);
    }
}

void Amiga500::clear_hdfs() {
    hd_.clear_units();
    gayle_ide_.detach();
    hdf_paths_.clear();
}

size_t Amiga500::add_hdf(const std::string& path) {
    const bool use_ide = native_ide_enabled_ &&
        (model_ == AmigaModel::A600 || model_ == AmigaModel::A1200 || model_ == AmigaModel::A4000);
    if (use_ide && !gayle_ide_.hdf_attached()) {
        if (gayle_ide_.attach_hdf(path)) {
            hdf_paths_.push_back(path);
            return 0u;
        }
        return static_cast<size_t>(-1);
    }
    const size_t idx = hd_.add_hdf(path);
    if (idx != static_cast<size_t>(-1)) {
        hdf_paths_.push_back(path);
    }
    return idx;
}

void Amiga500::remove_hdf(size_t index) {
    if (index < hdf_paths_.size()) {
        hdf_paths_.erase(hdf_paths_.begin() + static_cast<std::ptrdiff_t>(index));
    }
    const bool had_gayle = native_ide_enabled_ && gayle_ide_.hdf_attached();
    if (had_gayle && index == 0u) {
        gayle_ide_.detach();
        return;
    }
    hd_.remove_hdf(had_gayle ? (index - 1u) : index);
}

void Amiga500::set_shared_folder(const std::string& path, const std::string& volume_name, bool bootable) {
    shared_folder_.set_shared_folder(path, volume_name, bootable);
}

void Amiga500::set_whd_folder(const std::string& path, const std::string& volume_name, bool bootable) {
    whd_folder_.set_shared_folder(path, volume_name, bootable);
}

void Amiga500::set_cd_folder(const std::string& path, const std::string& volume_name) {
    cd_folder_.set_shared_folder(path, volume_name, false);
}

void Amiga500::reset() {
    cia_a_.reset();
    cia_b_.reset();
    custom_.reset();
    for (auto& f : floppies_) {
        f.reset();
    }
    hd_.reset();
    shared_folder_.reset();
    whd_folder_.reset();
    cd_folder_.reset();
    gayle_ide_.reset();
    akiko_.reset();
    pcmcia_nic_.reset();
    picasso_.reset();
    bus_.reset();
    cpu_.reset();
    e_clock_rem_ = 0;
    cpu_cycle_rem_ = 0;
    key_queue_.clear();
    key_cooldown_cycles_ = 0;
    joy0_fire_ = false;
    joy_fire_ = false;
    mouse_left_ = false;
    mouse_left_physical_ = false;
    mouse_left_hold_ = 0;
    mouse_right_physical_ = false;
    mouse_right_hold_ = 0;
    custom_.set_joy0(false, false, false, false);
    custom_.set_joy1(false, false, false, false);
    custom_.set_joy0_fire2(false);
    custom_.set_joy1_fire2(false);
    custom_.set_cd32_pad(0, 0);
    custom_.set_cd32_pad(1, 0);
    sync_cia_a_inputs();
}

void Amiga500::key_event(uint8_t rawkey, bool pressed) {
    const uint8_t code = static_cast<uint8_t>(((rawkey & 0x7Fu) << 1) | (pressed ? 0u : 1u));
    const uint8_t sdr = static_cast<uint8_t>(~code);
    if (key_queue_.size() < 4096) {
        key_queue_.push_back(sdr);
    }
}

void Amiga500::type_text(const std::string& text) {
    // Release modifier keys that may still be held from the host shortcut (e.g. Ctrl+Shift+V)
    for (uint8_t mod : {0x60u, 0x61u, 0x63u, 0x64u, 0x65u, 0x66u, 0x67u}) {
        key_event(mod, false);
    }

    auto map_char = [](unsigned char ch, uint8_t& rawkey, bool& shift) -> bool {
        shift = false;
        if (ch >= 'a' && ch <= 'z') {
            static constexpr uint8_t kLetters[26] = {
                0x20, 0x35, 0x33, 0x22, 0x12, 0x23, 0x24, 0x25, 0x17, 0x26,
                0x27, 0x28, 0x37, 0x36, 0x18, 0x19, 0x10, 0x13, 0x21, 0x14,
                0x16, 0x34, 0x11, 0x32, 0x15, 0x31
            };
            rawkey = kLetters[ch - 'a'];
            return true;
        }
        if (ch >= 'A' && ch <= 'Z') {
            static constexpr uint8_t kLetters[26] = {
                0x20, 0x35, 0x33, 0x22, 0x12, 0x23, 0x24, 0x25, 0x17, 0x26,
                0x27, 0x28, 0x37, 0x36, 0x18, 0x19, 0x10, 0x13, 0x21, 0x14,
                0x16, 0x34, 0x11, 0x32, 0x15, 0x31
            };
            rawkey = kLetters[ch - 'A'];
            shift = true;
            return true;
        }
        if (ch >= '1' && ch <= '9') {
            rawkey = static_cast<uint8_t>(0x01u + (ch - '1'));
            return true;
        }
        switch (ch) {
            case '0': rawkey = 0x0A; return true;
            case ' ': rawkey = 0x40; return true;
            case '\n': case '\r': rawkey = 0x44; return true;
            case '\t': rawkey = 0x42; return true;
            case '`': rawkey = 0x00; return true;
            case '~': rawkey = 0x00; shift = true; return true;
            case '!': rawkey = 0x01; shift = true; return true;
            case '@': rawkey = 0x02; shift = true; return true;
            case '#': rawkey = 0x03; shift = true; return true;
            case '$': rawkey = 0x04; shift = true; return true;
            case '%': rawkey = 0x05; shift = true; return true;
            case '^': rawkey = 0x06; shift = true; return true;
            case '&': rawkey = 0x07; shift = true; return true;
            case '*': rawkey = 0x08; shift = true; return true;
            case '(': rawkey = 0x09; shift = true; return true;
            case ')': rawkey = 0x0A; shift = true; return true;
            case '-': rawkey = 0x0B; return true;
            case '_': rawkey = 0x0B; shift = true; return true;
            case '=': rawkey = 0x0C; return true;
            case '+': rawkey = 0x0C; shift = true; return true;
            case '\\': rawkey = 0x0D; return true;
            case '|': rawkey = 0x0D; shift = true; return true;
            case '[': rawkey = 0x1A; return true;
            case '{': rawkey = 0x1A; shift = true; return true;
            case ']': rawkey = 0x1B; return true;
            case '}': rawkey = 0x1B; shift = true; return true;
            case ';': rawkey = 0x29; return true;
            case ':': rawkey = 0x29; shift = true; return true;
            case '\'': rawkey = 0x2A; return true;
            case '"': rawkey = 0x2A; shift = true; return true;
            case ',': rawkey = 0x38; return true;
            case '<': rawkey = 0x38; shift = true; return true;
            case '.': rawkey = 0x39; return true;
            case '>': rawkey = 0x39; shift = true; return true;
            case '/': rawkey = 0x3A; return true;
            case '?': rawkey = 0x3A; shift = true; return true;
            default: return false;
        }
    };

    bool shift_held = false;
    for (size_t i = 0; i < text.size(); ++i) {
        unsigned char ch = static_cast<unsigned char>(text[i]);
        if (ch == '\r' && i + 1 < text.size() && text[i + 1] == '\n') {
            continue;
        }
        uint8_t rawkey = 0;
        bool shift = false;
        if (!map_char(ch, rawkey, shift)) continue;
        if (shift != shift_held) {
            key_event(0x60u, shift);
            shift_held = shift;
        }
        key_event(rawkey, true);
        key_event(rawkey, false);
    }
    if (shift_held) {
        key_event(0x60u, false);
    }
}

std::string Amiga500::read_clipboard_text() const {
    auto scan_vec = [](const std::vector<uint8_t>& mem) -> std::string {
        if (mem.size() < 20u) return {};
        std::string found;
        for (size_t off = 0; off + 20u <= mem.size(); off += 2u) {
            if (mem[off] != 'F' || mem[off + 1u] != 'O' ||
                mem[off + 2u] != 'R' || mem[off + 3u] != 'M') {
                continue;
            }
            const uint32_t form_len =
                (static_cast<uint32_t>(mem[off + 4u]) << 24) |
                (static_cast<uint32_t>(mem[off + 5u]) << 16) |
                (static_cast<uint32_t>(mem[off + 6u]) << 8) |
                static_cast<uint32_t>(mem[off + 7u]);
            if (form_len < 12u || form_len > 262144u || off + 8u + form_len > mem.size()) continue;
            if (mem[off + 8u] != 'F' || mem[off + 9u] != 'T' ||
                mem[off + 10u] != 'X' || mem[off + 11u] != 'T') {
                continue;
            }
            uint32_t pos = 12u;
            std::string candidate;
            while (pos + 8u <= 8u + form_len) {
                const size_t cpos = off + pos;
                const uint32_t clen =
                    (static_cast<uint32_t>(mem[cpos + 4u]) << 24) |
                    (static_cast<uint32_t>(mem[cpos + 5u]) << 16) |
                    (static_cast<uint32_t>(mem[cpos + 6u]) << 8) |
                    static_cast<uint32_t>(mem[cpos + 7u]);
                if (pos + 8u + clen > 8u + form_len) break;
                if (mem[cpos] == 'C' && mem[cpos + 1u] == 'H' &&
                    mem[cpos + 2u] == 'R' && mem[cpos + 3u] == 'S') {
                    for (uint32_t k = 0; k < clen; ++k) {
                        const uint8_t ch = mem[cpos + 8u + k];
                        if (ch >= 0x20u || ch == '\n' || ch == '\r' || ch == '\t') {
                            candidate.push_back(static_cast<char>(ch));
                        }
                    }
                }
                pos += 8u + ((clen + 1u) & ~1u);
            }
            if (!candidate.empty()) {
                found = std::move(candidate);
            }
        }
        return found;
    };

    std::string res = scan_vec(bus_.chip_ram_vec());
    if (auto s = scan_vec(bus_.slow_ram_vec()); !s.empty()) res = std::move(s);
    if (auto m = scan_vec(bus_.mb_fast_ram_vec()); !m.empty()) res = std::move(m);
    if (auto f = scan_vec(bus_.fast_ram_vec()); !f.empty()) res = std::move(f);
    return res;
}

void Amiga500::set_joystick(bool up, bool down, bool left, bool right, bool fire) {
    set_joystick_port(1, up, down, left, right, fire, false);
}

void Amiga500::set_joystick_port(int port, bool up, bool down, bool left, bool right, bool fire, bool fire2) {
    const int p = (port == 0) ? 0 : 1;
    if (p == 0) {
        joy0_fire_ = fire;
        custom_.set_joy0(up, down, left, right);
        custom_.set_joy0_fire2(fire2);
    } else {
        joy_fire_ = fire;
        custom_.set_joy1(up, down, left, right);
        custom_.set_joy1_fire2(fire2);
    }
    const uint16_t merged_cd32 = static_cast<uint16_t>(
        (custom_.cd32_pad_buttons(p) & ~0x0003u) |
        (fire2 ? 0x0001u : 0u) |
        (fire ? 0x0002u : 0u));
    custom_.set_cd32_pad(p, merged_cd32);
    sync_cia_a_inputs();
}

void Amiga500::set_cd32_pad(int port, uint16_t buttons) {
    if (port < 0 || port > 1) return;
    custom_.set_cd32_pad(port, buttons);
    if (port == 0) {
        joy0_fire_ = (buttons & 0x0002u) != 0u;
    } else {
        joy_fire_ = (buttons & 0x0002u) != 0u;
    }
    sync_cia_a_inputs();
}

void Amiga500::sync_cia_a_inputs() {
    uint8_t button_bits = 0xC1u;
    if (!custom_.cd32_shift_mode(0) &&
        (mouse_left_ || joy0_fire_ || ((custom_.cd32_pad_buttons(0) & 0x0002u) != 0u))) {
        button_bits &= static_cast<uint8_t>(~0x40u);  // /FIR0
    }
    if (!custom_.cd32_shift_mode(1) &&
        (joy_fire_ || ((custom_.cd32_pad_buttons(1) & 0x0002u) != 0u))) {
        button_bits &= static_cast<uint8_t>(~0x80u);  // /FIR1
    }
    uint8_t status = 0x3Cu;
    for (const auto& f : floppies_) {
        status &= f.cia_a_status_bits();
    }
    cia_a_.set_pra_input_mask(static_cast<uint8_t>(button_bits | status));
}

void Amiga500::mouse_move(int32_t dx, int32_t dy) {
    custom_.add_mouse_delta(dx, dy);
}

void Amiga500::set_mouse_buttons(bool left, bool right) {
    if (left && !mouse_left_physical_) {
        mouse_left_hold_ = 3;
    }
    mouse_left_physical_ = left;
    mouse_left_ = left || (mouse_left_hold_ > 0);

    if (right && !mouse_right_physical_) {
        mouse_right_hold_ = 3;
    }
    mouse_right_physical_ = right;
    custom_.set_mouse_right(right || (mouse_right_hold_ > 0));
    sync_cia_a_inputs();
}

uint32_t Amiga500::scale_cpu_cycles(uint32_t cpu_cycles) {
    if (cpu_cycles == 0u) return 0u;
    if (model_ == AmigaModel::A1200 || model_ == AmigaModel::CD32) {
        const uint32_t tot = cpu_cycles + cpu_cycle_rem_;
        cpu_cycle_rem_ = tot % 2u;
        return tot / 2u;
    }
    if (model_ == AmigaModel::A4000) {
        // 68030 @ 25.0 MHz vs 7.09379 MHz chipset clock (ratio ~3.524:1)
        const uint32_t tot = cpu_cycles * 100u + cpu_cycle_rem_;
        cpu_cycle_rem_ = tot % 352u;
        return tot / 352u;
    }
    return cpu_cycles;
}

uint32_t Amiga500::advance_chipset_cycles(uint32_t cycles) {
    if (cycles == 0u) return 0u;

    if (key_cooldown_cycles_ > cycles) {
        key_cooldown_cycles_ -= cycles;
    } else {
        key_cooldown_cycles_ = 0;
    }
    if (!key_queue_.empty() && key_cooldown_cycles_ == 0 &&
        cia_a_.serial_input_mode() && !cia_a_.sp_pending()) {
        const uint8_t sdr = key_queue_.front();
        key_queue_.pop_front();
        cia_a_.send_serial_byte(sdr);
        key_cooldown_cycles_ = 20000;
    }

    e_clock_rem_ += cycles;
    const uint32_t e_clocks = e_clock_rem_ / 10u;
    e_clock_rem_ %= 10u;
    bus_.set_e_clock_phase(e_clock_rem_);
    if (e_clocks > 0) {
        cia_a_.tick_e_clocks(e_clocks);
        cia_b_.tick_e_clocks(e_clocks);
    }
    for (auto& f : floppies_) {
        f.tick_cycles(cycles);
    }

    const uint16_t prev_vpos = custom_.vpos();
    custom_.set_led_filter((cia_a_.port_a() & 0x02u) == 0);
    bool disk_index = false;
    if (model_ == AmigaModel::CD32) {
        akiko_.tick(cycles);
        cd32_fmv_.tick(cycles);
    }
    const bool frame_done = custom_.tick_cpu_cycles(
        cycles, cia_a_.irq_active() || bus_.gayle_irq_active() || picasso_.irq_active() || a2065_.irq_pending() ||
                (model_ == AmigaModel::CD32 && akiko_.irq_pending()),
        cia_b_.irq_active() || bus_.gayle_int6_active() || toccata_.irq_pending() ||
                (model_ == AmigaModel::CD32 && cd32_fmv_.irq_pending()),
        disk_index);
    if (frame_done) {
        picasso_.on_vblank();
    }
    if (disk_index) {
        cia_b_.raise_flag_irq();
    }
    if (custom_.vpos() != prev_vpos) {
        cia_b_.tick_tod();  // HSYNC
    }
    if (frame_done) {
        cia_a_.tick_tod();  // VSYNC
        hd_.tick_frame();
        shared_folder_.tick_frame();
        whd_folder_.tick_frame();
        cd_folder_.tick_frame();
        gayle_ide_.cdrom().tick_frame();
        akiko_.tick_frame();
        a2065_.poll();
        if (mouse_left_hold_ > 0) {
            --mouse_left_hold_;
            if (mouse_left_hold_ == 0 && !mouse_left_physical_) {
                mouse_left_ = false;
                sync_cia_a_inputs();
            }
        }
        if (mouse_right_hold_ > 0) {
            --mouse_right_hold_;
            if (mouse_right_hold_ == 0 && !mouse_right_physical_) {
                custom_.set_mouse_right(false);
            }
        }
    }
    return cycles;
}

uint32_t Amiga500::step_instruction() {
    auto update_floppies = [&]() {
        const uint8_t prb = cia_b_.port_b();
        for (auto& f : floppies_) {
            f.write_cia_b_prb(prb);
        }
        sync_cia_a_inputs();
    };

    update_floppies();
    (void)bus_.take_wait_cycles();
    step_interleaved_cpu_cycles_ = 0;
    step_total_bus_cycles_ = 0;
    step_in_progress_ = true;
    const uint32_t cpu_cycles = cpu_.step();
    step_in_progress_ = false;
    update_floppies();

    const uint32_t rem_cpu = (cpu_cycles > step_interleaved_cpu_cycles_)
                                 ? (cpu_cycles - step_interleaved_cpu_cycles_)
                                 : 0u;
    const uint32_t wait = bus_.take_wait_cycles();
    uint32_t tail_bus = scale_cpu_cycles(rem_cpu) + wait;
    if (step_total_bus_cycles_ + tail_bus == 0u) {
        tail_bus = 1u;
    }
    step_total_bus_cycles_ += advance_chipset_cycles(tail_bus);

    cpu_.set_ipl(custom_.current_ipl());
    return step_total_bus_cycles_;
}

void Amiga500::step_frame() {
    uint64_t guard = 0;
    const uint16_t start_vpos = custom_.vpos();
    bool left_start = false;
    while (guard++ < 200000) {
        step_instruction();
        const uint16_t v = custom_.vpos();
        if (v != start_vpos) {
            left_start = true;
        } else if (left_start) {
            break;
        }
    }
    if (rtg_enabled_ && picasso_.active()) {
        picasso_.render_frame();
    }
    if (std::getenv("AMI_PICASSO_IV_TRACE") && rtg_card_type_ == PicassoDevice::Model::PicassoIV && picasso_.active() && picasso_.screen_off()) {
        static unsigned blank_frames = 0;
        if (++blank_frames % 100u == 1u) {
            std::fprintf(stderr, "[PIV] blank frame pc=%08x sr=%04x irq=%d\n", cpu_.pc(), cpu_.sr(), picasso_.irq_active());
        }
    }
    pcmcia_nic_.poll();
}

uint32_t Amiga500::led_state() const {
    uint32_t state = 0x01u;  // Bit 0: Power LED always on
    if ((cia_a_.port_a() & 0x02u) == 0) {
        state |= 0x08u;      // Bit 3: /LED filter active (bright)
    }
    uint8_t active_cyl = 0xFFu;
    uint32_t sel_motor_mask = 0u;
    uint32_t any_motor_mask = 0u;
    for (size_t i = 0; i < floppies_.size(); ++i) {
        const auto& f = floppies_[i];
        if (f.enabled() && f.motor_on()) {
            state |= 0x02u;  // Bit 1: Floppy LED
            any_motor_mask |= (0x10u << i);
            if (f.selected()) {
                sel_motor_mask |= (0x10u << i);
                active_cyl = f.cylinder();
            } else if (active_cyl == 0xFFu) {
                active_cyl = f.cylinder();
            }
        }
    }
    state |= (sel_motor_mask != 0u) ? sel_motor_mask : any_motor_mask;
    if (hd_.active() || shared_folder_.active() || whd_folder_.active() || cd_folder_.active() ||
        gayle_ide_.cdrom().active() || (model_ == AmigaModel::CD32 && akiko_.cd_active())) {
        state |= 0x04u;      // Bit 2: HD / CD LED
    }
    state |= (static_cast<uint32_t>(active_cyl) << 8);
    return state;
}

namespace {
template <typename T>
bool write_pod(std::ostream& out, const T& val) {
    out.write(reinterpret_cast<const char*>(&val), sizeof(T));
    return out.good();
}

template <typename T>
bool read_pod(std::istream& in, T& val) {
    in.read(reinterpret_cast<char*>(&val), sizeof(T));
    return in.good();
}

bool write_string(std::ostream& out, const std::string& s) {
    const uint32_t len = static_cast<uint32_t>(s.size());
    if (!write_pod(out, len)) return false;
    if (len > 0) {
        out.write(s.data(), len);
    }
    return out.good();
}

bool read_string(std::istream& in, std::string& s) {
    uint32_t len = 0;
    if (!read_pod(in, len) || len > 65536u) return false;
    s.resize(len);
    if (len > 0) {
        in.read(s.data(), len);
    }
    return in.good();
}

bool write_bytes(std::ostream& out, const std::vector<uint8_t>& v) {
    const uint32_t len = static_cast<uint32_t>(v.size());
    if (!write_pod(out, len)) return false;
    if (len > 0) {
        out.write(reinterpret_cast<const char*>(v.data()), len);
    }
    return out.good();
}

bool read_bytes(std::istream& in, std::vector<uint8_t>& v, uint32_t max_len) {
    uint32_t len = 0;
    if (!read_pod(in, len) || len > max_len) return false;
    v.resize(len);
    if (len > 0) {
        in.read(reinterpret_cast<char*>(v.data()), len);
    }
    return in.good();
}
}  // namespace

bool Amiga500::save_arf_file(const std::string& path) const {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;

    const char magic[4] = {'A', 'R', 'F', '1'};
    out.write(magic, 4);
    const uint32_t version = 2u;
    if (!write_pod(out, version)) return false;

    // 1. Machine model and RAM sizes
    const uint8_t model_u8 = static_cast<uint8_t>(model_);
    const uint8_t chip512 = bus_.a500_chip_ram_512k() ? 1u : 0u;
    const uint8_t chip2m = bus_.a600_chip_ram_2mb() ? 1u : 0u;
    const uint32_t fast_mb = bus_.fast_ram_mb();
    if (!write_pod(out, model_u8) ||
        !write_pod(out, chip512) ||
        !write_pod(out, chip2m) ||
        !write_pod(out, fast_mb) ||
        !write_pod(out, e_clock_rem_)) {
        return false;
    }

    // 2. Floppies (paths + drive mechanics)
    for (size_t i = 0; i < floppies_.size(); ++i) {
        if (!write_string(out, floppies_[i].disk_path())) return false;
        const auto fstate = floppies_[i].capture_state();
        if (!write_pod(out, fstate)) return false;
    }

    // 3. CPU, CIA-A, CIA-B, CustomChips, and Bus config
    const auto cpu_state = cpu_.capture_state();
    const auto cia_a_state = cia_a_.capture_state();
    const auto cia_b_state = cia_b_.capture_state();
    const auto custom_state = custom_.capture_state();
    const auto bus_cfg = bus_.capture_config_state();
    if (!write_pod(out, cpu_state) ||
        !write_pod(out, cia_a_state) ||
        !write_pod(out, cia_b_state) ||
        !write_pod(out, custom_state) ||
        !write_pod(out, bus_cfg)) {
        return false;
    }

    // 4. Framebuffer snapshot so the screen immediately displays the frozen frame
    const auto& fb = custom_.framebuffer_array();
    out.write(reinterpret_cast<const char*>(fb.data()), fb.size() * sizeof(uint32_t));
    if (!out.good()) return false;

    // 5. Memory buffers (ROM, ExtROM, Chip RAM, Slow RAM, MB Fast RAM, Fast RAM)
    if (!write_bytes(out, bus_.rom_vec()) ||
        !write_bytes(out, bus_.ext_rom_vec()) ||
        !write_bytes(out, bus_.chip_ram_vec()) ||
        !write_bytes(out, bus_.slow_ram_vec()) ||
        !write_bytes(out, bus_.mb_fast_ram_vec()) ||
        !write_bytes(out, bus_.fast_ram_vec())) {
        return false;
    }

    // 6. CD32 / Akiko state (v2)
    if (!write_string(out, gayle_ide_.cdrom().disc_path())) return false;
    const uint8_t cd32_ovl = bus_.cd32_ovl() ? 1u : 0u;
    const auto akiko_state = akiko_.capture_state();
    if (!write_pod(out, cd32_ovl) || !write_pod(out, akiko_state)) {
        return false;
    }

    return out.good();
}

bool Amiga500::load_arf_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;

    char magic[4] = {};
    in.read(magic, 4);
    if (!in.good() || magic[0] != 'A' || magic[1] != 'R' || magic[2] != 'F' || magic[3] != '1') {
        return false;
    }
    uint32_t version = 0;
    if (!read_pod(in, version) || (version != 1u && version != 2u)) return false;

    uint8_t model_u8 = 0;
    uint8_t chip512 = 0;
    uint8_t chip2m = 0;
    uint32_t fast_mb = 0;
    uint32_t saved_e_rem = 0;
    if (!read_pod(in, model_u8) ||
        !read_pod(in, chip512) ||
        !read_pod(in, chip2m) ||
        !read_pod(in, fast_mb) ||
        !read_pod(in, saved_e_rem)) {
        return false;
    }

    std::array<std::string, 4> floppy_paths;
    std::array<FloppyDrive::DriveStateSnapshot, 4> floppy_states;
    for (size_t i = 0; i < 4; ++i) {
        if (!read_string(in, floppy_paths[i]) || !read_pod(in, floppy_states[i])) {
            return false;
        }
    }

    M68k::StateSnapshot cpu_state;
    Cia8520::StateSnapshot cia_a_state;
    Cia8520::StateSnapshot cia_b_state;
    CustomChips::StateSnapshot custom_state;
    AmigaBus::ConfigStateSnapshot bus_cfg;
    if (!read_pod(in, cpu_state) ||
        !read_pod(in, cia_a_state) ||
        !read_pod(in, cia_b_state) ||
        !read_pod(in, custom_state) ||
        !read_pod(in, bus_cfg)) {
        return false;
    }

    std::vector<uint32_t> fb_buf(CustomChips::FB_WIDTH * CustomChips::FB_HEIGHT);
    in.read(reinterpret_cast<char*>(fb_buf.data()), fb_buf.size() * sizeof(uint32_t));
    if (!in.good()) return false;

    std::vector<uint8_t> rom_buf, ext_rom_buf, chip_buf, slow_buf, mb_fast_buf, fast_buf;
    if (!read_bytes(in, rom_buf, 2u * 1024u * 1024u) ||
        !read_bytes(in, ext_rom_buf, 2u * 1024u * 1024u) ||
        !read_bytes(in, chip_buf, 4u * 1024u * 1024u) ||
        !read_bytes(in, slow_buf, 4u * 1024u * 1024u) ||
        !read_bytes(in, mb_fast_buf, 32u * 1024u * 1024u) ||
        !read_bytes(in, fast_buf, 256u * 1024u * 1024u)) {
        return false;
    }

    std::string cd_path;
    uint8_t cd32_ovl = 1u;
    Akiko::StateSnapshot akiko_state;
    if (version >= 2u) {
        if (!read_string(in, cd_path) ||
            !read_pod(in, cd32_ovl) ||
            !read_pod(in, akiko_state)) {
            return false;
        }
    }

    // Apply model and memory config
    set_model(static_cast<AmigaModel>(model_u8 <= 4 ? model_u8 : 0));
    set_a500_chip_ram_512k(chip512 != 0);
    set_a600_chip_ram_2mb(chip2m != 0);
    set_fast_ram_mb(fast_mb);
    reset();

    if (!rom_buf.empty()) {
        load_rom(rom_buf.data(), rom_buf.size());
    }
    if (!ext_rom_buf.empty()) {
        load_ext_rom(ext_rom_buf.data(), ext_rom_buf.size());
    } else {
        clear_ext_rom();
    }

    // Reconnect floppies and restore drive state
    for (size_t i = 0; i < 4; ++i) {
        if (!floppy_paths[i].empty()) {
            insert_adf(i, floppy_paths[i]);
        } else {
            eject_adf(i);
        }
        floppies_[i].restore_state(floppy_states[i]);
    }

    // Restore RAM buffers and re-bind CustomChips / Akiko Chip RAM pointers
    bus_.set_a500_slow_ram_enabled(!slow_buf.empty());
    bus_.chip_ram_vec_mut() = std::move(chip_buf);
    bus_.slow_ram_vec_mut() = std::move(slow_buf);
    bus_.mb_fast_ram_vec_mut() = std::move(mb_fast_buf);
    bus_.fast_ram_vec_mut() = std::move(fast_buf);
    custom_.set_chip_ram(bus_.chip_ram_vec_mut().data(), bus_.chip_ram_vec_mut().size());
    akiko_.set_chip_ram(bus_.chip_ram_vec_mut().data(), bus_.chip_ram_vec_mut().size());

    // Restore component states
    bus_.restore_config_state(bus_cfg);
    if (version >= 2u) {
        if (!cd_path.empty()) {
            gayle_ide_.attach_cdrom(cd_path);
        } else {
            gayle_ide_.detach_cdrom();
        }
        bus_.set_cd32_ovl(cd32_ovl != 0);
        akiko_.restore_state(akiko_state);
    }
    cia_a_.restore_state(cia_a_state);
    cia_b_.restore_state(cia_b_state);
    custom_.restore_state(custom_state);
    std::copy(fb_buf.begin(), fb_buf.end(), custom_.framebuffer_array_mut().begin());
    cpu_.restore_state(cpu_state);
    e_clock_rem_ = saved_e_rem;

    return true;
}

}  // namespace amiga
