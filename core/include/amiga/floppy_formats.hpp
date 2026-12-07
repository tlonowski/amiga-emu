#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace amiga {

/// Returns true if the buffer begins with a gzip magic header (0x1F 0x8B).
bool is_adz_data(const uint8_t* data, size_t size);

/// Returns true if the buffer begins with the "DMS!" magic header.
bool is_dms_data(const uint8_t* data, size_t size);

/// Decompresses a gzipped .adz floppy image into a raw 901,120-byte ADF buffer.
bool decode_adz(const uint8_t* data, size_t size, std::vector<uint8_t>& out_adf);

/// Decompresses a Disk Masher System (.dms) image into a raw 901,120-byte ADF buffer.
bool decode_dms(const uint8_t* data, size_t size, std::vector<uint8_t>& out_adf);

}  // namespace amiga
