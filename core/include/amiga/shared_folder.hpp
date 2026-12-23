#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace amiga {

class Bus;

/// Zorro II Autoconfig virtual AmigaDOS directory filesystem ("MAC0:")
/// exposing a host macOS folder directly inside AmigaOS Workbench.
class SharedFolderDevice {
public:
    void reset();
    void set_identity(uint8_t product_id, const std::string& dos_name, bool read_only = false) {
        product_id_ = product_id;
        dos_name_ = dos_name.empty() ? "MAC0" : dos_name;
        read_only_ = read_only;
    }
    void set_shared_folder(const std::string& path, const std::string& volume_name = "Mac", bool bootable = false);
    bool bootable() const { return bootable_; }
    const std::string& shared_folder_path() const { return root_path_str_; }
    const std::string& volume_name() const { return volume_name_; }
    bool enabled() const { return !root_path_str_.empty(); }
    bool active() const { return activity_frames_ > 0; }
    void tick_frame() { if (activity_frames_ > 0) --activity_frames_; }

    bool handles_read(uint32_t addr24) const;
    bool handles_write(uint32_t addr24) const;
    uint8_t read8(uint32_t addr24);
    void write8(uint32_t addr24, uint8_t val, Bus& bus);
    void write32(uint32_t addr24, uint32_t val, Bus& bus);

private:
    struct LockEntry {
        bool used = false;
        std::filesystem::path host_path;
        bool is_dir = false;
        std::vector<std::filesystem::directory_entry> dir_entries;
        size_t dir_index = 0;
    };

    struct OpenFile {
        std::fstream stream;
        std::filesystem::path host_path;
        bool writable = false;
        bool write_only = false;
    };

    void build_rom();
    uint8_t read_autoconfig_byte(uint32_t offset) const;
    void handle_packet(uint32_t pkt_addr, Bus& bus);

    uint32_t alloc_lock(const std::filesystem::path& path, bool is_dir, uint32_t msg_port, Bus& bus);
    void free_lock(uint32_t lock_bptr);
    LockEntry* get_lock(uint32_t lock_bptr);
    std::filesystem::path resolve_amiga_path(uint32_t base_lock_bptr, const std::string& amiga_path) const;
    void fill_fib(uint32_t fib_addr, const std::filesystem::path& p, const std::string& name, Bus& bus) const;
    void fill_info_data(uint32_t info_addr, Bus& bus) const;

    static constexpr uint32_t kBoardRamOffset = 0x8000u;
    static constexpr uint32_t kVolumeNodeOffset = 0x8000u;
    static constexpr uint32_t kVolumeNameOffset = 0x8040u;
    static constexpr uint32_t kLocksBaseOffset = 0x8100u;
    static constexpr uint32_t kLockStructSize = 20u;
    static constexpr size_t kMaxLocks = 512u;

    std::string root_path_str_;
    std::filesystem::path root_canonical_;
    std::string volume_name_ = "Mac";
    std::string dos_name_ = "MAC0";
    uint8_t product_id_ = 2;
    bool read_only_ = false;

    std::vector<uint8_t> rom_;
    std::array<uint8_t, 0x8000u> board_ram_{};
    std::array<LockEntry, kMaxLocks> locks_{};
    std::unordered_map<uint32_t, std::unique_ptr<OpenFile>> open_files_;
    uint32_t next_file_id_ = 1;

    bool configured_ = false;
    bool shut_up_ = false;
    bool bootable_ = false;
    uint32_t base_addr_ = 0;
    uint32_t dos_base_ = 0;
    uint8_t activity_frames_ = 0;
};

}  // namespace amiga
