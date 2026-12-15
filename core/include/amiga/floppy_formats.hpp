#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace amiga {

/// Returns true if the buffer begins with a gzip magic header (0x1F 0x8B).
bool is_adz_data(const uint8_t* data, size_t size);

/// Returns true if the buffer begins with the "DMS!" magic header.
bool is_dms_data(const uint8_t* data, size_t size);

/// Returns true if the buffer begins with the "CAPS" magic header (.ipf).
bool is_ipf_data(const uint8_t* data, size_t size);

/// Decoded MFM track from a CAPS/SPS .ipf image.
struct IpfTrack {
    uint8_t track = 0;
    uint8_t side = 0;
    uint32_t track_bits = 0;
    std::vector<uint16_t> mfm_words;
    std::vector<uint8_t> byte_cycles;
    std::vector<uint8_t> raw_bits;  // Populated when track_bits % 16 != 0 for bit-exact wrap
};

/// Decompresses a gzipped .adz floppy image into a raw 901,120-byte ADF buffer.
bool decode_adz(const uint8_t* data, size_t size, std::vector<uint8_t>& out_adf);

/// Decompresses a Disk Masher System (.dms) image into a raw 901,120-byte ADF buffer.
bool decode_dms(const uint8_t* data, size_t size, std::vector<uint8_t>& out_adf);

/// Decodes a CAPS/SPS .ipf floppy image into per-track MFM word streams and byte timings.
bool decode_ipf(const uint8_t* data, size_t size, std::vector<IpfTrack>& out_tracks);

}  // namespace amiga
