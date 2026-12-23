#include "amiga/atapi_cdrom.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fcntl.h>
#include <sstream>
#include <unistd.h>

#ifdef __APPLE__
#include <TargetConditionals.h>
#if TARGET_OS_OSX
#include <sys/disk.h>
#include <sys/ioctl.h>
#endif
#endif

namespace amiga {

namespace {

inline uint16_t be16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

inline uint32_t be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

inline void put_be16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v >> 8);
    p[1] = static_cast<uint8_t>(v & 0xFFu);
}

inline void put_be32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v >> 24);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[3] = static_cast<uint8_t>(v & 0xFFu);
}

void lba_to_msf(uint32_t lba, uint8_t& m, uint8_t& s, uint8_t& f) {
    const uint32_t total = lba + 150u;  // 2-second lead-in offset
    m = static_cast<uint8_t>(total / (75u * 60u));
    s = static_cast<uint8_t>((total / 75u) % 60u);
    f = static_cast<uint8_t>(total % 75u);
}

uint32_t msf_to_lba(uint8_t m, uint8_t s, uint8_t f) {
    const uint32_t total = (static_cast<uint32_t>(m) * 60u + s) * 75u + f;
    return (total >= 150u) ? (total - 150u) : 0u;
}

bool parse_cue_msf(const std::string& token, uint32_t& out_frames) {
    unsigned int m = 0, s = 0, f = 0;
    char c1 = 0, c2 = 0;
    std::istringstream iss(token);
    if (!(iss >> m >> c1 >> s >> c2 >> f) || c1 != ':' || c2 != ':') {
        return false;
    }
    out_frames = (m * 60u + s) * 75u + f;
    return true;
}

std::string to_lower_ascii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

bool ends_with_ci(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    return to_lower_ascii(s.substr(s.size() - suffix.size())) == to_lower_ascii(suffix);
}

uint64_t file_size_bytes(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) return 0;
    const std::streamoff sz = f.tellg();
    return (sz > 0) ? static_cast<uint64_t>(sz) : 0u;
}

}  // namespace

AtapiCdrom::~AtapiCdrom() {
    detach();
}

void AtapiCdrom::set_sense(uint8_t key, uint8_t asc, uint8_t ascq) {
    sense_key_ = key & 0x0Fu;
    asc_ = asc;
    ascq_ = ascq;
}

void AtapiCdrom::clear_sense() {
    sense_key_ = 0;
    asc_ = 0;
    ascq_ = 0;
}

void AtapiCdrom::reset() {
    std::lock_guard<std::mutex> lock(audio_mutex_);
    cdda_playing_ = false;
    cdda_paused_ = false;
    cdda_cur_lba_ = 0;
    cdda_end_lba_ = 0;
    cdda_sample_pos_ = 0.0;
    cdda_cached_lba_ = 0xFFFFFFFFu;
    clear_sense();
}

void AtapiCdrom::detach() {
    {
        std::lock_guard<std::mutex> lock(audio_mutex_);
        cdda_playing_ = false;
        cdda_paused_ = false;
        cdda_cached_lba_ = 0xFFFFFFFFu;
        if (cdda_file_.is_open()) {
            cdda_file_.close();
        }
        cdda_file_path_.clear();
    }
    if (raw_fd_ >= 0) {
        ::close(raw_fd_);
        raw_fd_ = -1;
    }
    tracks_.clear();
    disc_path_.clear();
    total_sectors_ = 0;
    media_changed_ = false;
    clear_sense();
}

bool AtapiCdrom::attach_disc(const std::string& path) {
    detach();
    if (path.empty()) return false;

    if (path.rfind("/dev/", 0) == 0) {
        if (!open_raw_device(path)) return false;
        disc_path_ = path;
        media_changed_ = true;
        return true;
    }

    if (ends_with_ci(path, ".cue")) {
        if (!parse_cue(path)) return false;
        disc_path_ = path;
        media_changed_ = true;
        return true;
    }

    // Standard .iso / single-track data image (2048 bytes/sector)
    const uint64_t sz = file_size_bytes(path);
    if (sz < 2048u) return false;

    CdTrack t;
    t.number = 1;
    t.is_audio = false;
    t.sector_size = 2048;
    t.data_offset = 0;
    t.start_lba = 0;
    t.length_sectors = static_cast<uint32_t>(sz / 2048ull);
    t.file_byte_offset = 0;
    t.file_path = path;
    tracks_.push_back(std::move(t));
    total_sectors_ = tracks_.front().length_sectors;
    disc_path_ = path;
    media_changed_ = true;
    return true;
}

