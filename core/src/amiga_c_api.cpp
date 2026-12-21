#include "amiga/amiga_c_api.h"
#include "amiga/amiga_format.hpp"
#include "amiga/machine.hpp"
#include "amiga/rom_loader.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <vector>

struct AmigaMachine {
    amiga::Amiga500 a500;
};

AmigaMachine* amiga_create(void) {
    return new AmigaMachine();
}

void amiga_destroy(AmigaMachine* machine) {
    delete machine;
}

void amiga_set_model(AmigaMachine* machine, int model) {
    if (!machine) return;
    if (model == 4) machine->a500.set_model(amiga::AmigaModel::CD32);
    else if (model == 3) machine->a500.set_model(amiga::AmigaModel::A4000);
    else if (model == 2) machine->a500.set_model(amiga::AmigaModel::A1200);
    else if (model == 1) machine->a500.set_model(amiga::AmigaModel::A600);
    else machine->a500.set_model(amiga::AmigaModel::A500);
}

void amiga_set_fast_ram_mb(AmigaMachine* machine, uint32_t mb) {
    if (!machine) return;
    machine->a500.set_fast_ram_mb(mb);
}

void amiga_set_a500_chip_ram_512k(AmigaMachine* machine, int enabled) {
    if (!machine) return;
    machine->a500.set_a500_chip_ram_512k(enabled != 0);
}

void amiga_set_a500_slow_ram_enabled(AmigaMachine* machine, int enabled) {
    if (!machine) return;
    machine->a500.set_a500_slow_ram_enabled(enabled != 0);
}

void amiga_set_a600_chip_ram_2mb(AmigaMachine* machine, int enabled) {
    if (!machine) return;
    machine->a500.set_a600_chip_ram_2mb(enabled != 0);
}

int amiga_load_rom(AmigaMachine* machine, const uint8_t* data, size_t size) {
    if (!machine) return 0;
    machine->a500.clear_ext_rom();
    return machine->a500.load_rom(data, size) ? 1 : 0;
}

int amiga_load_kickstart_path(AmigaMachine* machine, const char* path) {
    if (!machine || !path) return 0;
    std::vector<uint8_t> rom;
    if (!amiga::load_kickstart_file(path, rom)) {
        return 0;
    }
    machine->a500.clear_ext_rom();
    if (!machine->a500.load_rom(rom.data(), rom.size())) {
        return 0;
    }
    const std::string p(path);
    std::string ext_path;
    if (p.size() > 4 && p.substr(p.size() - 4) == ".rom") {
        ext_path = p.substr(0, p.size() - 4) + "-ext.rom";
    } else {
        ext_path = p + "-ext.rom";
    }
    std::vector<uint8_t> ext_rom;
    if (amiga::load_kickstart_file(ext_path, ext_rom)) {
        machine->a500.load_ext_rom(ext_rom.data(), ext_rom.size());
    }
    return 1;
}

int amiga_insert_adf_path(AmigaMachine* machine, const char* path) {
    return amiga_insert_adf_unit(machine, 0, path);
}

int amiga_insert_adf_unit(AmigaMachine* machine, int unit, const char* path) {
    if (!machine || !path || unit < 0 || unit >= 4) return 0;
    return machine->a500.insert_adf(static_cast<size_t>(unit), path) ? 1 : 0;
}

void amiga_eject_adf(AmigaMachine* machine) {
    amiga_eject_adf_unit(machine, 0);
}

void amiga_eject_adf_unit(AmigaMachine* machine, int unit) {
    if (machine && unit >= 0 && unit < 4) {
        machine->a500.eject_adf(static_cast<size_t>(unit));
    }
}

void amiga_set_floppy_enabled(AmigaMachine* machine, int unit, int enabled) {
    if (machine && unit >= 0 && unit < 4) {
        machine->a500.set_floppy_enabled(static_cast<size_t>(unit), enabled != 0);
    }
}

void amiga_set_floppy_write_protect(AmigaMachine* machine, int unit, int read_only) {
    if (machine && unit >= 0 && unit < 4) {
        machine->a500.floppy(static_cast<size_t>(unit)).set_write_protected(read_only != 0);
    }
}

void amiga_set_floppy_sound_enabled(AmigaMachine* machine, int enabled) {
    if (machine) {
        machine->a500.custom().set_floppy_sound_enabled(enabled != 0);
    }
}

