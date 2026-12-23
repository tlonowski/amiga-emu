#pragma once

#include <cstdint>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace amiga {

struct CdTrack {
    uint8_t number = 1;
    bool is_audio = false;
    uint32_t sector_size = 2048;
    uint32_t data_offset = 0;       // Byte offset of 2048-byte user data inside raw sector (e.g. 16 for MODE1/2352)
    uint32_t start_lba = 0;         // Disc-wide LBA (0-based, relative to track 1 index 01)
    uint32_t length_sectors = 0;
    uint64_t file_byte_offset = 0;  // Byte offset in backing file where start_lba begins
    std::string file_path;
};

/// ATAPI / MMC-2 CD-ROM drive (IDE Slave / Unit 1) supporting .iso, .cue+.bin (with CDDA), and /dev/rdisk* raw devices.
class AtapiCdrom {
public:
    ~AtapiCdrom();

    bool attach_disc(const std::string& path);
    void detach();
    bool attached() const { return !tracks_.empty(); }
    bool media_changed() const { return media_changed_; }
    const std::string& disc_path() const { return disc_path_; }

    void reset();

    /// Executes a 12-byte ATAPI packet command. Returns true on GOOD status, false on CHECK CONDITION.
    bool execute_cdb(const uint8_t* cdb, std::vector<uint8_t>& out_data);

    /// Mixes CDDA audio (44.1 kHz stereo PCM resampled to target_rate, default 48 kHz) into interleaved stereo float buffer.
    void mix_cdda_audio(float* out_stereo, size_t frames, uint32_t target_rate = 48000);

    bool is_playing_audio() const;
    uint32_t current_lba() const;
    const CdTrack* track_for_lba(uint32_t lba) const { return find_track(lba); }
    bool active() const { return activity_frames_ > 0; }
    void tick_frame() { if (activity_frames_ > 0) --activity_frames_; }
    uint8_t sense_key() const { return sense_key_; }
    uint8_t asc() const { return asc_; }
    uint8_t ascq() const { return ascq_; }
    uint32_t total_sectors() const { return total_sectors_; }
    const std::vector<CdTrack>& tracks() const { return tracks_; }

private:
    bool parse_cue(const std::string& cue_path);
    bool open_raw_device(const std::string& dev_path);
    bool read_user_sector(uint32_t lba, uint8_t* dst2048);
    bool read_raw_sector(uint32_t lba, uint8_t* dst2352);
    const CdTrack* find_track(uint32_t lba) const;
    void set_sense(uint8_t key, uint8_t asc, uint8_t ascq = 0);
    void clear_sense();

    std::string disc_path_;
    std::vector<CdTrack> tracks_;
    uint32_t total_sectors_ = 0;

    int raw_fd_ = -1;
    uint32_t raw_block_size_ = 2048;

    uint8_t sense_key_ = 0;
    uint8_t asc_ = 0;
    uint8_t ascq_ = 0;
    bool media_changed_ = false;

    mutable std::mutex audio_mutex_;
    bool cdda_playing_ = false;
    bool cdda_paused_ = false;
    uint32_t cdda_cur_lba_ = 0;
    uint32_t cdda_end_lba_ = 0;
    double cdda_sample_pos_ = 0.0;
    uint32_t cdda_cached_lba_ = 0xFFFFFFFFu;
    uint8_t cdda_sector_buf_[2352]{};
    std::ifstream cdda_file_;
    std::string cdda_file_path_;
    uint8_t activity_frames_ = 0;
    uint32_t last_lba_ = 0;
};

}  // namespace amiga