bool AtapiCdrom::open_raw_device(const std::string& dev_path) {
    const int fd = ::open(dev_path.c_str(), O_RDONLY);
    if (fd < 0) return false;

    uint32_t blk_size = 2048;
    uint64_t blk_count = 0;

#if defined(__APPLE__) && TARGET_OS_OSX
    if (::ioctl(fd, DKIOCGETBLOCKSIZE, &blk_size) < 0 || blk_size == 0) {
        blk_size = 2048;
    }
    if (::ioctl(fd, DKIOCGETBLOCKCOUNT, &blk_count) < 0 || blk_count == 0) {
        ::close(fd);
        return false;
    }
#else
    ::close(fd);
    return false;
#endif

    raw_fd_ = fd;
    raw_block_size_ = blk_size;

    CdTrack t;
    t.number = 1;
    t.is_audio = (blk_size == 2352);
    t.sector_size = blk_size;
    t.data_offset = (blk_size == 2352) ? 16u : 0u;
    t.start_lba = 0;
    t.length_sectors = static_cast<uint32_t>(std::min<uint64_t>(blk_count, 0xFFFFFFFFull));
    t.file_byte_offset = 0;
    t.file_path = dev_path;
    tracks_.push_back(std::move(t));
    total_sectors_ = tracks_.front().length_sectors;
    return true;
}

bool AtapiCdrom::parse_cue(const std::string& cue_path) {
    std::ifstream in(cue_path);
    if (!in.is_open()) return false;

    std::string dir;
    const size_t slash = cue_path.find_last_of('/');
    if (slash != std::string::npos) {
        dir = cue_path.substr(0, slash + 1);
    }

    struct RawCueTrack {
        uint8_t number = 1;
        bool is_audio = false;
        uint32_t sector_size = 2048;
        uint32_t data_offset = 0;
        uint32_t index00_frames = 0;
        bool has_index00 = false;
        uint32_t index01_frames = 0;
        uint32_t pregap_frames = 0;
        std::string file_path;
    };

    std::vector<RawCueTrack> parsed;
    std::string current_file;
    RawCueTrack cur_track;
    bool in_track = false;

    std::string line;
    while (std::getline(in, line)) {
        // Trim leading whitespace
        size_t pos = 0;
        while (pos < line.size() && std::isspace(static_cast<unsigned char>(line[pos]))) ++pos;
        if (pos >= line.size()) continue;
        std::string trimmed = line.substr(pos);

        std::istringstream iss(trimmed);
        std::string cmd;
        iss >> cmd;
        const std::string cmd_l = to_lower_ascii(cmd);

        if (cmd_l == "file") {
            if (in_track) {
                parsed.push_back(cur_track);
                in_track = false;
            }
            std::string fname;
            size_t q1 = trimmed.find('"');
            size_t q2 = (q1 != std::string::npos) ? trimmed.find('"', q1 + 1) : std::string::npos;
            if (q1 != std::string::npos && q2 != std::string::npos) {
                fname = trimmed.substr(q1 + 1, q2 - q1 - 1);
            } else {
                iss >> fname;
            }
            if (!fname.empty() && fname[0] != '/') {
                current_file = dir + fname;
            } else {
                current_file = fname;
            }
        } else if (cmd_l == "track") {
            if (in_track) {
                parsed.push_back(cur_track);
            }
            int num = 1;
            std::string mode;
            iss >> num >> mode;
            const std::string mode_l = to_lower_ascii(mode);
            cur_track = RawCueTrack{};
            cur_track.number = static_cast<uint8_t>(std::clamp(num, 1, 99));
            cur_track.file_path = current_file;
            if (mode_l == "audio") {
                cur_track.is_audio = true;
                cur_track.sector_size = 2352;
                cur_track.data_offset = 0;
            } else if (mode_l == "mode1/2352") {
                cur_track.is_audio = false;
                cur_track.sector_size = 2352;
                cur_track.data_offset = 16;
            } else if (mode_l == "mode2/2352") {
                cur_track.is_audio = false;
                cur_track.sector_size = 2352;
                cur_track.data_offset = 24;
            } else if (mode_l == "mode1/2048" || mode_l == "mode2/2048") {
                cur_track.is_audio = false;
                cur_track.sector_size = 2048;
                cur_track.data_offset = 0;
            } else {
                cur_track.is_audio = false;
                cur_track.sector_size = 2048;
                cur_track.data_offset = 0;
            }
            in_track = true;
        } else if (cmd_l == "index" && in_track) {
            int idx_num = 0;
            std::string msf_str;
            iss >> idx_num >> msf_str;
            uint32_t frames = 0;
            if (idx_num == 0 && parse_cue_msf(msf_str, frames)) {
                cur_track.index00_frames = frames;
                cur_track.has_index00 = true;
            } else if (idx_num == 1 && parse_cue_msf(msf_str, frames)) {
                cur_track.index01_frames = frames;
            }
        } else if (cmd_l == "pregap" && in_track) {
            // PREGAP inserts virtual silence not present in the backing BIN/WAV file.
            std::string msf_str;
            iss >> msf_str;
            uint32_t frames = 0;
            if (parse_cue_msf(msf_str, frames)) {
                cur_track.pregap_frames += frames;
            }
        }
    }
    if (in_track) {
        parsed.push_back(cur_track);
    }

    if (parsed.empty()) return false;

    uint32_t disc_lba = 0;
    for (size_t i = 0; i < parsed.size(); ++i) {
        const auto& rt = parsed[i];
        const uint64_t fsize = file_size_bytes(rt.file_path);
        if (fsize < rt.sector_size) return false;

        const bool same_next_file = (i + 1 < parsed.size() && parsed[i + 1].file_path == rt.file_path);
        const uint64_t start_byte = static_cast<uint64_t>(rt.index01_frames) * rt.sector_size;
        uint32_t len_sectors = 0;
        if (same_next_file) {
            const uint32_t next_frames = parsed[i + 1].has_index00 ? parsed[i + 1].index00_frames : parsed[i + 1].index01_frames;
            len_sectors = (next_frames > rt.index01_frames) ? (next_frames - rt.index01_frames) : 0u;
        } else {
            if (fsize > start_byte) {
                len_sectors = static_cast<uint32_t>((fsize - start_byte) / rt.sector_size);
            }
        }

        disc_lba += rt.pregap_frames;
        CdTrack ct;
        ct.number = rt.number;
        ct.is_audio = rt.is_audio;
        ct.sector_size = rt.sector_size;
        ct.data_offset = rt.data_offset;
        ct.start_lba = disc_lba;
        ct.length_sectors = len_sectors;
        ct.file_byte_offset = start_byte;
        ct.file_path = rt.file_path;
        tracks_.push_back(std::move(ct));
        disc_lba += len_sectors;
    }

    total_sectors_ = disc_lba;
    return total_sectors_ > 0;
}