void amiga_set_smart_stereo_enabled(AmigaMachine* machine, int enabled) {
    if (machine) {
        machine->a500.custom().set_smart_stereo_enabled(enabled != 0);
    }
}

int amiga_get_smart_stereo_enabled(const AmigaMachine* machine) {
    return (machine && machine->a500.custom().smart_stereo_enabled()) ? 1 : 0;
}

void amiga_clear_hdfs(AmigaMachine* machine) {
    if (machine) {
        machine->a500.clear_hdfs();
    }
}

int amiga_add_hdf_path(AmigaMachine* machine, const char* path) {
    if (!machine || !path) return 0;
    return machine->a500.add_hdf(path) != static_cast<size_t>(-1) ? 1 : 0;
}

int amiga_attach_gayle_ide_path(AmigaMachine* machine, const char* path) {
    if (!machine || !path) return 0;
    return machine->a500.gayle_ide().attach_hdf(path) ? 1 : 0;
}

void amiga_detach_gayle_ide(AmigaMachine* machine) {
    if (machine) {
        machine->a500.gayle_ide().detach();
    }
}

int amiga_attach_cdrom_path(AmigaMachine* machine, const char* path) {
    if (!machine || !path) return 0;
    return machine->a500.gayle_ide().attach_cdrom(path) ? 1 : 0;
}

void amiga_detach_cdrom(AmigaMachine* machine) {
    if (machine) {
        machine->a500.gayle_ide().detach_cdrom();
    }
}

const char* amiga_get_cdrom_path(const AmigaMachine* machine) {
    if (!machine) return "";
    return machine->a500.gayle_ide().cdrom().disc_path().c_str();
}

void amiga_set_cd32_nvram_path(AmigaMachine* machine, const char* path) {
    if (machine && path) {
        machine->a500.akiko().set_nvram_path(path);
    }
}

void amiga_set_native_ide_enabled(AmigaMachine* machine, int enabled) {
    if (machine) {
        machine->a500.set_native_ide_enabled(enabled != 0);
    }
}

int amiga_native_ide_enabled(const AmigaMachine* machine) {
    return (machine && machine->a500.native_ide_enabled()) ? 1 : 0;
}

void amiga_set_shared_folder_path(AmigaMachine* machine, const char* path, const char* volume_name) {
    if (!machine) return;
    machine->a500.set_shared_folder(path ? path : "", (volume_name && volume_name[0]) ? volume_name : "Mac", false);
}

void amiga_set_shared_folder_bootable(AmigaMachine* machine, const char* path, const char* volume_name, int bootable) {
    if (!machine) return;
    machine->a500.set_shared_folder(path ? path : "", (volume_name && volume_name[0]) ? volume_name : "Mac", bootable != 0);
}

const char* amiga_get_shared_folder_path(const AmigaMachine* machine) {
    if (!machine) return "";
    return machine->a500.shared_folder_path().c_str();
}

void amiga_set_whd_folder_bootable(AmigaMachine* machine, const char* path, const char* volume_name, int bootable) {
    if (!machine) return;
    machine->a500.set_whd_folder(path ? path : "", (volume_name && volume_name[0]) ? volume_name : "WHD", bootable != 0);
}

const char* amiga_get_whd_folder_path(const AmigaMachine* machine) {
    if (!machine) return "";
    return machine->a500.whd_folder_path().c_str();
}

void amiga_set_cd_folder_path(AmigaMachine* machine, const char* path, const char* volume_name) {
    if (!machine) return;
    machine->a500.set_cd_folder(path ? path : "", (volume_name && volume_name[0]) ? volume_name : "CD0");
}

const char* amiga_get_cd_folder_path(const AmigaMachine* machine) {
    if (!machine) return "";
    return machine->a500.cd_folder_path().c_str();
}

namespace {
void write_be32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[3] = static_cast<uint8_t>(v & 0xFFu);
}

uint32_t read_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}
}  // namespace

