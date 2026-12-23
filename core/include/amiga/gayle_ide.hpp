#pragma once

#include "amiga/atapi_cdrom.hpp"

#include <array>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

namespace amiga {

/// Native Amiga 600 / 1200 Gayle ($DA2000-$DA3FFF) and Amiga 4000 ($DD2000-$DD3FFF) ATA/IDE controller.
/// Unit 0 (Master): .hdf ATA hard disk. Unit 1 (Slave): ATAPI CD-ROM drive.
class GayleIde {
public:
    ~GayleIde();
    bool attach_hdf(const std::string& path);
    void detach();
    bool hdf_attached() const { return file_.is_open() || raw_fd_ >= 0; }

    bool attach_cdrom(const std::string& path);
    void detach_cdrom();
    bool cdrom_attached() const { return cdrom_.attached(); }

    bool attached() const { return hdf_attached() || cdrom_attached(); }
    AtapiCdrom& cdrom() { return cdrom_; }
    const AtapiCdrom& cdrom() const { return cdrom_; }

    void reset();

    uint8_t read8(uint32_t addr24);
    uint16_t read16(uint32_t addr24);
    void write8(uint32_t addr24, uint8_t val);
    void write16(uint32_t addr24, uint16_t val);

    bool irq_pending() const { return irq_pending_; }

private:
    enum class AtapiPhase { Idle, PacketCdb, DataIn };

    void execute_command(uint8_t cmd);
    void execute_atapi_command(uint8_t cmd);
    void prepare_identify();
    void prepare_atapi_identify();
    uint64_t current_lba() const;
    bool load_next_sector(bool raise_irq = true);
    bool commit_current_sector();

    std::string path_;
    std::fstream file_;
    int raw_fd_ = -1;
    bool read_only_ = false;
    uint64_t total_sectors_ = 0;
    uint16_t geom_cyls_ = 0;
    uint8_t geom_heads_ = 16;
    uint8_t geom_spt_ = 63;

    AtapiCdrom cdrom_;
    AtapiPhase atapi_phase_ = AtapiPhase::Idle;
    std::array<uint8_t, 12> atapi_cdb_{};
    size_t atapi_cdb_pos_ = 0;
    std::vector<uint8_t> atapi_data_;
    size_t atapi_data_pos_ = 0;

    uint8_t error_ = 0x01;
    uint8_t features_ = 0;
    uint8_t sector_count_ = 1;
    uint8_t sector_num_ = 1;
    uint8_t cyl_low_ = 0;
    uint8_t cyl_high_ = 0;
    uint8_t drive_head_ = 0xA0;
    uint8_t status_ = 0x50;  // DRDY | DSC
    uint8_t dev_ctrl_ = 0;
    bool irq_pending_ = false;
    uint8_t multiple_count_ = 0;
    uint32_t transfer_block_size_ = 1;
    uint32_t block_sectors_left_ = 0;

    std::array<uint8_t, 512> sector_buf_{};
    uint32_t buf_pos_ = 0;
    uint32_t sectors_left_ = 0;
    uint64_t cur_lba_ = 0;
    bool writing_sector_ = false;
};

}  // namespace amiga