const CdTrack* AtapiCdrom::find_track(uint32_t lba) const {
    for (const auto& t : tracks_) {
        if (lba >= t.start_lba && lba < t.start_lba + t.length_sectors) {
            return &t;
        }
    }
    return nullptr;
}

bool AtapiCdrom::read_user_sector(uint32_t lba, uint8_t* dst2048) {
    const CdTrack* t = find_track(lba);
    if (!t || t->is_audio) return false;
    activity_frames_ = 8;
    last_lba_ = lba;

    const uint64_t rel_sec = lba - t->start_lba;
    if (raw_fd_ >= 0) {
        if (raw_block_size_ == 2048u) {
            const off_t off = static_cast<off_t>(rel_sec * 2048ull);
            const ssize_t n = ::pread(raw_fd_, dst2048, 2048, off);
            return n == 2048;
        }
        if (raw_block_size_ < 2048u) {
            return false;
        }
        std::vector<uint8_t> tmp(raw_block_size_);
        const off_t off = static_cast<off_t>(rel_sec * raw_block_size_);
        const ssize_t n = ::pread(raw_fd_, tmp.data(), raw_block_size_, off);
        if (n != static_cast<ssize_t>(raw_block_size_)) return false;
        const size_t copy_off = std::min<size_t>(t->data_offset, raw_block_size_ - 2048u);
        std::memcpy(dst2048, tmp.data() + copy_off, 2048);
        return true;
    }

    std::ifstream f(t->file_path, std::ios::binary);
    if (!f.is_open()) return false;
    const uint64_t byte_off = t->file_byte_offset + rel_sec * t->sector_size + t->data_offset;
    f.seekg(static_cast<std::streamoff>(byte_off), std::ios::beg);
    f.read(reinterpret_cast<char*>(dst2048), 2048);
    return static_cast<bool>(f);
}