int amiga_create_blank_adf_path(const char* path, const char* volume_name) {
    if (!path) return 0;
    constexpr size_t kAdfSize = 80 * 2 * 11 * 512;  // 901,120 bytes
    std::vector<uint8_t> adf(kAdfSize, 0);

    // Bootblock (sectors 0..1): DOS\0 OFS
    adf[0] = 'D'; adf[1] = 'O'; adf[2] = 'S'; adf[3] = 0;
    write_be32(&adf[8], 880);  // Rootblock sector

    uint32_t boot_sum = 0;
    for (size_t i = 0; i < 1024; i += 4) {
        if (i == 4) continue;
        const uint32_t w = read_be32(&adf[i]);
        const uint32_t prev = boot_sum;
        boot_sum += w;
        if (boot_sum < prev) ++boot_sum;
    }
    write_be32(&adf[4], ~boot_sum);

    // Rootblock at sector 880
    uint8_t* root = &adf[880u * 512u];
    write_be32(&root[0], 2);           // T_HEADER
    write_be32(&root[12], 72);         // ht_size = 72 longs
    write_be32(&root[312], 0xFFFFFFFFu); // bm_flag = valid
    write_be32(&root[316], 881);       // bm_pages[0] = sector 881

    const char* vol = (volume_name && volume_name[0] != '\0') ? volume_name : "Empty";
    const size_t vlen = std::min<size_t>(std::strlen(vol), 30);
    root[432] = static_cast<uint8_t>(vlen);
    std::memcpy(&root[433], vol, vlen);
    write_be32(&root[504], 0);         // extension
    write_be32(&root[508], 1);         // ST_ROOT

    uint32_t root_sum = 0;
    for (size_t i = 0; i < 512; i += 4) {
        if (i == 20) continue;
        root_sum += read_be32(&root[i]);
    }
    write_be32(&root[20], static_cast<uint32_t>(-static_cast<int32_t>(root_sum)));

    // Bitmap block at sector 881 (1758 data blocks starting at sector 2)
    uint8_t* bm = &adf[881u * 512u];
    for (size_t b = 2; b < 1760; ++b) {
        if (b == 880 || b == 881) continue;  // mark root and bitmap as used (0)
        const size_t bit_idx = b - 2;
        const size_t long_idx = 1 + (bit_idx / 32);
        const uint32_t bit = 1u << (bit_idx % 32);
        const uint32_t cur = read_be32(&bm[long_idx * 4]);
        write_be32(&bm[long_idx * 4], cur | bit);
    }
    uint32_t bm_sum = 0;
    for (size_t i = 4; i < 512; i += 4) {
        bm_sum += read_be32(&bm[i]);
    }
    write_be32(&bm[0], static_cast<uint32_t>(-static_cast<int32_t>(bm_sum)));

    std::ofstream out(path, std::ios::binary);
    if (!out) return 0;
    out.write(reinterpret_cast<const char*>(adf.data()), static_cast<std::streamsize>(adf.size()));
    return out.good() ? 1 : 0;
}

int amiga_create_blank_hdf_path(const char* path, uint32_t size_mb, const char* volume_name) {
    if (!path || size_mb == 0 || size_mb > 1024) return 0;
    const uint64_t total_bytes = static_cast<uint64_t>(size_mb) * 1024ull * 1024ull;
    const uint32_t total_blocks = static_cast<uint32_t>(total_bytes / 512ull);
    const uint32_t root_block = total_blocks / 2u;
    const uint32_t bm_block = root_block + 1u;

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return 0;

    std::vector<uint8_t> chunk(1024u * 1024u, 0);
    for (uint32_t mb = 0; mb < size_mb; ++mb) {
        out.write(reinterpret_cast<const char*>(chunk.data()), static_cast<std::streamsize>(chunk.size()));
        if (!out) return 0;
    }

    // Write minimal DOS\1 (FFS) bootblock at sector 0
    std::vector<uint8_t> sec0(512, 0);
    sec0[0] = 'D'; sec0[1] = 'O'; sec0[2] = 'S'; sec0[3] = 1;
    write_be32(&sec0[8], root_block);
    out.seekp(0);
    out.write(reinterpret_cast<const char*>(sec0.data()), 512);

    // Write Rootblock at root_block
    std::vector<uint8_t> root(512, 0);
    write_be32(&root[0], 2);           // T_HEADER
    write_be32(&root[12], 72);         // ht_size
    write_be32(&root[312], 0xFFFFFFFFu);
    write_be32(&root[316], bm_block);
    const char* vol = (volume_name && volume_name[0] != '\0') ? volume_name : "Work";
    const size_t vlen = std::min<size_t>(std::strlen(vol), 30);
    root[432] = static_cast<uint8_t>(vlen);
    std::memcpy(&root[433], vol, vlen);
    write_be32(&root[508], 1);         // ST_ROOT
    uint32_t root_sum = 0;
    for (size_t i = 0; i < 512; i += 4) {
        if (i == 20) continue;
        root_sum += read_be32(&root[i]);
    }
    write_be32(&root[20], static_cast<uint32_t>(-static_cast<int32_t>(root_sum)));
    out.seekp(static_cast<std::streamoff>(root_block) * 512);
    out.write(reinterpret_cast<const char*>(root.data()), 512);

    return out.good() ? 1 : 0;
}

