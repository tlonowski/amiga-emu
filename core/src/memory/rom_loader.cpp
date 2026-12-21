#include "amiga/rom_loader.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <zlib.h>

namespace amiga {

namespace {

bool read_file_bytes(const std::filesystem::path& path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    const auto sz = f.tellg();
    if (sz <= 0) return false;
    out.resize(static_cast<size_t>(sz));
    f.seekg(0);
    return static_cast<bool>(f.read(reinterpret_cast<char*>(out.data()), sz));
}

struct KnownKickstart {
    uint32_t crc32;
    int32_t model;     // 0=A500, 1=A600, 2=A1200, 3=A4000
    int32_t priority;
    const char* label;
};

constexpr KnownKickstart kKnownKickstarts[] = {
    {0xC4F0F55Fu, 0, 100, "KS 1.3 (34.5) • A500"},
    {0xA6CE1636u, 0,  80, "KS 1.2 (33.180) • A500"},
    {0x9ED783D0u, 0,  70, "KS 1.2 (33.166) • A500"},
    {0xC3BDB240u, 0,  90, "KS 2.04 (37.175) • A500"},
    {0xFC24AE0Du, 1, 100, "KS 3.1 (40.63) • A600"},
    {0x43B0DF7Bu, 1,  90, "KS 2.05 (37.350) • A600"},
    {0x64466C2Au, 1,  85, "KS 2.05 (37.300) • A600"},
    {0x83028FB5u, 1,  80, "KS 2.05 (37.299) • A600"},
    {0x9AB25900u, 1,  70, "KS 3.X (45.66) • A600"},
    {0x1483A091u, 2, 100, "KS 3.1 (40.68) • A1200"},
    {0x6C9B07D2u, 2,  85, "KS 3.0 (39.106) • A1200"},
    {0xD6BAE334u, 3, 100, "KS 3.1 (40.68) • A4000"},
    {0x9E6AC152u, 3,  85, "KS 3.0 (39.106) • A4000"},
    {0x6BCC8E3Du, 3,  75, "KS 3.X (45.66) • A4000"},
    {0x1E62D4A5u, 4, 100, "KS 3.1 (40.60) • CD32"},
};

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

const char* model_short_name(int32_t model) {
    switch (model) {
        case 0: return "A500";
        case 1: return "A600";
        case 2: return "A1200";
        case 3: return "A4000";
        case 4: return "CD32";
        default: return nullptr;
    }
}

}  // namespace

bool load_kickstart_file(const std::string& rom_path, std::vector<uint8_t>& out_rom, std::string* out_error) {
    std::vector<uint8_t> raw;
    if (!read_file_bytes(rom_path, raw)) {
        if (out_error) *out_error = "Cannot read ROM file: " + rom_path;
        return false;
    }

    constexpr char kMagic[] = "AMIROMTYPE1";
    constexpr size_t kMagicLen = 11;
    if (raw.size() > kMagicLen && std::memcmp(raw.data(), kMagic, kMagicLen) == 0) {
        const auto key_path = std::filesystem::path(rom_path).parent_path() / "rom.key";
        std::vector<uint8_t> key;
        if (!read_file_bytes(key_path, key)) {
            if (out_error) *out_error = "Encrypted ROM requires rom.key at: " + key_path.string();
            return false;
        }
        const size_t rom_size = raw.size() - kMagicLen;
        out_rom.resize(rom_size);
        for (size_t i = 0; i < rom_size; ++i) {
            out_rom[i] = raw[kMagicLen + i] ^ key[i % key.size()];
        }
        return true;
    }

    out_rom = std::move(raw);
    return true;
}

KickstartInfo identify_kickstart_file(const std::string& rom_path) {
    KickstartInfo info;
    std::vector<uint8_t> raw;
    if (!read_file_bytes(rom_path, raw)) {
        info.error = "Cannot read ROM file";
        return info;
    }

    constexpr char kMagic[] = "AMIROMTYPE1";
    constexpr size_t kMagicLen = 11;
    std::vector<uint8_t> rom;
    if (raw.size() > kMagicLen && std::memcmp(raw.data(), kMagic, kMagicLen) == 0) {
        info.encrypted = true;
        const auto key_path = std::filesystem::path(rom_path).parent_path() / "rom.key";
        std::vector<uint8_t> key;
        if (!read_file_bytes(key_path, key)) {
            info.error = "Encrypted Amiga Forever ROM requires rom.key in the same folder";
            return info;
        }
        const size_t rom_size = raw.size() - kMagicLen;
        rom.resize(rom_size);
        for (size_t i = 0; i < rom_size; ++i) {
            rom[i] = raw[kMagicLen + i] ^ key[i % key.size()];
        }
    } else {
        rom = std::move(raw);
    }

    if (rom.size() != 262144 && rom.size() != 524288 && rom.size() != 1048576) {
        info.error = "Invalid Kickstart size (expected 256 KB or 512 KB)";
        return info;
    }

    // Standard Amiga Kickstarts start with $1111 (256KB) or $1114/$1116 (512KB) followed by JMP ($4EF9)
    // AROS Kickstarts may use $1111/$1114 or a valid initial SSP/PC vector.
    const uint16_t sig = static_cast<uint16_t>((rom[0] << 8) | rom[1]);
    const uint16_t op  = static_cast<uint16_t>((rom[2] << 8) | rom[3]);
    const bool standard_sig = (sig == 0x1111u || sig == 0x1114u || sig == 0x1116u) && (op == 0x4EF9u || op == 0x4EFAu);
    if (!standard_sig) {
        info.error = "Not a recognized Kickstart ROM header";
        return info;
    }

    info.valid = true;
    info.size_bytes = static_cast<uint32_t>(rom.size());
    info.version = static_cast<uint16_t>((rom[12] << 8) | rom[13]);
    info.revision = static_cast<uint16_t>((rom[14] << 8) | rom[15]);
    info.crc32 = static_cast<uint32_t>(::crc32(0L, rom.data(), static_cast<uInt>(rom.size())));

    for (const auto& known : kKnownKickstarts) {
        if (known.crc32 == info.crc32) {
            info.model = known.model;
            info.priority = known.priority;
            info.label = known.label;
            return info;
        }
    }

    // Fallback heuristic for custom/patched/newer Kickstarts (e.g. 3.1.4, 3.2, AROS)
    const std::string fname = to_lower(std::filesystem::path(rom_path).filename().string());
    if (fname.find("-ext") != std::string::npos) {
        info.error = "Extended ROM (companion to main Kickstart)";
        return info;
    }
    if (fname.find("cd32") != std::string::npos) {
        info.model = 4;
    } else if (fname.find("a4000") != std::string::npos || fname.find("4000") != std::string::npos) {
        info.model = 3;
    } else if (fname.find("a1200") != std::string::npos || fname.find("1200") != std::string::npos) {
        info.model = 2;
    } else if (fname.find("a600") != std::string::npos || fname.find("600") != std::string::npos) {
        info.model = 1;
    } else if (fname.find("a500") != std::string::npos || fname.find("500") != std::string::npos ||
               info.size_bytes == 262144 || info.version <= 34) {
        info.model = 0;
    } else if (info.version == 37) {
        info.model = (info.revision >= 299) ? 1 : 0;
    }
    info.priority = 50;

    char buf[96];
    const char* mname = model_short_name(info.model);
    if (mname) {
        std::snprintf(buf, sizeof(buf), "KS (%u.%u) • %s", info.version, info.revision, mname);
    } else {
        std::snprintf(buf, sizeof(buf), "KS (%u.%u)", info.version, info.revision);
    }
    info.label = buf;
    return info;
}

}  // namespace amiga