bool AtapiCdrom::read_raw_sector(uint32_t lba, uint8_t* dst2352) {
    const CdTrack* t = find_track(lba);
    if (!t) return false;
    activity_frames_ = 8;
    last_lba_ = lba;

    const uint64_t rel_sec = lba - t->start_lba;
    if (t->sector_size == 2352u) {
        if (raw_fd_ >= 0) {
            const off_t off = static_cast<off_t>(rel_sec * 2352ull);
            return ::pread(raw_fd_, dst2352, 2352, off) == 2352;
        }
        std::ifstream f(t->file_path, std::ios::binary);
        if (!f.is_open()) return false;
        const uint64_t byte_off = t->file_byte_offset + rel_sec * 2352ull;
        f.seekg(static_cast<std::streamoff>(byte_off), std::ios::beg);
        f.read(reinterpret_cast<char*>(dst2352), 2352);
        return static_cast<bool>(f);
    }

    // Synthesize 2352-byte MODE1 raw sector from 2048-byte user sector
    std::memset(dst2352, 0, 2352);
    dst2352[0] = 0x00;
    std::memset(dst2352 + 1, 0xFF, 10);
    dst2352[11] = 0x00;
    uint8_t m = 0, s = 0, f = 0;
    lba_to_msf(lba, m, s, f);
    auto bcd = [](uint8_t v) -> uint8_t { return static_cast<uint8_t>(((v / 10u) << 4) | (v % 10u)); };
    dst2352[12] = bcd(m);
    dst2352[13] = bcd(s);
    dst2352[14] = bcd(f);
    dst2352[15] = 0x01;  // Mode 1
    return read_user_sector(lba, dst2352 + 16);
}

bool AtapiCdrom::is_playing_audio() const {
    std::lock_guard<std::mutex> lock(audio_mutex_);
    return cdda_playing_ && !cdda_paused_;
}

uint32_t AtapiCdrom::current_lba() const {
    std::lock_guard<std::mutex> lock(audio_mutex_);
    return (cdda_playing_ || cdda_paused_) ? cdda_cur_lba_ : last_lba_;
}

void AtapiCdrom::mix_cdda_audio(float* out_stereo, size_t frames, uint32_t target_rate) {
    if (!out_stereo || frames == 0 || target_rate == 0) return;

    std::unique_lock<std::mutex> lock(audio_mutex_, std::try_to_lock);
    if (!lock.owns_lock() || !cdda_playing_ || cdda_paused_) return;

    const double step = 44100.0 / static_cast<double>(target_rate);
    constexpr float kGain = 0.65f / 32768.0f;

    for (size_t i = 0; i < frames; ++i) {
        if (cdda_cur_lba_ >= cdda_end_lba_) {
            cdda_playing_ = false;
            break;
        }

        const uint32_t sample_idx = static_cast<uint32_t>(cdda_sample_pos_);
        if (sample_idx >= 588u) {
            cdda_cur_lba_ += sample_idx / 588u;
            cdda_sample_pos_ -= static_cast<double>((sample_idx / 588u) * 588u);
            if (cdda_cur_lba_ >= cdda_end_lba_) {
                cdda_playing_ = false;
                break;
            }
        }

        if (cdda_cached_lba_ != cdda_cur_lba_) {
            const CdTrack* t = find_track(cdda_cur_lba_);
            if (!t || !t->is_audio) {
                std::memset(cdda_sector_buf_, 0, sizeof(cdda_sector_buf_));
                cdda_cached_lba_ = cdda_cur_lba_;
            } else if (raw_fd_ >= 0 && raw_block_size_ == 2352u) {
                const uint64_t rel = cdda_cur_lba_ - t->start_lba;
                if (::pread(raw_fd_, cdda_sector_buf_, 2352, static_cast<off_t>(rel * 2352ull)) != 2352) {
                    std::memset(cdda_sector_buf_, 0, sizeof(cdda_sector_buf_));
                }
                cdda_cached_lba_ = cdda_cur_lba_;
            } else {
                if (cdda_file_path_ != t->file_path) {
                    cdda_file_.close();
                    cdda_file_.open(t->file_path, std::ios::binary);
                    cdda_file_path_ = t->file_path;
                }
                if (cdda_file_.is_open()) {
                    const uint64_t byte_off = t->file_byte_offset + static_cast<uint64_t>(cdda_cur_lba_ - t->start_lba) * 2352ull;
                    cdda_file_.clear();
                    cdda_file_.seekg(static_cast<std::streamoff>(byte_off), std::ios::beg);
                    if (!cdda_file_.read(reinterpret_cast<char*>(cdda_sector_buf_), 2352)) {
                        std::memset(cdda_sector_buf_, 0, sizeof(cdda_sector_buf_));
                    }
                } else {
                    std::memset(cdda_sector_buf_, 0, sizeof(cdda_sector_buf_));
                }
                cdda_cached_lba_ = cdda_cur_lba_;
            }
        }

        const uint32_t s_idx = std::min<uint32_t>(static_cast<uint32_t>(cdda_sample_pos_), 587u);
        const size_t off = static_cast<size_t>(s_idx) * 4u;
        const int16_t l16 = static_cast<int16_t>(
            static_cast<uint16_t>(cdda_sector_buf_[off]) |
            (static_cast<uint16_t>(cdda_sector_buf_[off + 1u]) << 8));
        const int16_t r16 = static_cast<int16_t>(
            static_cast<uint16_t>(cdda_sector_buf_[off + 2u]) |
            (static_cast<uint16_t>(cdda_sector_buf_[off + 3u]) << 8));

        const float mix_l = out_stereo[i * 2u] + static_cast<float>(l16) * kGain;
        const float mix_r = out_stereo[i * 2u + 1u] + static_cast<float>(r16) * kGain;
        out_stereo[i * 2u] = std::clamp(mix_l, -1.0f, 1.0f);
        out_stereo[i * 2u + 1u] = std::clamp(mix_r, -1.0f, 1.0f);

        cdda_sample_pos_ += step;
    }
}