void amiga_reset(AmigaMachine* machine) {
    if (machine) {
        machine->a500.reset();
    }
}

uint32_t amiga_step_cpu(AmigaMachine* machine) {
    return machine ? machine->a500.step_instruction() : 0;
}

void amiga_step_frame(AmigaMachine* machine) {
    if (machine) {
        machine->a500.step_frame();
    }
}

uint32_t amiga_get_pc(const AmigaMachine* machine) {
    return machine ? machine->a500.cpu().pc() : 0;
}

uint16_t amiga_get_color0(const AmigaMachine* machine) {
    return machine ? machine->a500.custom().color(0) : 0;
}

uint32_t amiga_get_led_state(const AmigaMachine* machine) {
    return machine ? machine->a500.led_state() : 0;
}

const uint32_t* amiga_framebuffer(const AmigaMachine* machine) {
    if (!machine) return nullptr;
    if (machine->a500.rtg_active()) {
        return machine->a500.rtg_framebuffer();
    }
    return machine->a500.custom().framebuffer();
}

uint16_t amiga_fb_width(void) {
    return amiga::CustomChips::FB_WIDTH;
}

uint16_t amiga_fb_height(void) {
    return amiga::CustomChips::FB_HEIGHT;
}

uint16_t amiga_active_fb_width(const AmigaMachine* machine) {
    if (machine && machine->a500.rtg_active()) {
        return machine->a500.rtg_width();
    }
    return amiga::CustomChips::FB_WIDTH;
}

uint16_t amiga_active_fb_height(const AmigaMachine* machine) {
    if (machine && machine->a500.rtg_active()) {
        return machine->a500.rtg_height();
    }
    return amiga::CustomChips::FB_HEIGHT;
}

int amiga_is_rtg_active(const AmigaMachine* machine) {
    return (machine && machine->a500.rtg_active()) ? 1 : 0;
}

void amiga_set_rtg_enabled(AmigaMachine* machine, int enabled) {
    if (machine) {
        machine->a500.set_rtg_enabled(enabled != 0);
    }
}

int amiga_get_rtg_enabled(const AmigaMachine* machine) {
    return (machine && machine->a500.rtg_enabled()) ? 1 : 0;
}

void amiga_set_rtg_card_type(AmigaMachine* machine, int card_type) {
    if (machine) {
        const auto type = (card_type == 2) ? amiga::PicassoDevice::Model::PicassoIV
                                           : amiga::PicassoDevice::Model::PicassoII;
        machine->a500.set_rtg_card_type(type);
    }
}

int amiga_get_rtg_card_type(const AmigaMachine* machine) {
    if (!machine) return 1;
    return (machine->a500.rtg_card_type() == amiga::PicassoDevice::Model::PicassoIV) ? 2 : 1;
}

int amiga_load_picasso_iv_rom_path(AmigaMachine* machine, const char* path) {
    if (!machine || !path || !*path) return 0;
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return 0;
    const auto sz = file.tellg();
    if (sz <= 0 || sz > 1024 * 1024) return 0;
    std::vector<uint8_t> data(static_cast<size_t>(sz));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(data.data()), sz)) return 0;
    return machine->a500.load_picasso_iv_rom(data.data(), data.size()) ? 1 : 0;
}

size_t amiga_read_audio(AmigaMachine* machine, float* out_stereo, size_t max_frames) {
    if (!machine) return 0;
    const size_t n = machine->a500.custom().read_audio(out_stereo, max_frames);
    if (n > 0) {
        machine->a500.gayle_ide().cdrom().mix_cdda_audio(out_stereo, n, 48000);
    }
    return n;
}

void amiga_key_event(AmigaMachine* machine, uint8_t rawkey, int pressed) {
    if (machine) {
        machine->a500.key_event(rawkey, pressed != 0);
    }
}

