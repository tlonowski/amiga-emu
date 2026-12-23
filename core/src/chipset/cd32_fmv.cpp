#include "amiga/cd32_fmv.hpp"

#include <algorithm>
#include <cstring>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wsign-conversion"
#pragma clang diagnostic ignored "-Wimplicit-int-conversion"
#pragma clang diagnostic ignored "-Wdouble-promotion"
#pragma clang diagnostic ignored "-Wmissing-field-initializers"
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#endif

#define PL_MPEG_IMPLEMENTATION
#include "third_party/pl_mpeg.h"

#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace amiga {

Cd32Fmv::Cd32Fmv()
    : ram_(512u * 1024u, 0),
      audio_ring_(AUDIO_RING_FRAMES * 2u, 0.0f) {
    init_decoders();
    reset();
}

Cd32Fmv::~Cd32Fmv() {
    destroy_decoders();
}

void Cd32Fmv::init_decoders() {
    destroy_decoders();
    video_buf_ = plm_buffer_create_with_capacity(256u * 1024u);
    if (video_buf_) {
        video_dec_ = plm_video_create_with_buffer(video_buf_, 0);
    }
    audio_buf_ = plm_buffer_create_with_capacity(64u * 1024u);
    if (audio_buf_) {
        audio_dec_ = plm_audio_create_with_buffer(audio_buf_, 0);
    }
}

void Cd32Fmv::destroy_decoders() {
    if (video_dec_) {
        plm_video_destroy(video_dec_);
        video_dec_ = nullptr;
    }
    if (video_buf_) {
        plm_buffer_destroy(video_buf_);
        video_buf_ = nullptr;
    }
    if (audio_dec_) {
        plm_audio_destroy(audio_dec_);
        audio_dec_ = nullptr;
    }
    if (audio_buf_) {
        plm_buffer_destroy(audio_buf_);
        audio_buf_ = nullptr;
    }
}

void Cd32Fmv::set_enabled(bool enabled) {
    if (enabled_ == enabled) return;
    enabled_ = enabled;
    if (!enabled_) {
        reset();
    }
}

bool Cd32Fmv::load_rom(const uint8_t* data, size_t size) {
    if (!data || size == 0) return false;
    rom_.assign(data, data + size);
    if (rom_.size() < 0x40000u) {
        rom_.resize(0x40000u, 0xFFu);
    }
    return true;
}

void Cd32Fmv::clear_rom() {
    rom_.clear();
}

void Cd32Fmv::reset() {
    configured_ = false;
    shut_up_ = false;
    base_addr_ = 0;
    std::fill(ram_.begin(), ram_.end(), 0);
    io_control_ = 0;

    l64111_regs_.fill(0);
    l64111_irq_ = false;
    l64111_int1_ = 0;
    l64111_int2_ = 0;
    l64111_mask1_ = 0;
    l64111_mask2_ = 0;

    cl450_regs_.fill(0);
    cl450_cmem_.fill(0);
    cl450_raddr_ = 0;
    cl450_host_ctrl_ = 0;
    cl450_intvec_ = 0;
    cl450_irq_ = false;
    cl450_playing_ = false;
    cl450_paused_ = false;
    cl450_cycle_accum_ = 0;

    win_x_ = 0;
    win_y_ = 0;
    win_w_ = 352;
    win_h_ = 288;

    video_width_ = 0;
    video_height_ = 0;
    video_bgra_.clear();
    decoded_video_frames_ = 0;
    decoded_audio_frames_ = 0;

    init_decoders();

    std::lock_guard<std::mutex> lk(audio_mutex_);
    audio_read_pos_ = 0;
    audio_write_pos_ = 0;
    audio_count_ = 0;
    audio_src_rate_ = 44100;
    audio_phase_ = 0.0;
    cur_l_ = 0.0f;
    cur_r_ = 0.0f;
}