bool AtapiCdrom::execute_cdb(const uint8_t* cdb, std::vector<uint8_t>& out_data) {
    out_data.clear();
    const uint8_t op = cdb[0];

    // Commands allowed when no disc is loaded
    if (op == 0x12u) {  // INQUIRY
        // SPC allows allocation_length == 0 (no data phase, no error).
        if (cdb[4] == 0u) {
            out_data.clear();
            clear_sense();
            return true;
        }
        const size_t alloc_len = std::max<size_t>(36u, cdb[4]);
        out_data.assign(alloc_len, 0);
        out_data[0] = 0x05u;  // CD/DVD-ROM
        out_data[1] = 0x80u;  // Removable medium
        out_data[2] = 0x00u;
        out_data[3] = 0x21u;  // ATAPI response format
        out_data[4] = 31u;
        std::memcpy(out_data.data() + 8,  "AmigaEmu", 8);
        std::memcpy(out_data.data() + 16, "ATAPI CD-ROM    ", 16);
        std::memcpy(out_data.data() + 32, "1.0 ", 4);
        if (alloc_len > cdb[4]) out_data.resize(cdb[4]);
        clear_sense();
        return true;
    }

    if (op == 0x03u) {  // REQUEST SENSE
        const size_t alloc_len = std::min<size_t>(18u, std::max<size_t>(1u, cdb[4]));
        out_data.assign(18u, 0);
        out_data[0] = 0x70u;
        out_data[2] = sense_key_;
        out_data[7] = 10u;
        out_data[12] = asc_;
        out_data[13] = ascq_;
        out_data.resize(alloc_len);
        clear_sense();
        return true;
    }

    if (!attached()) {
        set_sense(0x02u, 0x3Au, 0x00u);  // NOT READY - MEDIUM NOT PRESENT
        return false;
    }

    if (media_changed_ && op != 0x00u && op != 0x12u && op != 0x03u) {
        media_changed_ = false;
    }

    switch (op) {
        case 0x00u:  // TEST UNIT READY
            if (media_changed_) {
                media_changed_ = false;
                set_sense(0x06u, 0x28u, 0x00u);  // UNIT ATTENTION - MEDIA CHANGED
                return false;
            }
            clear_sense();
            return true;

        case 0x1Bu:  // START STOP UNIT
            if ((cdb[4] & 0x03u) == 0x02u) {  // Eject
                std::lock_guard<std::mutex> lock(audio_mutex_);
                cdda_playing_ = false;
            }
            clear_sense();
            return true;

        case 0x1Eu:  // PREVENT ALLOW MEDIUM REMOVAL
            clear_sense();
            return true;

        case 0x25u: {  // READ CAPACITY
            out_data.assign(8u, 0);
            const uint32_t last_lba = (total_sectors_ > 0u) ? (total_sectors_ - 1u) : 0u;
            put_be32(out_data.data(), last_lba);
            put_be32(out_data.data() + 4, 2048u);
            clear_sense();
            return true;
        }

        case 0x28u:    // READ(10)
        case 0xA8u: {  // READ(12)
            const uint32_t lba = be32(cdb + 2);
            const uint32_t count = (op == 0x28u) ? be16(cdb + 7) : be32(cdb + 6);
            if (count == 0u) {
                clear_sense();
                return true;
            }
            // Promote to 64-bit before adding to prevent LBA + count wraparound.
            if (static_cast<uint64_t>(lba) + count > total_sectors_) {
                set_sense(0x05u, 0x21u, 0x00u);  // ILLEGAL REQUEST - LBA OUT OF RANGE
                return false;
            }
            out_data.resize(static_cast<size_t>(count) * 2048u);
            for (uint32_t i = 0; i < count; ++i) {
                if (!read_user_sector(lba + i, out_data.data() + static_cast<size_t>(i) * 2048u)) {
                    out_data.clear();
                    set_sense(0x03u, 0x11u, 0x00u);  // MEDIUM ERROR
                    return false;
                }
            }
            clear_sense();
            return true;
        }

        case 0xBEu: {  // READ CD
            const uint32_t lba = be32(cdb + 2);
            const uint32_t count = (static_cast<uint32_t>(cdb[6]) << 16) |
                                   (static_cast<uint32_t>(cdb[7]) << 8) |
                                   static_cast<uint32_t>(cdb[8]);
            if (count == 0u) {
                clear_sense();
                return true;
            }
            // Promote to 64-bit before adding to prevent LBA + count wraparound.
            if (static_cast<uint64_t>(lba) + count > total_sectors_) {
                set_sense(0x05u, 0x21u, 0x00u);
                return false;
            }
            const uint8_t flags = cdb[9];
            const bool want_user_only = ((flags & 0xF8u) == 0x10u);
            const size_t sec_bytes = want_user_only ? 2048u : 2352u;
            out_data.resize(static_cast<size_t>(count) * sec_bytes);
            for (uint32_t i = 0; i < count; ++i) {
                uint8_t* dst = out_data.data() + static_cast<size_t>(i) * sec_bytes;
                bool ok = want_user_only ? read_user_sector(lba + i, dst) : read_raw_sector(lba + i, dst);
                if (!ok) {
                    out_data.clear();
                    set_sense(0x03u, 0x11u, 0x00u);
                    return false;
                }
            }
            clear_sense();
            return true;
        }

        case 0x43u: {  // READ TOC / PMA / ATIP
            const bool msf = (cdb[1] & 0x02u) != 0u;
            const uint8_t format = cdb[2] & 0x0Fu;
            const uint8_t start_track = cdb[6];
            const uint16_t alloc_len = be16(cdb + 7);

            std::vector<uint8_t> toc;
            toc.resize(4u, 0);
            const uint8_t first_t = tracks_.front().number;
            const uint8_t last_t = tracks_.back().number;

            if (format == 1u) {  // Multi-session info (single session)
                toc[2] = 1;
                toc[3] = 1;
                uint8_t entry[8]{};
                entry[1] = tracks_.front().is_audio ? 0x10u : 0x14u;
                entry[2] = first_t;
                if (msf) {
                    uint8_t m = 0, s = 0, f = 0;
                    lba_to_msf(tracks_.front().start_lba, m, s, f);
                    entry[5] = m;
                    entry[6] = s;
                    entry[7] = f;
                } else {
                    put_be32(entry + 4, tracks_.front().start_lba);
                }
                toc.insert(toc.end(), entry, entry + 8);
            } else {
                toc[2] = first_t;
                toc[3] = last_t;
                for (const auto& t : tracks_) {
                    if (t.number < start_track && start_track != 0xAAu) continue;
                    uint8_t entry[8]{};
                    entry[1] = t.is_audio ? 0x10u : 0x14u;
                    entry[2] = t.number;
                    if (msf) {
                        uint8_t m = 0, s = 0, f = 0;
                        lba_to_msf(t.start_lba, m, s, f);
                        entry[5] = m;
                        entry[6] = s;
                        entry[7] = f;
                    } else {
                        put_be32(entry + 4, t.start_lba);
                    }
                    toc.insert(toc.end(), entry, entry + 8);
                }
                // Lead-out track (0xAA)
                uint8_t leadout[8]{};
                leadout[1] = tracks_.back().is_audio ? 0x10u : 0x14u;
                leadout[2] = 0xAAu;
                if (msf) {
                    uint8_t m = 0, s = 0, f = 0;
                    lba_to_msf(total_sectors_, m, s, f);
                    leadout[5] = m;
                    leadout[6] = s;
                    leadout[7] = f;
                } else {
                    put_be32(leadout + 4, total_sectors_);
                }
                toc.insert(toc.end(), leadout, leadout + 8);
            }

            put_be16(toc.data(), static_cast<uint16_t>(toc.size() - 2u));
            if (alloc_len > 0u && toc.size() > alloc_len) {
                toc.resize(alloc_len);
            }
            out_data = std::move(toc);
            clear_sense();
            return true;
        }

        case 0x42u: {  // READ SUB-CHANNEL
            const bool msf = (cdb[1] & 0x02u) != 0u;
            const bool subq = (cdb[2] & 0x40u) != 0u;
            const uint16_t alloc_len = be16(cdb + 7);
            out_data.assign(subq ? 16u : 4u, 0);

            std::lock_guard<std::mutex> lock(audio_mutex_);
            uint8_t audio_status = 0x15u;  // No current audio status
            if (cdda_playing_) {
                audio_status = cdda_paused_ ? 0x12u : 0x11u;
            }
            out_data[1] = audio_status;
            if (subq) {
                put_be16(out_data.data() + 2, 12u);
                out_data[4] = 0x01u;  // Current Position
                const CdTrack* t = find_track(cdda_cur_lba_);
                out_data[5] = (t && t->is_audio) ? 0x10u : 0x14u;
                out_data[6] = t ? t->number : 1u;
                out_data[7] = 1u;  // Index 1
                const uint32_t abs_lba = cdda_cur_lba_;
                const uint32_t rel_lba = (t && abs_lba >= t->start_lba) ? (abs_lba - t->start_lba) : 0u;
                if (msf) {
                    uint8_t m = 0, s = 0, f = 0;
                    lba_to_msf(abs_lba, m, s, f);
                    out_data[9] = m; out_data[10] = s; out_data[11] = f;
                    lba_to_msf(rel_lba, m, s, f);
                    out_data[13] = m; out_data[14] = s; out_data[15] = f;
                } else {
                    put_be32(out_data.data() + 8, abs_lba);
                    put_be32(out_data.data() + 12, rel_lba);
                }
            }
            if (alloc_len > 0u && out_data.size() > alloc_len) {
                out_data.resize(alloc_len);
            }
            clear_sense();
            return true;
        }

        case 0x45u: {  // PLAY AUDIO(10)
            const uint32_t lba = be32(cdb + 2);
            const uint16_t len = be16(cdb + 7);
            std::lock_guard<std::mutex> lock(audio_mutex_);
            if (len == 0u) {
                cdda_playing_ = false;
                cdda_paused_ = false;
            } else {
                cdda_cur_lba_ = std::min(lba, total_sectors_);
                const uint64_t end64 = static_cast<uint64_t>(lba) + len;
                cdda_end_lba_ = static_cast<uint32_t>(std::min<uint64_t>(end64, total_sectors_));
                cdda_sample_pos_ = 0.0;
                cdda_cached_lba_ = 0xFFFFFFFFu;
                cdda_playing_ = (cdda_cur_lba_ < cdda_end_lba_);
                cdda_paused_ = false;
            }
            clear_sense();
            return true;
        }

        case 0x47u: {  // PLAY AUDIO MSF
            const uint32_t start_lba = msf_to_lba(cdb[3], cdb[4], cdb[5]);
            const uint32_t end_lba = msf_to_lba(cdb[6], cdb[7], cdb[8]);
            std::lock_guard<std::mutex> lock(audio_mutex_);
            cdda_cur_lba_ = std::min(start_lba, total_sectors_);
            cdda_end_lba_ = std::min(end_lba, total_sectors_);
            cdda_sample_pos_ = 0.0;
            cdda_cached_lba_ = 0xFFFFFFFFu;
            cdda_playing_ = (cdda_cur_lba_ < cdda_end_lba_);
            cdda_paused_ = false;
            clear_sense();
            return true;
        }

        case 0x4Bu: {  // PAUSE / RESUME
            const bool resume = (cdb[8] & 0x01u) != 0u;
            std::lock_guard<std::mutex> lock(audio_mutex_);
            if (cdda_playing_) {
                cdda_paused_ = !resume;
            }
            clear_sense();
            return true;
        }

        case 0x4Eu: {  // STOP PLAY/SCAN
            std::lock_guard<std::mutex> lock(audio_mutex_);
            cdda_playing_ = false;
            cdda_paused_ = false;
            clear_sense();
            return true;
        }

        case 0x1Au:    // MODE SENSE(6)
        case 0x5Au: {  // MODE SENSE(10)
            const bool ms10 = (op == 0x5Au);
            const uint8_t page = cdb[2] & 0x3Fu;
            const uint16_t alloc_len = ms10 ? be16(cdb + 7) : cdb[4];
            std::vector<uint8_t> resp(ms10 ? 8u : 4u, 0);
            if (ms10) {
                resp[2] = 0x05u;  // CD-ROM 120mm data/audio
            } else {
                resp[1] = 0x05u;
            }
            if (page == 0x2Au || page == 0x3Fu) {
                uint8_t p2a[26]{};
                p2a[0] = 0x2Au;
                p2a[1] = 24u;
                p2a[2] = 0x07u;  // CD-R / CD-RW read
                p2a[4] = 0x71u;  // AudioPlay, Composite, MultiSession, Mode2
                p2a[5] = 0x29u;  // CD-DA supported
                p2a[6] = 0x28u;  // Tray, eject
                put_be16(p2a + 8, 4233u);   // ~24x speed
                put_be16(p2a + 10, 256u);
                put_be16(p2a + 12, 128u);   // Buffer KB
                put_be16(p2a + 14, 4233u);
                resp.insert(resp.end(), p2a, p2a + sizeof(p2a));
            }
            if (ms10) {
                put_be16(resp.data(), static_cast<uint16_t>(resp.size() - 2u));
            } else {
                resp[0] = static_cast<uint8_t>(resp.size() - 1u);
            }
            if (alloc_len > 0u && resp.size() > alloc_len) {
                resp.resize(alloc_len);
            }
            out_data = std::move(resp);
            clear_sense();
            return true;
        }

        case 0x51u: {  // READ DISC INFORMATION
            const uint16_t alloc_len = be16(cdb + 7);
            out_data.assign(34u, 0);
            put_be16(out_data.data(), 32u);
            out_data[2] = 0x0Eu;  // Finalized disc
            out_data[3] = tracks_.front().number;
            out_data[4] = 1u;     // Sessions
            out_data[5] = tracks_.front().number;
            out_data[6] = tracks_.back().number;
            if (alloc_len > 0u && out_data.size() > alloc_len) {
                out_data.resize(alloc_len);
            }
            clear_sense();
            return true;
        }

        case 0x52u: {  // READ TRACK INFORMATION
            const uint32_t trk_num = be32(cdb + 2);
            const uint16_t alloc_len = be16(cdb + 7);
            const CdTrack* found = &tracks_.front();
            for (const auto& t : tracks_) {
                if (t.number == trk_num) {
                    found = &t;
                    break;
                }
            }
            out_data.assign(36u, 0);
            put_be16(out_data.data(), 34u);
            out_data[2] = found->number;
            out_data[3] = 1u;  // Session 1
            out_data[5] = found->is_audio ? 0x00u : 0x04u;
            out_data[6] = found->is_audio ? 0x00u : 0x01u;
            put_be32(out_data.data() + 8, found->start_lba);
            put_be32(out_data.data() + 24, found->length_sectors);
            if (alloc_len > 0u && out_data.size() > alloc_len) {
                out_data.resize(alloc_len);
            }
            clear_sense();
            return true;
        }

        default:
            set_sense(0x05u, 0x20u, 0x00u);  // ILLEGAL REQUEST - INVALID COMMAND
            return false;
    }
}

}  // namespace amiga