void amiga_type_text(AmigaMachine* machine, const char* utf8_text) {
    if (machine && utf8_text) {
        machine->a500.type_text(utf8_text);
    }
}

size_t amiga_read_clipboard_text(const AmigaMachine* machine, char* out_buf, size_t max_len) {
    if (!machine || !out_buf || max_len == 0) return 0;
    const std::string text = machine->a500.read_clipboard_text();
    const size_t n = std::min(text.size(), max_len - 1u);
    if (n > 0) {
        std::memcpy(out_buf, text.data(), n);
    }
    out_buf[n] = '\0';
    return n;
}

void amiga_set_joystick(AmigaMachine* machine, int up, int down, int left, int right, int fire) {
    if (machine) {
        machine->a500.set_joystick(up != 0, down != 0, left != 0, right != 0, fire != 0);
    }
}

void amiga_set_joystick_port(AmigaMachine* machine, int port, int up, int down, int left, int right, int fire, int fire2) {
    if (machine) {
        machine->a500.set_joystick_port(port, up != 0, down != 0, left != 0, right != 0, fire != 0, fire2 != 0);
    }
}

void amiga_set_cd32_pad(AmigaMachine* machine, int port, uint16_t buttons) {
    if (machine) {
        machine->a500.set_cd32_pad(port, buttons);
    }
}

void amiga_mouse_move(AmigaMachine* machine, int32_t dx, int32_t dy) {
    if (machine) {
        machine->a500.mouse_move(dx, dy);
    }
}

void amiga_mouse_buttons(AmigaMachine* machine, int left, int right) {
    if (machine) {
        machine->a500.set_mouse_buttons(left != 0, right != 0);
    }
}

size_t amiga_read_parallel_output(AmigaMachine* machine, uint8_t* out_buf, size_t max_len) {
    if (!machine) return 0;
    return machine->a500.cia_a().drain_parallel_tx(out_buf, max_len);
}

size_t amiga_read_serial_output(AmigaMachine* machine, uint8_t* out_buf, size_t max_len) {
    if (!machine) return 0;
    return machine->a500.custom().drain_serial_tx(out_buf, max_len);
}

int amiga_save_arf_path(const AmigaMachine* machine, const char* path) {
    if (!machine || !path) return 0;
    return machine->a500.save_arf_file(path) ? 1 : 0;
}

int amiga_load_arf_path(AmigaMachine* machine, const char* path) {
    if (!machine || !path) return 0;
    return machine->a500.load_arf_file(path) ? 1 : 0;
}

int amiga_get_model(const AmigaMachine* machine) {
    return machine ? static_cast<int>(machine->a500.model()) : 0;
}

int amiga_get_a500_chip_ram_512k(const AmigaMachine* machine) {
    return (machine && machine->a500.a500_chip_ram_512k()) ? 1 : 0;
}

int amiga_get_a500_slow_ram_enabled(const AmigaMachine* machine) {
    return (machine && machine->a500.a500_slow_ram_enabled()) ? 1 : 0;
}

int amiga_get_a600_chip_ram_2mb(const AmigaMachine* machine) {
    return (machine && machine->a500.a600_chip_ram_2mb()) ? 1 : 0;
}

uint32_t amiga_get_fast_ram_mb(const AmigaMachine* machine) {
    return machine ? machine->a500.bus().fast_ram_mb() : 0;
}

int amiga_get_floppy_enabled(const AmigaMachine* machine, int unit) {
    if (!machine || unit < 0 || unit >= 4) return 0;
    return machine->a500.floppy(static_cast<size_t>(unit)).enabled() ? 1 : 0;
}

int amiga_get_floppy_write_protect(const AmigaMachine* machine, int unit) {
    if (!machine || unit < 0 || unit >= 4) return 0;
    return machine->a500.floppy(static_cast<size_t>(unit)).write_protected() ? 1 : 0;
}

const char* amiga_get_floppy_path(const AmigaMachine* machine, int unit) {
    if (!machine || unit < 0 || unit >= 4) return "";
    return machine->a500.floppy(static_cast<size_t>(unit)).disk_path().c_str();
}

