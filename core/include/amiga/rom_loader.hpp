#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace amiga {

struct KickstartInfo {
    bool valid = false;
    bool encrypted = false;
    int32_t model = -1;       // 0=A500, 1=A600, 2=A1200, 3=A4000, -1=unknown
    uint16_t version = 0;     // Kickstart major version (e.g. 34, 37, 40, 45, 47)
    uint16_t revision = 0;    // Kickstart revision (e.g. 5, 63, 68, 106, 350)
    uint32_t crc32 = 0;
    uint32_t size_bytes = 0;
    int32_t priority = 0;     // Selection priority when multiple ROMs match a model
    std::string label;        // Human-readable label, e.g. "KS 3.1 (40.68) • A1200"
    std::string error;        // Diagnostic message when valid == false
};

/// Loads a Kickstart ROM file, transparently decrypting Amiga Forever AMIROMTYPE1 files using rom.key.
bool load_kickstart_file(const std::string& rom_path, std::vector<uint8_t>& out_rom, std::string* out_error = nullptr);

/// Identifies a Kickstart ROM file by content (CRC32, header version/revision, size, and filename hints).
KickstartInfo identify_kickstart_file(const std::string& rom_path);

}  // namespace amiga