uint8_t Cd32Fmv::read_autoconfig8(uint32_t offset) const {
    if (!autoconfig_active()) return 0xFFu;
    const uint32_t off = offset & 0xFFu;
    auto nibble = [&](uint8_t byte_val, bool high, bool invert) -> uint8_t {
        uint8_t n = high ? static_cast<uint8_t>((byte_val >> 4) & 0x0Fu)
                         : static_cast<uint8_t>(byte_val & 0x0Fu);
        if (invert) n = static_cast<uint8_t>((~n) & 0x0Fu);
        return static_cast<uint8_t>((n << 4) | 0x0Fu);
    };

    switch (off) {
        case 0x00: return nibble(0xD5u, true, false);   // Zorro II + DIAGVALID + 1 MB (0x05)
        case 0x02: return nibble(0xD5u, false, false);
        case 0x04: return nibble(0x6Au, true, true);    // Product 106 (0x6A = CD32 FMV)
        case 0x06: return nibble(0x6Au, false, true);
        case 0x08: return nibble(0x00u, true, true);
        case 0x0A: return nibble(0x00u, false, true);
        case 0x10: return nibble(0x02u, true, true);    // Manufacturer 0x0202 (Commodore)
        case 0x12: return nibble(0x02u, false, true);
        case 0x14: return nibble(0x02u, true, true);
        case 0x16: return nibble(0x02u, false, true);
        case 0x18: return nibble(0x00u, true, true);
        case 0x1A: return nibble(0x00u, false, true);
        default: return 0xFFu;
    }
}

void Cd32Fmv::write_autoconfig8(uint32_t offset, uint8_t val) {
    if (!autoconfig_active()) return;
    const uint32_t off = offset & 0xFFu;
    if (off == 0x48u) {
        base_addr_ = (static_cast<uint32_t>(val) << 16);
        configured_ = true;
    } else if (off == 0x4Cu) {
        shut_up_ = true;
    }
}

bool Cd32Fmv::irq_pending() const {
    return enabled_ && configured_ && (cl450_irq_ || l64111_irq_);
}

uint16_t Cd32Fmv::read_io16(uint32_t /*offset*/) {
    uint16_t status = static_cast<uint16_t>(io_control_ & 0x7FFFu);
    if (cl450_irq_) status |= 0x8000u;      // CL450INT_
    if (l64111_irq_) status |= 0x4000u;     // L64111INT_
    status |= 0x0800u;                      // CL450CFLEVEL: coded-data FIFO ready
    status |= 0x0400u;                      // L64111FALF/FEMP: audio FIFO ready
    return status;
}

void Cd32Fmv::write_io16(uint32_t /*offset*/, uint16_t val) {
    io_control_ = val;
}

uint16_t Cd32Fmv::read_l64111_16(uint32_t offset) {
    const uint32_t reg = (offset >> 1) & 0x1Fu;
    switch (reg) {
        case 0x04u: {  // A_INT1
            const uint16_t v = l64111_int1_;
            l64111_int1_ = 0;
            if (l64111_int2_ == 0) l64111_irq_ = false;
            return v;
        }
        case 0x05u: {  // A_INT2
            const uint16_t v = l64111_int2_;
            l64111_int2_ = 0;
            if (l64111_int1_ == 0) l64111_irq_ = false;
            return v;
        }
        case 0x11u: {  // A_FIFO
            std::lock_guard<std::mutex> lk(audio_mutex_);
            return (audio_count_ < AUDIO_RING_FRAMES / 2u) ? 0x0001u : 0x0000u;
        }
        default:
            return l64111_regs_[reg];
    }
}

void Cd32Fmv::write_l64111_16(uint32_t offset, uint16_t val) {
    const uint32_t reg = (offset >> 1) & 0x1Fu;
    l64111_regs_[reg] = val;
    switch (reg) {
        case 0x00u: {  // A_DATA (16-bit big-endian MPEG audio bytes)
            const uint8_t bytes[2] = {
                static_cast<uint8_t>((val >> 8) & 0xFFu),
                static_cast<uint8_t>(val & 0xFFu)
            };
            feed_audio_bytes(bytes, 2);
            break;
        }
        case 0x04u:  // A_INT1 mask
            l64111_mask1_ = val;
            break;
        case 0x05u:  // A_INT2 mask
            l64111_mask2_ = val;
            break;
        default:
            break;
    }
}

