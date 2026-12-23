#include "amiga/gayle_ide.hpp"

#include <algorithm>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <TargetConditionals.h>
#if !TARGET_OS_IPHONE
#include <sys/disk.h>
#include <sys/ioctl.h>
#endif
#endif

namespace amiga {

namespace {
constexpr uint8_t ATA_SR_ERR  = 0x01u;
constexpr uint8_t ATA_SR_DRQ  = 0x08u;
constexpr uint8_t ATA_SR_DSC  = 0x10u;
constexpr uint8_t ATA_SR_DRDY = 0x40u;

void set_ata_word(std::array<uint8_t, 512>& buf, size_t word_idx, uint16_t val) {
    // Gayle maps ATA D0..D15 directly to 68k big-endian 16-bit data words.
    buf[word_idx * 2u] = static_cast<uint8_t>(val >> 8);
    buf[word_idx * 2u + 1u] = static_cast<uint8_t>(val & 0xFFu);
}

void set_ata_string(std::array<uint8_t, 512>& buf, size_t start_word, size_t num_words, const char* s) {
    const size_t len = std::strlen(s);
    for (size_t w = 0; w < num_words; ++w) {
        const size_t i0 = w * 2u;
        const size_t i1 = i0 + 1u;
        const char c0 = (i0 < len) ? s[i0] : ' ';
        const char c1 = (i1 < len) ? s[i1] : ' ';
        set_ata_word(buf, start_word + w, static_cast<uint16_t>((static_cast<uint8_t>(c0) << 8) | static_cast<uint8_t>(c1)));
    }
}
}  // namespace

GayleIde::~GayleIde() {
    detach();
}

bool GayleIde::attach_hdf(const std::string& path) {
    detach();

    uint64_t total_bytes = 0;
    const bool is_dev = path.rfind("/dev/", 0) == 0;
    if (is_dev) {
        // Raw /dev/rdiskX nodes may be write-protected or owned by root on macOS,
        // so fall back to read-only instead of failing the attach.
        int fd = ::open(path.c_str(), O_RDWR);
        bool ro = false;
        if (fd < 0) {
            fd = ::open(path.c_str(), O_RDONLY);
            ro = (fd >= 0);
        }
        if (fd < 0) {
            return false;
        }
#if defined(__APPLE__) && !TARGET_OS_IPHONE
        // lseek(SEEK_END) returns 0 on macOS raw block/char disk nodes; query geometry via ioctl.
        uint32_t blk_size = 0;
        uint64_t blk_count = 0;
        if (::ioctl(fd, DKIOCGETBLOCKSIZE, &blk_size) == 0 &&
            ::ioctl(fd, DKIOCGETBLOCKCOUNT, &blk_count) == 0 &&
            blk_size > 0 && blk_count > 0) {
            total_bytes = static_cast<uint64_t>(blk_size) * blk_count;
        }
#endif
        if (total_bytes < 512) {
            const off_t end_off = ::lseek(fd, 0, SEEK_END);
            if (end_off > 0) {
                total_bytes = static_cast<uint64_t>(end_off);
            }
            ::lseek(fd, 0, SEEK_SET);
        }
        if (total_bytes < 512) {
            ::close(fd);
            return false;
        }
        raw_fd_ = fd;
        read_only_ = ro;
    } else {
        std::fstream f(path, std::ios::in | std::ios::out | std::ios::binary);
        bool ro = false;
        if (!f.is_open()) {
            f.open(path, std::ios::in | std::ios::binary);
            ro = f.is_open();
        }
        if (!f.is_open()) {
            return false;
        }
        f.seekg(0, std::ios::end);
        const std::streamoff sz = f.tellg();
        if (sz < 512) {
            return false;
        }
        total_bytes = static_cast<uint64_t>(sz);
        file_ = std::move(f);
        read_only_ = ro;
    }

    path_ = path;
    total_sectors_ = total_bytes / 512ull;

    geom_heads_ = 16;
    geom_spt_ = 63;
    const uint64_t cyls = std::max<uint64_t>(1ull, total_sectors_ / (static_cast<uint64_t>(geom_heads_) * geom_spt_));
    geom_cyls_ = static_cast<uint16_t>(std::min<uint64_t>(cyls, 16383ull));
    reset();
    return true;
}

void GayleIde::detach() {
    if (file_.is_open()) {
        file_.close();
    }
    if (raw_fd_ >= 0) {
        ::close(raw_fd_);
        raw_fd_ = -1;
    }
    read_only_ = false;
    path_.clear();
    total_sectors_ = 0;
    reset();
}

bool GayleIde::attach_cdrom(const std::string& path) {
    const bool ok = cdrom_.attach_disc(path);
    if (ok) {
        atapi_phase_ = AtapiPhase::Idle;
        atapi_cdb_pos_ = 0;
        atapi_data_.clear();
        atapi_data_pos_ = 0;
        if (!hdf_attached()) {
            reset();
        }
    }
    return ok;
}

void GayleIde::detach_cdrom() {
    cdrom_.detach();
    atapi_phase_ = AtapiPhase::Idle;
    atapi_cdb_pos_ = 0;
    atapi_data_.clear();
    atapi_data_pos_ = 0;
}

void GayleIde::reset() {
    error_ = 0x01u;
    features_ = 0;
    sector_count_ = 1;
    sector_num_ = 1;
    cyl_low_ = 0;
    cyl_high_ = 0;
    drive_head_ = 0xA0u;
    status_ = attached() ? (ATA_SR_DRDY | ATA_SR_DSC) : 0xFFu;
    dev_ctrl_ = 0;
    irq_pending_ = false;
    multiple_count_ = 0;
    transfer_block_size_ = 1;
    block_sectors_left_ = 0;
    buf_pos_ = 0;
    sectors_left_ = 0;
    cur_lba_ = 0;
    writing_sector_ = false;
    atapi_phase_ = AtapiPhase::Idle;
    atapi_cdb_pos_ = 0;
    atapi_data_.clear();
    atapi_data_pos_ = 0;
    cdrom_.reset();
}

uint64_t GayleIde::current_lba() const {
    if ((drive_head_ & 0x40u) != 0u) {
        return (static_cast<uint64_t>(drive_head_ & 0x0Fu) << 24) |
               (static_cast<uint64_t>(cyl_high_) << 16) |
               (static_cast<uint64_t>(cyl_low_) << 8) |
               static_cast<uint64_t>(sector_num_);
    }
    const uint32_t cyl = (static_cast<uint32_t>(cyl_high_) << 8) | cyl_low_;
    const uint32_t head = drive_head_ & 0x0Fu;
    const uint32_t sec = (sector_num_ > 0u) ? (sector_num_ - 1u) : 0u;
    return (static_cast<uint64_t>(cyl) * geom_heads_ + head) * geom_spt_ + sec;
}

void GayleIde::prepare_identify() {
    sector_buf_.fill(0);
    set_ata_word(sector_buf_, 0, 0x0040u);  // Fixed disk
    set_ata_word(sector_buf_, 1, geom_cyls_);
    set_ata_word(sector_buf_, 3, geom_heads_);
    set_ata_word(sector_buf_, 6, geom_spt_);
    set_ata_string(sector_buf_, 10, 10, "AE000001");
    set_ata_string(sector_buf_, 23, 4, "1.0");
    set_ata_string(sector_buf_, 27, 20, "AmigaEmu Gayle IDE");
    set_ata_word(sector_buf_, 47, 0x8010u);  // Max 16 sectors per DRQ multiple
    set_ata_word(sector_buf_, 49, 0x0200u);  // LBA supported
    set_ata_word(sector_buf_, 59, (multiple_count_ > 0u) ? static_cast<uint16_t>(0x0100u | multiple_count_) : 0x0000u);
    const uint32_t lba28 = static_cast<uint32_t>(std::min<uint64_t>(total_sectors_, 0x0FFFFFFFull));
    set_ata_word(sector_buf_, 60, static_cast<uint16_t>(lba28 & 0xFFFFu));
    set_ata_word(sector_buf_, 61, static_cast<uint16_t>(lba28 >> 16));
    buf_pos_ = 0;
    sectors_left_ = 1;
    writing_sector_ = false;
    status_ = ATA_SR_DRDY | ATA_SR_DSC | ATA_SR_DRQ;
    irq_pending_ = true;
}

bool GayleIde::load_next_sector(bool raise_irq) {
    if (!hdf_attached() || cur_lba_ >= total_sectors_) {
        error_ = 0x10u;  // IDNF
        status_ = ATA_SR_DRDY | ATA_SR_ERR;
        sectors_left_ = 0;
        return false;
    }
    if (raw_fd_ >= 0) {
        // Use unbuffered pread on raw block devices (fstream buffering breaks sector alignment).
        const ssize_t n = ::pread(raw_fd_, sector_buf_.data(), 512,
                                  static_cast<off_t>(cur_lba_ * 512ull));
        if (n != 512) {
            error_ = 0x40u;  // UNC
            status_ = ATA_SR_DRDY | ATA_SR_ERR;
            sectors_left_ = 0;
            return false;
        }
    } else {
        file_.clear();
        file_.seekg(static_cast<std::streamoff>(cur_lba_ * 512ull), std::ios::beg);
        file_.read(reinterpret_cast<char*>(sector_buf_.data()), 512);
        if (!file_) {
            error_ = 0x40u;  // UNC
            status_ = ATA_SR_DRDY | ATA_SR_ERR;
            sectors_left_ = 0;
            return false;
        }
    }
    buf_pos_ = 0;
    writing_sector_ = false;
    status_ = ATA_SR_DRDY | ATA_SR_DSC | ATA_SR_DRQ;
    if (raise_irq) {
        irq_pending_ = true;
    }
    return true;
}

bool GayleIde::commit_current_sector() {
    if (!hdf_attached() || cur_lba_ >= total_sectors_) {
        error_ = 0x10u;
        status_ = ATA_SR_DRDY | ATA_SR_ERR;
        sectors_left_ = 0;
        return false;
    }
    if (read_only_) {
        // Report ABRT so AmigaDOS surfaces a proper write-protect error.
        error_ = 0x04u;  // ABRT
        status_ = ATA_SR_DRDY | ATA_SR_ERR;
        sectors_left_ = 0;
        return false;
    }
    if (raw_fd_ >= 0) {
        const ssize_t n = ::pwrite(raw_fd_, sector_buf_.data(), 512,
                                   static_cast<off_t>(cur_lba_ * 512ull));
        if (n != 512) {
            error_ = 0x40u;  // UNC
            status_ = ATA_SR_DRDY | ATA_SR_ERR;
            sectors_left_ = 0;
            return false;
        }
    } else {
        file_.clear();
        file_.seekp(static_cast<std::streamoff>(cur_lba_ * 512ull), std::ios::beg);
        file_.write(reinterpret_cast<const char*>(sector_buf_.data()), 512);
        file_.flush();
        if (!file_) {
            error_ = 0x40u;
            status_ = ATA_SR_DRDY | ATA_SR_ERR;
            sectors_left_ = 0;
            return false;
        }
    }
    return true;
}

void GayleIde::prepare_atapi_identify() {
    std::array<uint8_t, 512> id{};
    set_ata_word(id, 0, 0x8580u);  // ATAPI, CD-ROM, removable, 12-byte packet
    set_ata_string(id, 10, 10, "AECD0001");
    set_ata_string(id, 23, 4, "1.0");
    set_ata_string(id, 27, 20, "AmigaEmu ATAPI CD");
    set_ata_word(id, 49, 0x0200u);  // LBA supported
    set_ata_word(id, 53, 0x0003u);
    atapi_data_.assign(id.begin(), id.end());
    atapi_data_pos_ = 0;
    atapi_phase_ = AtapiPhase::DataIn;
    sector_count_ = 0x02u;
    cyl_low_ = 0x00u;
    cyl_high_ = 0x02u;
    status_ = ATA_SR_DRDY | ATA_SR_DSC | ATA_SR_DRQ;
    irq_pending_ = true;
}

void GayleIde::execute_atapi_command(uint8_t cmd) {
    if (!cdrom_attached()) {
        error_ = 0x04u;  // ABRT
        status_ = ATA_SR_DRDY | ATA_SR_ERR;
        return;
    }
    error_ = 0;
    switch (cmd) {
        case 0x08u:  // ATAPI DEVICE RESET
        case 0x90u:  // EXECUTE DEVICE DIAGNOSTIC
            atapi_phase_ = AtapiPhase::Idle;
            error_ = 0x01u;
            sector_count_ = 0x01u;
            sector_num_ = 0x01u;
            cyl_low_ = 0x14u;
            cyl_high_ = 0xEBu;
            status_ = ATA_SR_DRDY | ATA_SR_DSC;
            irq_pending_ = true;
            break;
        case 0xECu:  // ATA IDENTIFY DEVICE -> abort with ATAPI signature
            atapi_phase_ = AtapiPhase::Idle;
            error_ = 0x04u;
            sector_count_ = 0x01u;
            sector_num_ = 0x01u;
            cyl_low_ = 0x14u;
            cyl_high_ = 0xEBu;
            status_ = ATA_SR_DRDY | ATA_SR_ERR;
            irq_pending_ = true;
            break;
        case 0xA1u:  // ATAPI IDENTIFY PACKET DEVICE
            prepare_atapi_identify();
            break;
        case 0xA0u:  // ATAPI PACKET
            atapi_phase_ = AtapiPhase::PacketCdb;
            atapi_cdb_pos_ = 0;
            sector_count_ = 0x01u;  // CoD=1, IO=0 (expecting 12-byte CDB)
            cyl_low_ = 12u;
            cyl_high_ = 0u;
            status_ = ATA_SR_DRDY | ATA_SR_DSC | ATA_SR_DRQ;
            irq_pending_ = false;
            break;
        case 0xEFu:  // SET FEATURES
            status_ = ATA_SR_DRDY | ATA_SR_DSC;
            irq_pending_ = true;
            break;
        default:
            error_ = 0x04u;
            status_ = ATA_SR_DRDY | ATA_SR_ERR;
            irq_pending_ = true;
            break;
    }
}

void GayleIde::execute_command(uint8_t cmd) {
    if (!attached()) {
        status_ = 0xFFu;
        return;
    }
    if ((drive_head_ & 0x10u) != 0u) {
        execute_atapi_command(cmd);
        return;
    }
    if (!hdf_attached()) {
        error_ = 0x04u;  // ABRT
        status_ = ATA_SR_DRDY | ATA_SR_ERR;
        return;
    }

    error_ = 0;
    switch (cmd) {
        case 0xECu:  // IDENTIFY DEVICE
            prepare_identify();
            break;
        case 0x20u:  // READ SECTORS
        case 0x21u:
            cur_lba_ = current_lba();
            sectors_left_ = (sector_count_ == 0u) ? 256u : sector_count_;
            transfer_block_size_ = 1u;
            block_sectors_left_ = 1u;
            load_next_sector(true);
            break;
        case 0xC4u:  // READ MULTIPLE
            cur_lba_ = current_lba();
            sectors_left_ = (sector_count_ == 0u) ? 256u : sector_count_;
            transfer_block_size_ = (multiple_count_ > 0u) ? multiple_count_ : 1u;
            block_sectors_left_ = std::min(transfer_block_size_, sectors_left_);
            load_next_sector(true);
            break;
        case 0x30u:  // WRITE SECTORS
        case 0x31u:
            cur_lba_ = current_lba();
            sectors_left_ = (sector_count_ == 0u) ? 256u : sector_count_;
            transfer_block_size_ = 1u;
            block_sectors_left_ = 1u;
            buf_pos_ = 0;
            writing_sector_ = true;
            status_ = ATA_SR_DRDY | ATA_SR_DSC | ATA_SR_DRQ;
            break;
        case 0xC5u:  // WRITE MULTIPLE
            cur_lba_ = current_lba();
            sectors_left_ = (sector_count_ == 0u) ? 256u : sector_count_;
            transfer_block_size_ = (multiple_count_ > 0u) ? multiple_count_ : 1u;
            block_sectors_left_ = std::min(transfer_block_size_, sectors_left_);
            buf_pos_ = 0;
            writing_sector_ = true;
            status_ = ATA_SR_DRDY | ATA_SR_DSC | ATA_SR_DRQ;
            break;
        case 0x90u:  // EXECUTE DEVICE DIAGNOSTIC
            error_ = 0x01u;
            status_ = ATA_SR_DRDY | ATA_SR_DSC;
            irq_pending_ = true;
            break;
        case 0x91u:  // INITIALIZE DRIVE PARAMETERS
            geom_heads_ = static_cast<uint8_t>((drive_head_ & 0x0Fu) + 1u);
            geom_spt_ = (sector_count_ == 0u) ? 63u : sector_count_;
            status_ = ATA_SR_DRDY | ATA_SR_DSC;
            irq_pending_ = true;
            break;
        case 0xC6u:  // SET MULTIPLE MODE
            if (sector_count_ <= 16u) {
                multiple_count_ = sector_count_;
                status_ = ATA_SR_DRDY | ATA_SR_DSC;
            } else {
                error_ = 0x04u;  // ABRT
                status_ = ATA_SR_DRDY | ATA_SR_ERR;
            }
            irq_pending_ = true;
            break;
        case 0x10u:  // RECALIBRATE
        case 0xE7u:  // FLUSH CACHE
            status_ = ATA_SR_DRDY | ATA_SR_DSC;
            irq_pending_ = true;
            break;
        default:
            error_ = 0x04u;  // ABRT
            status_ = ATA_SR_DRDY | ATA_SR_ERR;
            irq_pending_ = true;
            break;
    }
}

uint16_t GayleIde::read16(uint32_t addr24) {
    if (!attached()) return 0xFFFFu;
    if ((addr24 & 0x0FFFu) == 0x003Au) {
        const uint8_t irq = irq_pending_ ? 0x80u : 0x00u;
        return static_cast<uint16_t>((irq << 8) | irq);
    }
    if ((addr24 & 0x101Cu) == 0x0000u) {
        if ((drive_head_ & 0x10u) != 0u && atapi_phase_ == AtapiPhase::DataIn) {
            if ((status_ & ATA_SR_DRQ) == 0u || atapi_data_pos_ >= atapi_data_.size()) {
                return 0xFFFFu;
            }
            const uint8_t b0 = atapi_data_[atapi_data_pos_];
            const uint8_t b1 = (atapi_data_pos_ + 1u < atapi_data_.size()) ? atapi_data_[atapi_data_pos_ + 1u] : 0u;
            const uint16_t word = static_cast<uint16_t>((static_cast<uint16_t>(b0) << 8) | b1);
            atapi_data_pos_ += 2u;
            if (atapi_data_pos_ >= atapi_data_.size()) {
                atapi_phase_ = AtapiPhase::Idle;
                sector_count_ = 0x03u;  // CoD=1, IO=1 (status phase)
                status_ = ATA_SR_DRDY | ATA_SR_DSC;
                irq_pending_ = true;
            }
            return word;
        }
        if ((status_ & ATA_SR_DRQ) == 0u || writing_sector_) {
            return 0xFFFFu;
        }
        const uint16_t word = static_cast<uint16_t>((sector_buf_[buf_pos_] << 8) | sector_buf_[buf_pos_ + 1u]);
        buf_pos_ += 2u;
        if (buf_pos_ >= 512u) {
            if (sectors_left_ > 0u) --sectors_left_;
            if (block_sectors_left_ > 0u) --block_sectors_left_;
            if (sectors_left_ > 0u) {
                const bool new_block = (block_sectors_left_ == 0u);
                if (new_block) {
                    block_sectors_left_ = std::min(transfer_block_size_, sectors_left_);
                }
                ++cur_lba_;
                load_next_sector(new_block);
            } else {
                status_ = ATA_SR_DRDY | ATA_SR_DSC;
            }
        }
        return word;
    }
    const uint8_t b = read8(addr24);
    return static_cast<uint16_t>((b << 8) | b);
}

uint8_t GayleIde::read8(uint32_t addr24) {
    if ((addr24 & 0x0FFFu) == 0x003Au) {
        return (attached() && irq_pending_) ? 0x80u : 0x00u;  // A4000 IDE IRQ status ($DD203A / $DD303A)
    }
    if (!attached()) return 0xFFu;
    if ((addr24 & 0x101Fu) == 0x1018u) {
        return status_;  // Alternate Status ($DA3018 / $DD3018 / $DD3038, does not clear IRQ)
    }
    const uint32_t reg = (addr24 >> 2) & 0x07u;
    switch (reg) {
        case 0:
            if ((addr24 & 0x101Cu) == 0x0000u) {
                return static_cast<uint8_t>(read16(addr24) >> 8);
            }
            return 0xFFu;
        case 1: return error_;
        case 2: return sector_count_;
        case 3: return sector_num_;
        case 4: return cyl_low_;
        case 5: return cyl_high_;
        case 6: return drive_head_;
        case 7:
            irq_pending_ = false;
            return status_;
        default: return 0xFFu;
    }
}

void GayleIde::write16(uint32_t addr24, uint16_t val) {
    if (!attached()) return;
    if ((addr24 & 0x0FFFu) == 0x003Au) return;
    if ((addr24 & 0x101Cu) == 0x0000u) {
        if ((drive_head_ & 0x10u) != 0u && atapi_phase_ == AtapiPhase::PacketCdb) {
            if ((status_ & ATA_SR_DRQ) == 0u || atapi_cdb_pos_ >= 12u) {
                return;
            }
            atapi_cdb_[atapi_cdb_pos_++] = static_cast<uint8_t>(val >> 8);
            atapi_cdb_[atapi_cdb_pos_++] = static_cast<uint8_t>(val & 0xFFu);
            if (atapi_cdb_pos_ >= 12u) {
                const bool ok = cdrom_.execute_cdb(atapi_cdb_.data(), atapi_data_);
                if (!ok) {
                    atapi_phase_ = AtapiPhase::Idle;
                    error_ = static_cast<uint8_t>(cdrom_.sense_key() << 4);
                    sector_count_ = 0x03u;
                    status_ = ATA_SR_DRDY | ATA_SR_ERR;
                    irq_pending_ = true;
                } else if (!atapi_data_.empty()) {
                    atapi_phase_ = AtapiPhase::DataIn;
                    atapi_data_pos_ = 0;
                    const uint16_t bcount = static_cast<uint16_t>(std::min<size_t>(atapi_data_.size(), 0xFFFEu));
                    cyl_low_ = static_cast<uint8_t>(bcount & 0xFFu);
                    cyl_high_ = static_cast<uint8_t>(bcount >> 8);
                    sector_count_ = 0x02u;  // CoD=0, IO=1 (data-in)
                    status_ = ATA_SR_DRDY | ATA_SR_DSC | ATA_SR_DRQ;
                    irq_pending_ = true;
                } else {
                    atapi_phase_ = AtapiPhase::Idle;
                    sector_count_ = 0x03u;
                    status_ = ATA_SR_DRDY | ATA_SR_DSC;
                    irq_pending_ = true;
                }
            }
            return;
        }
        if ((status_ & ATA_SR_DRQ) == 0u || !writing_sector_) {
            return;
        }
        sector_buf_[buf_pos_] = static_cast<uint8_t>(val >> 8);
        sector_buf_[buf_pos_ + 1u] = static_cast<uint8_t>(val & 0xFFu);
        buf_pos_ += 2u;
        if (buf_pos_ >= 512u) {
            if (!commit_current_sector()) return;
            if (sectors_left_ > 0u) --sectors_left_;
            if (block_sectors_left_ > 0u) --block_sectors_left_;
            if (sectors_left_ > 0u) {
                ++cur_lba_;
                buf_pos_ = 0;
                status_ = ATA_SR_DRDY | ATA_SR_DSC | ATA_SR_DRQ;
                if (block_sectors_left_ == 0u) {
                    block_sectors_left_ = std::min(transfer_block_size_, sectors_left_);
                    irq_pending_ = true;
                }
            } else {
                writing_sector_ = false;
                status_ = ATA_SR_DRDY | ATA_SR_DSC;
                irq_pending_ = true;
            }
        }
        return;
    }
    write8(addr24, static_cast<uint8_t>(val >> 8));
}

void GayleIde::write8(uint32_t addr24, uint8_t val) {
    if (!attached()) return;
    if ((addr24 & 0x0FFFu) == 0x003Au) return;
    if ((addr24 & 0x101Fu) == 0x1018u) {
        const bool prev_srst = (dev_ctrl_ & 0x04u) != 0u;
        dev_ctrl_ = val;
        if (prev_srst && (val & 0x04u) == 0u) {
            reset();
        }
        return;
    }
    const uint32_t reg = (addr24 >> 2) & 0x07u;
    switch (reg) {
        case 0:
            if ((addr24 & 0x101Cu) == 0x0000u) {
                write16(addr24, static_cast<uint16_t>(val) << 8);
            }
            break;
        case 1: features_ = val; break;
        case 2: sector_count_ = val; break;
        case 3: sector_num_ = val; break;
        case 4: cyl_low_ = val; break;
        case 5: cyl_high_ = val; break;
        case 6:
            drive_head_ = val;
            if (atapi_phase_ == AtapiPhase::Idle) {
                const bool slave = (drive_head_ & 0x10u) != 0u;
                const bool present = slave ? cdrom_attached() : hdf_attached();
                status_ = present ? (ATA_SR_DRDY | ATA_SR_DSC) : 0x00u;
            }
            break;
        case 7: execute_command(val); break;
        default: break;
    }
}

}  // namespace amiga