uint8_t amiga_peek_ram8(const AmigaMachine* machine, uint32_t addr) {
    if (!machine) return 0xFFu;
    const auto& bus = machine->a500.bus();
    const auto& chip = bus.chip_ram_vec();
    if (addr < chip.size()) {
        return chip[addr];
    }
    const auto& slow = bus.slow_ram_vec();
    if (!slow.empty() && addr >= 0xC00000u && addr < 0xC00000u + slow.size()) {
        return slow[addr - 0xC00000u];
    }
    const auto cfg = bus.capture_config_state();
    const auto& fast = bus.fast_ram_vec();
    if (cfg.fast_ram_configured && !fast.empty() && addr >= cfg.fast_ram_base && addr < cfg.fast_ram_base + fast.size()) {
        return fast[addr - cfg.fast_ram_base];
    }
    const auto& mb_fast = bus.mb_fast_ram_vec();
    if (!mb_fast.empty() && addr >= 0x07000000u && addr < 0x07000000u + mb_fast.size()) {
        return mb_fast[addr - 0x07000000u];
    }
    const auto& rom = bus.rom_vec();
    if (!rom.empty() && addr >= 0xF80000u && addr <= 0xFFFFFFu) {
        return rom[(addr - 0xF80000u) % rom.size()];
    }
    return 0xFFu;
}

void amiga_poke_ram8(AmigaMachine* machine, uint32_t addr, uint8_t val) {
    if (!machine) return;
    auto& bus = machine->a500.bus();
    auto& chip = bus.chip_ram_vec_mut();
    if (addr < chip.size()) {
        chip[addr] = val;
        return;
    }
    auto& slow = bus.slow_ram_vec_mut();
    if (!slow.empty() && addr >= 0xC00000u && addr < 0xC00000u + slow.size()) {
        slow[addr - 0xC00000u] = val;
        return;
    }
    const auto cfg = bus.capture_config_state();
    auto& fast = bus.fast_ram_vec_mut();
    if (cfg.fast_ram_configured && !fast.empty() && addr >= cfg.fast_ram_base && addr < cfg.fast_ram_base + fast.size()) {
        fast[addr - cfg.fast_ram_base] = val;
        return;
    }
    auto& mb_fast = bus.mb_fast_ram_vec_mut();
    if (!mb_fast.empty() && addr >= 0x07000000u && addr < 0x07000000u + mb_fast.size()) {
        mb_fast[addr - 0x07000000u] = val;
        return;
    }
}

uint32_t amiga_get_chip_ram_size(const AmigaMachine* machine) {
    return machine ? static_cast<uint32_t>(machine->a500.bus().chip_ram_vec().size()) : 0;
}

uint32_t amiga_get_slow_ram_size(const AmigaMachine* machine) {
    return machine ? static_cast<uint32_t>(machine->a500.bus().slow_ram_vec().size()) : 0;
}

uint32_t amiga_get_fast_ram_base(const AmigaMachine* machine) {
    if (!machine) return 0;
    const auto cfg = machine->a500.bus().capture_config_state();
    return cfg.fast_ram_configured ? cfg.fast_ram_base : 0;
}

uint32_t amiga_get_fast_ram_size(const AmigaMachine* machine) {
    if (!machine) return 0;
    const auto cfg = machine->a500.bus().capture_config_state();
    return cfg.fast_ram_configured ? static_cast<uint32_t>(machine->a500.bus().fast_ram_vec().size()) : 0;
}

uint32_t amiga_get_mb_fast_ram_size(const AmigaMachine* machine) {
    return machine ? static_cast<uint32_t>(machine->a500.bus().mb_fast_ram_vec().size()) : 0;
}

uint32_t amiga_get_d_reg(const AmigaMachine* machine, int reg) {
    if (!machine || reg < 0 || reg >= 8) return 0;
    return machine->a500.cpu().d(static_cast<unsigned>(reg));
}

void amiga_set_d_reg(AmigaMachine* machine, int reg, uint32_t val) {
    if (machine && reg >= 0 && reg < 8) {
        machine->a500.cpu().set_d(static_cast<unsigned>(reg), val);
    }
}

uint32_t amiga_get_a_reg(const AmigaMachine* machine, int reg) {
    if (!machine || reg < 0 || reg >= 8) return 0;
    return machine->a500.cpu().a(static_cast<unsigned>(reg));
}

void amiga_set_a_reg(AmigaMachine* machine, int reg, uint32_t val) {
    if (machine && reg >= 0 && reg < 8) {
        machine->a500.cpu().set_a(static_cast<unsigned>(reg), val);
    }
}