uint16_t Cd32Fmv::read_cl450_16(uint32_t offset) {
    const uint32_t off = offset & 0xFFFEu;
    switch (off) {
        case 0x02u:  // CMEM_data
            return cl450_cmem_[cl450_raddr_ & 0x0FFFu];
        case 0x56u:  // HOST_newcmd
            return 0x0000u;  // Command ready / completed
        case 0x88u:  // HOST_raddr
            return static_cast<uint16_t>(cl450_raddr_ & 0xFFFFu);
        case 0x8Cu:  // HOST_rdata
            return cl450_cmem_[cl450_raddr_ & 0x0FFFu];
        case 0x90u:  // HOST_control
            return cl450_host_ctrl_;
        case 0x9Cu: {  // HOST_intvecr
            const uint16_t v = cl450_intvec_;
            cl450_irq_ = false;
            return v;
        }
        default: {
            const uint32_t idx = (off >> 1) & 0x7Fu;
            return cl450_regs_[idx];
        }
    }
}

void Cd32Fmv::execute_cl450_command(uint16_t cmd) {
    switch (cmd) {
        case 0x8000u:  // CL_Reset
            cl450_playing_ = false;
            cl450_paused_ = false;
            cl450_irq_ = false;
            break;
        case 0x8001u:  // CL_InquireBufferFullness
            cl450_regs_[1] = 0x0100u;  // Buffer available
            break;
        case 0x0406u:  // CL_SetWindow
            win_x_ = cl450_regs_[1];
            win_y_ = cl450_regs_[2];
            if (cl450_regs_[3] > 0) win_w_ = cl450_regs_[3];
            if (cl450_regs_[4] > 0) win_h_ = cl450_regs_[4];
            break;
        case 0x0407u:  // CL_SetBorder
            break;
        case 0x0408u:  // CL_NewPacket
            decode_video_frame();
            break;
        case 0x000Cu:  // CL_DisplayStill
            cl450_playing_ = true;
            cl450_paused_ = false;
            decode_video_frame();
            break;
        case 0x000Du:  // CL_Play
            cl450_playing_ = true;
            cl450_paused_ = false;
            break;
        case 0x000Eu:  // CL_Pause
            cl450_paused_ = true;
            break;
        default:
            break;
    }
    cl450_intvec_ = cmd;
    cl450_irq_ = true;
}

void Cd32Fmv::write_cl450_16(uint32_t offset, uint16_t val) {
    const uint32_t off = offset & 0xFFFEu;
    switch (off) {
        case 0x02u:  // CMEM_data
            cl450_cmem_[cl450_raddr_ & 0x0FFFu] = val;
            cl450_raddr_ = (cl450_raddr_ + 1u) & 0x0FFFu;
            break;
        case 0x56u:  // HOST_newcmd
            execute_cl450_command(val);
            break;
        case 0x88u:  // HOST_raddr
            cl450_raddr_ = val;
            break;
        case 0x8Cu:  // HOST_rdata
            cl450_cmem_[cl450_raddr_ & 0x0FFFu] = val;
            break;
        case 0x90u:  // HOST_control
            cl450_host_ctrl_ = val;
            if ((val & 0x0001u) != 0u) {
                cl450_irq_ = false;
            }
            break;
        case 0x98u:  // HOST_intvecw
            cl450_intvec_ = val;
            if (val == 0) cl450_irq_ = false;
            break;
        default: {
            const uint32_t idx = (off >> 1) & 0x7Fu;
            cl450_regs_[idx] = val;
            break;
        }
    }
}

uint8_t Cd32Fmv::read8(uint32_t addr) {
    const uint32_t off = addr - base_addr_;
    if (off < 0x040000u) {
        return off < rom_.size() ? rom_[off] : 0xFFu;
    }
    if (off >= 0x080000u && off < 0x100000u) {
        return ram_[off - 0x080000u];
    }
    const uint16_t w = read16(addr & ~1u);
    return ((addr & 1u) == 0u) ? static_cast<uint8_t>(w >> 8) : static_cast<uint8_t>(w & 0xFFu);
}

uint16_t Cd32Fmv::read16(uint32_t addr) {
    const uint32_t off = (addr - base_addr_) & ~1u;
    if (off < 0x040000u) {
        const uint8_t hi = off < rom_.size() ? rom_[off] : 0xFFu;
        const uint8_t lo = (off + 1u) < rom_.size() ? rom_[off + 1u] : 0xFFu;
        return static_cast<uint16_t>((static_cast<uint16_t>(hi) << 8) | lo);
    }
    if (off < 0x050000u) return read_io16(off - 0x040000u);
    if (off < 0x060000u) return read_l64111_16(off - 0x050000u);
    if (off < 0x070000u) return 0x0000u;  // CL450_DATA is write-only
    if (off < 0x080000u) return read_cl450_16(off - 0x070000u);
    if (off < 0x100000u) {
        const uint32_t r = off - 0x080000u;
        return static_cast<uint16_t>((static_cast<uint16_t>(ram_[r]) << 8) | ram_[r + 1u]);
    }
    return 0xFFFFu;
}

