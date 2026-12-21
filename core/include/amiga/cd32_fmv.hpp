#pragma once

#include <array>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

struct plm_buffer_t;
struct plm_video_t;
struct plm_audio_t;

namespace amiga {

/// Commodore Amiga CD32 Full Motion Video (FMV) Zorro II Cartridge:
/// - 256 KB Cartridge ROM (+0x000000..+0x03FFFF, cd32mpeg.device / videocd.library)
/// - Cartridge I/O & IRQ status (+0x040000..+0x04FFFF)
/// - LSI Logic L64111 MPEG-1 Layer I/II Audio Decoder (+0x050000..+0x05FFFF)
/// - C-Cube CL450 MPEG-1 Video Decoder (+0x060000 Data Port, +0x070000 Control/CMEM/DMEM)
/// - 512 KB On-board DRAM (+0x080000..+0x0FFFFF)
class Cd32Fmv {
public:
    Cd32Fmv();
    ~Cd32Fmv();

    Cd32Fmv(const Cd32Fmv&) = delete;
    Cd32Fmv& operator=(const Cd32Fmv&) = delete;

    void set_enabled(bool enabled);
    bool enabled() const { return enabled_; }

    bool load_rom(const uint8_t* data, size_t size);
    void clear_rom();
    bool has_rom() const { return !rom_.empty(); }

    void reset();
    void tick(uint32_t cpu_cycles);
    void tick_frame();

    // Zorro II AutoConfig ($E80000)
    bool autoconfig_active() const {
        return enabled_ && !rom_.empty() && !configured_ && !shut_up_;
    }
    bool configured() const { return configured_; }
    uint32_t base_address() const { return base_addr_; }

    uint8_t read_autoconfig8(uint32_t offset) const;
    void write_autoconfig8(uint32_t offset, uint8_t val);

    bool handles_read(uint32_t addr) const {
        return enabled_ && configured_ && addr >= base_addr_ && addr < base_addr_ + 0x00100000u;
    }
    bool handles_write(uint32_t addr) const {
        return enabled_ && configured_ && addr >= base_addr_ && addr < base_addr_ + 0x00100000u;
    }

    uint8_t read8(uint32_t addr);
    uint16_t read16(uint32_t addr);
    void write8(uint32_t addr, uint8_t val);
    void write16(uint32_t addr, uint16_t val);
    void write32(uint32_t addr, uint32_t val);

    bool irq_pending() const;

    // Genlock video overlay & 48 kHz audio mixing
    bool video_active() const {
        return enabled_ && configured_ && (io_control_ & 0x4000u) != 0u &&
               video_width_ > 0 && video_height_ > 0 && !video_bgra_.empty();
    }
    void composite_scanline(uint32_t* dst, int fb_row, size_t fb_width, size_t fb_height) const;
    void next_stereo_sample(float& out_l, float& out_r);

    // Direct bitstream helpers for diagnostics / unit tests
    void feed_video_bytes(const uint8_t* data, size_t len);
    void feed_audio_bytes(const uint8_t* data, size_t len);
    uint32_t video_width() const { return video_width_; }
    uint32_t video_height() const { return video_height_; }
    uint64_t decoded_video_frames() const { return decoded_video_frames_; }
    uint64_t decoded_audio_frames() const { return decoded_audio_frames_; }

private:
    void init_decoders();
    void destroy_decoders();
    void decode_video_frame();
    void decode_audio_chunks();
    void execute_cl450_command(uint16_t cmd);
    void push_audio_pcm(const float* interleaved, size_t count, uint32_t sample_rate);

    uint16_t read_io16(uint32_t offset);
    void write_io16(uint32_t offset, uint16_t val);
    uint16_t read_l64111_16(uint32_t offset);
    void write_l64111_16(uint32_t offset, uint16_t val);
    uint16_t read_cl450_16(uint32_t offset);
    void write_cl450_16(uint32_t offset, uint16_t val);

    bool enabled_ = false;
    bool configured_ = false;
    bool shut_up_ = false;
    uint32_t base_addr_ = 0;

    std::vector<uint8_t> rom_;
    std::vector<uint8_t> ram_;

    // Cartridge I/O control & status (+0x040000)
    uint16_t io_control_ = 0;

    // LSI L64111 Audio Decoder state (+0x050000)
    std::array<uint16_t, 32> l64111_regs_{};
    bool l64111_irq_ = false;
    uint16_t l64111_int1_ = 0;
    uint16_t l64111_int2_ = 0;
    uint16_t l64111_mask1_ = 0;
    uint16_t l64111_mask2_ = 0;

    // C-Cube CL450 Video Decoder state (+0x060000 / +0x070000)
    std::array<uint16_t, 128> cl450_regs_{};
    std::array<uint16_t, 4096> cl450_cmem_{};
    uint32_t cl450_raddr_ = 0;
    uint16_t cl450_host_ctrl_ = 0;
    uint16_t cl450_intvec_ = 0;
    bool cl450_irq_ = false;
    bool cl450_playing_ = false;
    bool cl450_paused_ = false;
    uint32_t cl450_cycle_accum_ = 0;

    // Video display window (set via CL_SetWindow / CL_SetBorder)
    uint16_t win_x_ = 0;
    uint16_t win_y_ = 0;
    uint16_t win_w_ = 352;
    uint16_t win_h_ = 288;

    // pl_mpeg decoders
    plm_buffer_t* video_buf_ = nullptr;
    plm_video_t* video_dec_ = nullptr;
    plm_buffer_t* audio_buf_ = nullptr;
    plm_audio_t* audio_dec_ = nullptr;

    uint32_t video_width_ = 0;
    uint32_t video_height_ = 0;
    std::vector<uint32_t> video_bgra_;
    uint64_t decoded_video_frames_ = 0;
    uint64_t decoded_audio_frames_ = 0;

    // 48 kHz resampled stereo audio ring buffer
    static constexpr size_t AUDIO_RING_FRAMES = 65536;
    std::mutex audio_mutex_;
    std::vector<float> audio_ring_;
    size_t audio_read_pos_ = 0;
    size_t audio_write_pos_ = 0;
    size_t audio_count_ = 0;
    uint32_t audio_src_rate_ = 44100;
    double audio_phase_ = 0.0;
    float cur_l_ = 0.0f;
    float cur_r_ = 0.0f;
};

}  // namespace amiga
