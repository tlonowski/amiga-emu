#pragma once

#include <cstdint>
#include <string>

namespace amiga {

enum class AmigaFormatMode : int {
    FloppyOFS = 0,       // 880 KB OFS (DOS\0)
    FloppyFFS = 1,       // 880 KB FFS (DOS\1)
    HardDriveRdbFFS = 2  // RDB (RDSK + PART DH0: bootable DOS\1 FFS)
};

/// Formats an image file or raw block device (/dev/rdisk*) as a bootable Amiga volume.
bool format_amiga_media(const std::string& path,
                        AmigaFormatMode mode,
                        const std::string& volume_name,
                        std::string* out_error = nullptr);

}  // namespace amiga