void Cd32Fmv::write8(uint32_t addr, uint8_t val) {
    const uint32_t off = addr - base_addr_;
    if (off >= 0x080000u && off < 0x100000u) {
        ram_[off - 0x080000u] = val;
        return;
    }
    if (off >= 0x060000u && off < 0x070000u) {
        feed_video_bytes(&val, 1);
        return;
    }
    const uint16_t shift = ((addr & 1u) == 0u) ? 8u : 0u;
    const uint16_t keep_mask = static_cast<uint16_t>(0x00FFu << (8u - shift));
    const uint16_t cur = read16(addr & ~1u);
    write16(addr & ~1u, (cur & keep_mask) | (static_cast<uint16_t>(val) << shift));
}

void Cd32Fmv::write16(uint32_t addr, uint16_t val) {
    const uint32_t off = (addr - base_addr_) & ~1u;
    if (off < 0x040000u) return;  // ROM
    if (off < 0x050000u) { write_io16(off - 0x040000u, val); return; }
    if (off < 0x060000u) { write_l64111_16(off - 0x050000u, val); return; }
    if (off < 0x070000u) {
        const uint8_t bytes[2] = {
            static_cast<uint8_t>((val >> 8) & 0xFFu),
            static_cast<uint8_t>(val & 0xFFu)
        };
        feed_video_bytes(bytes, 2);
        return;
    }
    if (off < 0x080000u) { write_cl450_16(off - 0x070000u, val); return; }
    if (off < 0x100000u) {
        const uint32_t r = off - 0x080000u;
        ram_[r] = static_cast<uint8_t>((val >> 8) & 0xFFu);
        ram_[r + 1u] = static_cast<uint8_t>(val & 0xFFu);
    }
}

void Cd32Fmv::write32(uint32_t addr, uint32_t val) {
    write16(addr, static_cast<uint16_t>((val >> 16) & 0xFFFFu));
    write16(addr + 2u, static_cast<uint16_t>(val & 0xFFFFu));
}

void Cd32Fmv::feed_video_bytes(const uint8_t* data, size_t len) {
    if (!data || len == 0 || !video_buf_) return;
    plm_buffer_write(video_buf_, const_cast<uint8_t*>(data), len);
    if (cl450_playing_ && !cl450_paused_) {
        decode_video_frame();
    }
}

void Cd32Fmv::feed_audio_bytes(const uint8_t* data, size_t len) {
    if (!data || len == 0 || !audio_buf_) return;
    plm_buffer_write(audio_buf_, const_cast<uint8_t*>(data), len);
    decode_audio_chunks();
}

void Cd32Fmv::decode_video_frame() {
    if (!video_dec_) return;
    if (!plm_video_has_header(video_dec_)) return;
    plm_frame_t* frame = plm_video_decode(video_dec_);
    if (!frame) return;
    video_width_ = frame->width;
    video_height_ = frame->height;
    const size_t pixels = static_cast<size_t>(video_width_) * video_height_;
    if (video_bgra_.size() != pixels) {
        video_bgra_.resize(pixels);
    }
    plm_frame_to_bgra(frame, reinterpret_cast<uint8_t*>(video_bgra_.data()), static_cast<int>(video_width_ * 4u));
    for (size_t i = 0; i < pixels; ++i) {
        video_bgra_[i] |= 0xFF000000u;
    }
    ++decoded_video_frames_;
}

void Cd32Fmv::decode_audio_chunks() {
    if (!audio_dec_) return;
    if (!plm_audio_has_header(audio_dec_)) return;
    const uint32_t sr = static_cast<uint32_t>(plm_audio_get_samplerate(audio_dec_));
    while (plm_samples_t* samples = plm_audio_decode(audio_dec_)) {
        push_audio_pcm(samples->interleaved, samples->count, sr > 0 ? sr : 44100u);
        ++decoded_audio_frames_;
        l64111_int2_ |= 0x0002u;  // NEW_FRAME
        if ((l64111_mask2_ & 0x0002u) != 0u) {
            l64111_irq_ = true;
        }
    }
}