uint16_t amiga_get_sr(const AmigaMachine* machine) {
    return machine ? machine->a500.cpu().sr() : 0;
}

void amiga_set_pc(AmigaMachine* machine, uint32_t val) {
    if (machine) {
        machine->a500.cpu().set_pc(val);
    }
}

int amiga_identify_kickstart_path(const char* path, AmigaKickstartInfo* out_info) {
    if (!path || !out_info) return 0;
    std::memset(out_info, 0, sizeof(*out_info));
    out_info->model = -1;
    const auto info = amiga::identify_kickstart_file(path);
    out_info->valid = info.valid ? 1 : 0;
    out_info->encrypted = info.encrypted ? 1 : 0;
    out_info->model = info.model;
    out_info->version = info.version;
    out_info->revision = info.revision;
    out_info->crc32 = info.crc32;
    out_info->size_bytes = info.size_bytes;
    out_info->priority = info.priority;
    if (!info.label.empty()) {
        std::snprintf(out_info->label, sizeof(out_info->label), "%s", info.label.c_str());
    }
    if (!info.error.empty()) {
        std::snprintf(out_info->error, sizeof(out_info->error), "%s", info.error.c_str());
    }
    return info.valid ? 1 : 0;
}

int amiga_export_plain_kickstart(const char* src_path, const char* dst_path) {
    if (!src_path || !dst_path) return 0;
    std::vector<uint8_t> rom;
    if (!amiga::load_kickstart_file(src_path, rom)) return 0;
    std::ofstream f(dst_path, std::ios::binary | std::ios::trunc);
    if (!f) return 0;
    f.write(reinterpret_cast<const char*>(rom.data()), static_cast<std::streamsize>(rom.size()));
    return static_cast<bool>(f) ? 1 : 0;
}

void amiga_set_pcmcia_nic_inserted(AmigaMachine* machine, int inserted) {
    if (machine) {
        machine->a500.set_pcmcia_nic_inserted(inserted != 0);
    }
}

int amiga_get_pcmcia_nic_inserted(const AmigaMachine* machine) {
    return (machine && machine->a500.pcmcia_nic_inserted()) ? 1 : 0;
}

void amiga_set_a2065_inserted(AmigaMachine* machine, int inserted) {
    if (machine) {
        machine->a500.set_a2065_inserted(inserted != 0);
    }
}

int amiga_get_a2065_inserted(const AmigaMachine* machine) {
    return (machine && machine->a500.a2065_inserted()) ? 1 : 0;
}

void amiga_set_toccata_enabled(AmigaMachine* machine, int enabled) {
    if (machine) {
        machine->a500.set_toccata_enabled(enabled != 0);
    }
}

int amiga_get_toccata_enabled(const AmigaMachine* machine) {
    return (machine && machine->a500.toccata_enabled()) ? 1 : 0;
}

void amiga_set_cd32_fmv_enabled(AmigaMachine* machine, int enabled) {
    if (machine) {
        machine->a500.set_cd32_fmv_enabled(enabled != 0);
    }
}

int amiga_get_cd32_fmv_enabled(const AmigaMachine* machine) {
    return (machine && machine->a500.cd32_fmv_enabled()) ? 1 : 0;
}

int amiga_load_cd32_fmv_rom_path(AmigaMachine* machine, const char* path) {
    if (!machine || !path || !*path) return 0;
    std::vector<uint8_t> data;
    std::string err;
    if (!amiga::load_kickstart_file(path, data, &err)) return 0;
    return machine->a500.load_cd32_fmv_rom(data.data(), data.size()) ? 1 : 0;
}

int amiga_format_amiga_media(const char* path, int mode, const char* volume_name) {
    if (!path || !*path) return 0;
    const auto fmt = static_cast<amiga::AmigaFormatMode>(mode);
    const std::string vol = (volume_name && *volume_name) ? volume_name : "AmigaSD";
    return amiga::format_amiga_media(path, fmt, vol) ? 1 : 0;
}

size_t amiga_consume_midi_tx(AmigaMachine* machine, uint8_t* dst, size_t max_len) {
    return machine ? machine->a500.custom().consume_midi_tx(dst, max_len) : 0;
}

void amiga_push_midi_rx(AmigaMachine* machine, uint8_t byte) {
    if (machine) {
        machine->a500.custom().push_midi_rx(byte);
    }
}