void Cd32Fmv::push_audio_pcm(const float* interleaved, size_t count, uint32_t sample_rate) {
    if (!interleaved || count == 0) return;
    std::lock_guard<std::mutex> lk(audio_mutex_);
    audio_src_rate_ = sample_rate;
    for (size_t i = 0; i < count; ++i) {
        if (audio_count_ >= AUDIO_RING_FRAMES) break;
        audio_ring_[audio_write_pos_ * 2u] = interleaved[i * 2u];
        audio_ring_[audio_write_pos_ * 2u + 1u] = interleaved[i * 2u + 1u];
        audio_write_pos_ = (audio_write_pos_ + 1u) % AUDIO_RING_FRAMES;
        ++audio_count_;
    }
}

void Cd32Fmv::next_stereo_sample(float& out_l, float& out_r) {
    out_l = 0.0f;
    out_r = 0.0f;
    if (!enabled_ || !configured_ || (io_control_ & 0x0200u) != 0u) {
        return;
    }
    std::lock_guard<std::mutex> lk(audio_mutex_);
    if (audio_count_ == 0) {
        out_l = cur_l_ * 0.99f;
        out_r = cur_r_ * 0.99f;
        cur_l_ = out_l;
        cur_r_ = out_r;
        return;
    }
    const double step = static_cast<double>(audio_src_rate_) / 48000.0;
    audio_phase_ += step;
    while (audio_phase_ >= 1.0 && audio_count_ > 0) {
        cur_l_ = audio_ring_[audio_read_pos_ * 2u];
        cur_r_ = audio_ring_[audio_read_pos_ * 2u + 1u];
        audio_read_pos_ = (audio_read_pos_ + 1u) % AUDIO_RING_FRAMES;
        --audio_count_;
        audio_phase_ -= 1.0;
    }
    out_l = cur_l_;
    out_r = cur_r_;
}

void Cd32Fmv::tick(uint32_t cpu_cycles) {
    if (!enabled_ || !configured_ || !cl450_playing_ || cl450_paused_) return;
    // ~25 fps PAL frame pacing (~283,751 CPU cycles per frame at 7.09 MHz / 28 MHz)
    cl450_cycle_accum_ += cpu_cycles;
    if (cl450_cycle_accum_ >= 283750u) {
        cl450_cycle_accum_ -= 283750u;
        decode_video_frame();
        cl450_irq_ = true;
    }
}

void Cd32Fmv::tick_frame() {
    if (!enabled_ || !configured_ || !cl450_playing_ || cl450_paused_) return;
    decode_video_frame();
}

void Cd32Fmv::composite_scanline(uint32_t* dst, int fb_row, size_t fb_width, size_t fb_height) const {
    if (!dst || fb_row < 0 || static_cast<size_t>(fb_row) >= fb_height ||
        video_width_ == 0 || video_height_ == 0 || video_bgra_.empty()) {
        return;
    }
    const size_t dst_x0 = (win_w_ > 0u) ? std::min<size_t>(static_cast<size_t>(win_x_) * 2u, fb_width) : 0u;
    const size_t dst_x1 = (win_w_ > 0u) ? std::min<size_t>(dst_x0 + static_cast<size_t>(win_w_) * 2u, fb_width) : fb_width;
    const size_t dst_y0 = (win_h_ > 0u) ? std::min<size_t>(static_cast<size_t>(win_y_) * 2u, fb_height) : 0u;
    const size_t dst_y1 = (win_h_ > 0u) ? std::min<size_t>(dst_y0 + static_cast<size_t>(win_h_) * 2u, fb_height) : fb_height;
    const size_t row = static_cast<size_t>(fb_row);
    if (row < dst_y0 || row >= dst_y1 || dst_x1 <= dst_x0) {
        return;
    }
    const size_t win_px_w = dst_x1 - dst_x0;
    const size_t win_px_h = dst_y1 - dst_y0;
    const size_t src_y = ((row - dst_y0) * video_height_) / win_px_h;
    const uint32_t* src_row = &video_bgra_[src_y * video_width_];
    for (size_t x = dst_x0; x < dst_x1; ++x) {
        const size_t src_x = ((x - dst_x0) * video_width_) / win_px_w;
        dst[x] = src_row[src_x];
    }
}

}  // namespace amiga
