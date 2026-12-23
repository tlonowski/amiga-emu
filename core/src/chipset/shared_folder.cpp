#include "amiga/shared_folder.hpp"
#include "amiga/bus.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace amiga {

namespace {

std::string to_lower_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

uint32_t read_be32_bus(Bus& bus, uint32_t addr) {
    return (static_cast<uint32_t>(bus.read8(bus.translate_dma_addr(addr, false))) << 24) |
           (static_cast<uint32_t>(bus.read8(bus.translate_dma_addr(addr + 1u, false))) << 16) |
           (static_cast<uint32_t>(bus.read8(bus.translate_dma_addr(addr + 2u, false))) << 8) |
           static_cast<uint32_t>(bus.read8(bus.translate_dma_addr(addr + 3u, false)));
}

void write_be32_bus(Bus& bus, uint32_t addr, uint32_t val) {
    bus.write8(bus.translate_dma_addr(addr, true), static_cast<uint8_t>((val >> 24) & 0xFFu));
    bus.write8(bus.translate_dma_addr(addr + 1u, true), static_cast<uint8_t>((val >> 16) & 0xFFu));
    bus.write8(bus.translate_dma_addr(addr + 2u, true), static_cast<uint8_t>((val >> 8) & 0xFFu));
    bus.write8(bus.translate_dma_addr(addr + 3u, true), static_cast<uint8_t>(val & 0xFFu));
}

std::string read_bstr_bus(Bus& bus, uint32_t bptr) {
    if (bptr == 0u) return {};
    const uint32_t addr = bptr << 2;
    const uint8_t len = bus.read8(bus.translate_dma_addr(addr, false));
    std::string out;
    out.reserve(len);
    for (uint8_t i = 0; i < len; ++i) {
        out.push_back(static_cast<char>(bus.read8(bus.translate_dma_addr(addr + 1u + i, false))));
    }
    return out;
}

void write_bstr_ram(uint8_t* dst, size_t max_bytes, const std::string& s) {
    const size_t n = std::min(s.size(), max_bytes > 2u ? max_bytes - 2u : 0u);
    dst[0] = static_cast<uint8_t>(n);
    if (n > 0u) {
        std::memcpy(dst + 1u, s.data(), n);
    }
    dst[1u + n] = 0u;
}

void write_bstr_bus(Bus& bus, uint32_t addr, size_t max_bytes, const std::string& s) {
    const size_t n = std::min(s.size(), max_bytes > 2u ? max_bytes - 2u : 0u);
    bus.write8(bus.translate_dma_addr(addr, true), static_cast<uint8_t>(n));
    for (size_t i = 0; i < n; ++i) {
        bus.write8(bus.translate_dma_addr(addr + 1u + static_cast<uint32_t>(i), true), static_cast<uint8_t>(s[i]));
    }
    bus.write8(bus.translate_dma_addr(addr + 1u + static_cast<uint32_t>(n), true), 0u);
}

struct CodeEmitter {
    std::vector<uint8_t>& buf;
    size_t offset = 0;
    CodeEmitter(std::vector<uint8_t>& b, size_t off) : buf(b), offset(off) {}
    void w8(uint8_t v) { buf[offset++] = v; }
    void w16(uint16_t v) {
        buf[offset++] = static_cast<uint8_t>(v >> 8);
        buf[offset++] = static_cast<uint8_t>(v & 0xFFu);
    }
    void w32(uint32_t v) {
        buf[offset++] = static_cast<uint8_t>((v >> 24) & 0xFFu);
        buf[offset++] = static_cast<uint8_t>((v >> 16) & 0xFFu);
        buf[offset++] = static_cast<uint8_t>((v >> 8) & 0xFFu);
        buf[offset++] = static_cast<uint8_t>(v & 0xFFu);
    }
    void str(const char* s) {
        while (*s) w8(static_cast<uint8_t>(*s++));
        w8(0u);
    }
    size_t pos() const { return offset; }
    void patch16(size_t at, uint16_t v) {
        buf[at] = static_cast<uint8_t>(v >> 8);
        buf[at + 1u] = static_cast<uint8_t>(v & 0xFFu);
    }
};

// AmigaDOS packet types
constexpr int32_t kActionStartup = 0;
constexpr int32_t kActionDie = 5;
constexpr int32_t kActionCurrentVolume = 7;
constexpr int32_t kActionLocateObject = 8;
constexpr int32_t kActionFreeLock = 15;
constexpr int32_t kActionDeleteObject = 16;
constexpr int32_t kActionRenameObject = 17;
constexpr int32_t kActionCopyDir = 19;
constexpr int32_t kActionSetProtect = 21;
constexpr int32_t kActionCreateDir = 22;
constexpr int32_t kActionExamineObject = 23;
constexpr int32_t kActionExamineNext = 24;
constexpr int32_t kActionDiskInfo = 25;
constexpr int32_t kActionInfo = 26;
constexpr int32_t kActionFlush = 27;
constexpr int32_t kActionParent = 29;
constexpr int32_t kActionSetDate = 34;
constexpr int32_t kActionSameLock = 40;
constexpr int32_t kActionRead = 82;
constexpr int32_t kActionWrite = 87;
constexpr int32_t kActionFindUpdate = 1004;
constexpr int32_t kActionFindInput = 1005;
constexpr int32_t kActionFindOutput = 1006;
constexpr int32_t kActionEnd = 1007;
constexpr int32_t kActionSeek = 1008;
constexpr int32_t kActionIsFilesystem = 1027;

constexpr int32_t kDosTrue = -1;
constexpr int32_t kDosFalse = 0;

constexpr int32_t kErrObjectInUse = 202;
constexpr int32_t kErrObjectExists = 203;
constexpr int32_t kErrDirNotFound = 204;
constexpr int32_t kErrObjectNotFound = 205;
constexpr int32_t kErrActionNotKnown = 209;
constexpr int32_t kErrInvalidLock = 211;
constexpr int32_t kErrSeekError = 219;
constexpr int32_t kErrNoMoreEntries = 232;

}  // namespace

void SharedFolderDevice::set_shared_folder(const std::string& path, const std::string& volume_name, bool bootable) {
    root_path_str_ = path;
    volume_name_ = volume_name.empty() ? "Mac" : volume_name;
    bootable_ = bootable;
    if (!path.empty()) {
        std::error_code ec;
        auto can = std::filesystem::weakly_canonical(std::filesystem::path(path), ec);
        root_canonical_ = ec ? std::filesystem::path(path) : can;
    } else {
        root_canonical_.clear();
    }
    reset();
}

void SharedFolderDevice::reset() {
    configured_ = false;
    shut_up_ = false;
    base_addr_ = 0;
    dos_base_ = 0;
    activity_frames_ = 0;
    board_ram_.fill(0u);
    for (auto& l : locks_) {
        l.used = false;
        l.host_path.clear();
        l.dir_entries.clear();
        l.dir_index = 0;
    }
    open_files_.clear();
    next_file_id_ = 1;
    build_rom();
}

uint8_t SharedFolderDevice::read_autoconfig_byte(uint32_t offset) const {
    auto reg_byte = [this](uint8_t idx) -> uint8_t {
        switch (idx) {
            case 0x00: return 0xD1u;  // Zorro II + ROM/DiagArea + 64 KB
            case 0x02: return product_id_;  // Product ID (2 = MAC0, 3 = WHD0)
            case 0x04: return 0x00u;  // Flags
            case 0x08: return 0x07u;  // Manufacturer high
            case 0x0A: return 0xDBu;  // Manufacturer low ($07DB)
            case 0x14: return 0x01u;  // er_InitDiagVec high ($0100)
            case 0x16: return 0x00u;  // er_InitDiagVec low
            default:   return 0x00u;
        }
    };

    const uint8_t idx = static_cast<uint8_t>((offset >> 1) & 0xFEu);
    const uint8_t val = reg_byte(idx);
    const bool low_nibble = (offset & 2u) != 0;
    const uint8_t nib = low_nibble ? (val & 0x0Fu) : (val >> 4);
    const uint8_t encoded = static_cast<uint8_t>((offset < 4u) ? nib : (~nib & 0x0Fu));
    return static_cast<uint8_t>((encoded << 4) | 0x0Fu);
}

bool SharedFolderDevice::handles_read(uint32_t addr24) const {
    if (!enabled()) return false;
    if (!configured_ && !shut_up_ && addr24 >= 0xE80000u && addr24 < 0xE90000u) return true;
    if (configured_ && addr24 >= base_addr_ && addr24 < base_addr_ + 0x10000u) return true;
    return false;
}

bool SharedFolderDevice::handles_write(uint32_t addr24) const {
    if (!enabled()) return false;
    if (!configured_ && !shut_up_ && addr24 >= 0xE80000u && addr24 < 0xE90000u) return true;
    if (configured_ && addr24 >= base_addr_ && addr24 < base_addr_ + 0x10000u) return true;
    return false;
}

uint8_t SharedFolderDevice::read8(uint32_t addr24) {
    if (!configured_ && !shut_up_ && addr24 >= 0xE80000u && addr24 < 0xE90000u) {
        const uint32_t off = addr24 - 0xE80000u;
        if (off < 0x80u && (off & 1u) == 0u) {
            return read_autoconfig_byte(off);
        }
        return 0xFFu;
    }
    if (configured_ && addr24 >= base_addr_ && addr24 < base_addr_ + 0x10000u) {
        const uint32_t off = addr24 - base_addr_;
        if (off == 0xF003u) return enabled() ? 1u : 0u;
        if (off >= kBoardRamOffset && off < 0xF000u) {
            return board_ram_[off - kBoardRamOffset];
        }
        if (off < rom_.size()) {
            return rom_[off];
        }
    }
    return 0xFFu;
}

void SharedFolderDevice::write8(uint32_t addr24, uint8_t val, Bus&) {
    if (!configured_ && !shut_up_ && addr24 >= 0xE80000u && addr24 < 0xE90000u) {
        const uint32_t off = addr24 - 0xE80000u;
        if (off == 0x48u) {
            base_addr_ = (static_cast<uint32_t>(val) << 16);
            configured_ = true;
        } else if (off == 0x4Cu) {
            shut_up_ = true;
        }
        return;
    }
    if (configured_ && addr24 >= base_addr_ && addr24 < base_addr_ + 0x10000u) {
        const uint32_t off = addr24 - base_addr_;
        if (off >= kBoardRamOffset && off < 0xF000u) {
            board_ram_[off - kBoardRamOffset] = val;
        }
    }
}

void SharedFolderDevice::write32(uint32_t addr24, uint32_t val, Bus& bus) {
    if (!configured_ || addr24 < base_addr_ || addr24 >= base_addr_ + 0x10000u) return;
    const uint32_t off = addr24 - base_addr_;
    if (off >= kBoardRamOffset && off < 0xF000u) {
        const size_t idx = off - kBoardRamOffset;
        if (idx + 3u < board_ram_.size()) {
            board_ram_[idx] = static_cast<uint8_t>((val >> 24) & 0xFFu);
            board_ram_[idx + 1u] = static_cast<uint8_t>((val >> 16) & 0xFFu);
            board_ram_[idx + 2u] = static_cast<uint8_t>((val >> 8) & 0xFFu);
            board_ram_[idx + 3u] = static_cast<uint8_t>(val & 0xFFu);
        }
        return;
    }
    if (off == 0xF008u) {
        dos_base_ = val;
    } else if (off == 0xF010u) {
        handle_packet(val, bus);
    }
}

void SharedFolderDevice::build_rom() {
    rom_.assign(0x8000u, 0u);

    // DiagArea at 0x0100
    {
        CodeEmitter e(rom_, 0x0100);
        e.w8(0x90u);   // da_Config = DAC_CONFIGTIME | DAC_WORDWIDE
        e.w8(0x00u);   // da_Flags
        e.w16(0x0800); // da_Size (must cover DiagArea + DiagEntry + strings)
        e.w16(0x0020); // da_DiagPoint (0x0120)
        e.w16(0x0280); // da_BootPoint (0x0380)
        e.w16(0x0000); // da_Name
        e.w16(0x0000);
        e.w16(0x0000);
    }

    // BootEntry at 0x0380
    {
        CodeEmitter e(rom_, 0x0380);
        if (bootable_) {
            // Standard AmigaDOS BootEntry: FindResident("dos.library") and call rt_Init
            const size_t lea_pc = e.pos() + 2u;
            e.w16(0x43FA);  // LEA dos_name(PC), A1
            e.w16(static_cast<uint16_t>(0x0428u - lea_pc));
            e.w16(0x2C78); e.w16(0x0004);  // MOVEA.L $4.W, A6 (SysBase)
            e.w16(0x4EAE); e.w16(0xFFA0);  // JSR -$60(A6) (FindResident)
            e.w16(0x4A80);                 // TST.L D0
            e.w16(0x6708);                 // BEQ.S +8
            e.w16(0x2040);                 // MOVEA.L D0, A0
            e.w16(0x2068); e.w16(22);      // MOVEA.L 22(A0), A0 (rt_Init)
            e.w16(0x4E90);                 // JSR (A0)
        }
        e.w16(0x7000);  // MOVEQ #0, D0
        e.w16(0x4E75);  // RTS
    }

    // Strings at 0x0400
    const size_t off_mac0 = 0x0400;
    {
        CodeEmitter e(rom_, off_mac0);
        e.str(dos_name_.c_str());
    }
    const size_t off_exp_name = 0x0410;
    {
        CodeEmitter e(rom_, off_exp_name);
        e.str("expansion.library");
    }
    const size_t off_dos_name = 0x0428;
    {
        CodeEmitter e(rom_, off_dos_name);
        e.str("dos.library");
    }
    const size_t off_dev_name = 0x0438;
    {
        CodeEmitter e(rom_, off_dev_name);
        e.str("amigashared.device");
    }

    // Handler SegList entry at 0x0480 (jumped to by 16-byte SegList in RAM)
    {
        CodeEmitter e(rom_, 0x0480);
        // Save boardBase in A3 using PC-relative LEA
        const size_t lea_pc = e.pos() + 2u;
        e.w16(0x47FA);  // LEA -disp(PC), A3
        e.w16(static_cast<uint16_t>(0x10000u - lea_pc));

        e.w16(0x2C78); e.w16(0x0004);  // MOVEA.L $4.W, A6 (SysBase)

        // Open dos.library now (DOS is running) and store DosBase in $F008(A3)
        e.w16(0x224B);                 // MOVEA.L A3, A1
        e.w16(0xD3FC); e.w32(static_cast<uint32_t>(off_dos_name));
        e.w16(0x4EAE); e.w16(0xFE68);  // OldOpenLibrary
        e.w16(0x224B);                 // MOVEA.L A3, A1
        e.w16(0xD3FC); e.w32(0x0000F008u);
        e.w16(0x2280);                 // MOVE.L D0, (A1)

        e.w16(0x93C9);                 // SUBA.L A1, A1
        e.w16(0x4EAE); e.w16(0xFEDA);  // JSR -$126(A6) (FindTask(0))
        e.w16(0x2A40);                 // MOVEA.L D0, A5 (Process*)
        e.w16(0x49ED); e.w16(0x005C);  // LEA $5C(A5), A4 (&pr_MsgPort)

        const size_t loop_top = e.pos();
        e.w16(0x204C);                 // MOVEA.L A4, A0
        e.w16(0x4EAE); e.w16(0xFE80);  // JSR -$180(A6) (WaitPort)
        e.w16(0x204C);                 // MOVEA.L A4, A0
        e.w16(0x4EAE); e.w16(0xFE8C);  // JSR -$174(A6) (GetMsg)
        e.w16(0x4A80);                 // TST.L D0
        const int16_t beq_disp = static_cast<int16_t>(loop_top - (e.pos() + 2u));
        e.w16(0x6700); e.w16(static_cast<uint16_t>(beq_disp));

        e.w16(0x2440);                 // MOVEA.L D0, A2 (Message*)
        e.w16(0x206A); e.w16(0x000A);  // MOVEA.L $0A(A2), A0 (mn_Node.ln_Name = DosPacket*)
        e.w16(0x2428); e.w16(0x0004);  // MOVE.L $04(A0), D2 (save caller reply port)
        e.w16(0x214C); e.w16(0x0004);  // MOVE.L A4, $04(A0) (dp_Port = &pr_MsgPort)

        // Trigger MMIO packet handler at $F010(A3)
        e.w16(0x224B);                 // MOVEA.L A3, A1
        e.w16(0xD3FC); e.w32(0x0000F010u);
        e.w16(0x2288);                 // MOVE.L A0, (A1)

        // Reply message to caller's reply port D2
        e.w16(0x2042);                 // MOVEA.L D2, A0
        e.w16(0x224A);                 // MOVEA.L A2, A1
        e.w16(0x4EAE); e.w16(0xFE92);  // JSR -$16E(A6) (PutMsg)

        const int16_t bra_disp = static_cast<int16_t>(loop_top - (e.pos() + 2u));
        e.w16(0x6000); e.w16(static_cast<uint16_t>(bra_disp));
    }

    // DiagEntry at 0x0120: (A0=boardBase, A2=diagArea, A3=configDev, A6=SysBase)
    {
        CodeEmitter e(rom_, 0x0120);
        e.w16(0x48E7); e.w16(0x3F3E);  // MOVEM.L D2-D7/A2-A6, -(A7)
        e.w16(0x2A48);                 // MOVEA.L A0, A5 (boardBase)
        e.w16(0x2E0B);                 // MOVE.L A3, D7 (save configDev)

        // Check if shared folder is enabled: $F000(A5) -> byte at $F003
        e.w16(0x204D);
        e.w16(0xD1FC); e.w32(0x0000F000u);
        e.w16(0x2010);                 // MOVE.L (A0), D0
        e.w16(0x6700);
        const size_t patch_done1 = e.pos();
        e.w16(0x0000);

        // Open expansion.library -> A3
        e.w16(0x224D);
        e.w16(0xD3FC); e.w32(static_cast<uint32_t>(off_exp_name));
        e.w16(0x4EAE); e.w16(0xFE68);  // OldOpenLibrary
        e.w16(0x4A80);
        e.w16(0x6700);
        const size_t patch_done2 = e.pos();
        e.w16(0x0000);
        e.w16(0x2640);                 // MOVEA.L D0, A3 (ExpansionBase)

        // AllocMem(16, MEMF_PUBLIC | MEMF_CLEAR) for 1-hunk SegList -> A4
        e.w16(0x7010);                 // MOVEQ #16, D0
        e.w16(0x223C); e.w32(0x00010001u);
        e.w16(0x4EAE); e.w16(0xFF3A);  // JSR -$C6(A6) (AllocMem)
        e.w16(0x4A80);
        e.w16(0x6700);
        const size_t patch_done3 = e.pos();
        e.w16(0x0000);
        e.w16(0x2840);                 // MOVEA.L D0, A4 (seg_mem)
        e.w16(0x28BC); e.w32(16u);     // MOVE.L #16, (A4)
        e.w16(0x42AC); e.w16(4);       // CLR.L 4(A4) (next_seg = 0)
        e.w16(0x397C); e.w16(0x4EF9); e.w16(8);  // MOVE.W #$4EF9, 8(A4) (JMP abs32)
        e.w16(0x200D);                 // MOVE.L A5, D0
        e.w16(0x0680); e.w32(0x0480u); // ADD.L #$0480, D0
        e.w16(0x2940); e.w16(10);      // MOVE.L D0, 10(A4)

        // Build 80-byte MakeDosNode parmPkt on stack
        e.w16(0x4FEF); e.w16(static_cast<uint16_t>(-80));
        e.w16(0x204F);                 // MOVEA.L A7, A0
        e.w16(0x7013);                 // MOVEQ #19, D0
        const size_t clr_loop = e.pos();
        e.w16(0x4298);                 // CLR.L (A0)+
        e.w16(0x51C8); e.w16(static_cast<uint16_t>(clr_loop - e.pos()));

        // parmPkt[0] = dosName ("MAC0")
        e.w16(0x200D); e.w16(0x0680); e.w32(static_cast<uint32_t>(off_mac0));
        e.w16(0x2E80);                 // MOVE.L D0, (A7)
        // parmPkt[4] = execName ("amigashared.device")
        e.w16(0x200D); e.w16(0x0680); e.w32(static_cast<uint32_t>(off_dev_name));
        e.w16(0x2F40); e.w16(4);       // MOVE.L D0, 4(A7)
        // parmPkt[16] = de_TableSize = 11, [20]=128 (SizeBlock), [28]=1 (Surfaces), [32]=1 (SecPerBlk), [36]=1 (BlkPerTrk), [60]=5 (NumBuffers)
        e.w16(0x700B); e.w16(0x2F40); e.w16(16);   // de_TableSize = 11
        e.w16(0x2F7C); e.w32(128u); e.w16(20);     // de_SizeBlock = 128
        e.w16(0x7001);
        e.w16(0x2F40); e.w16(28);                  // de_Surfaces = 1
        e.w16(0x2F40); e.w16(32);                  // de_SectorPerBlock = 1
        e.w16(0x2F40); e.w16(36);                  // de_BlocksPerTrack = 1
        e.w16(0x7005); e.w16(0x2F40); e.w16(60);   // de_NumBuffers = 5

        // Call MakeDosNode(A0=parmPkt) with A6=ExpansionBase
        e.w16(0x2F0E);                 // MOVE.L A6, -(A7)
        e.w16(0x2C4B);                 // MOVEA.L A3, A6
        e.w16(0x41EF); e.w16(4);       // LEA 4(A7), A0
        e.w16(0x4EAE); e.w16(0xFF70);  // JSR -$90(A6) (MakeDosNode)
        e.w16(0x2C5F);                 // MOVEA.L (A7)+, A6 (restore SysBase)
        e.w16(0x4A80);                 // TST.L D0
        e.w16(0x6700);
        const size_t patch_skip_add = e.pos();
        e.w16(0x0000);

        // Patch DeviceNode (D0 -> A2): dn_Startup = 0, dn_SegList, dn_GlobalVec = -1, dn_StackSize = 4096
        e.w16(0x2440);                 // MOVEA.L D0, A2
        e.w16(0x257C); e.w32(4096u); e.w16(0x0014);       // dn_StackSize = 4096
        e.w16(0x42AA); e.w16(0x001C);                     // CLR.L $1C(A2) (dn_Startup = 0)
        e.w16(0x200C); e.w16(0x5880); e.w16(0xE488);      // MOVE.L A4, D0; ADDQ.L #4, D0; LSR.L #2, D0
        e.w16(0x2540); e.w16(0x0020);                     // MOVE.L D0, $20(A2) (dn_SegList)
        e.w16(0x257C); e.w32(0xFFFFFFFFu); e.w16(0x0024); // MOVE.L #-1, $24(A2) (dn_GlobalVec)

        e.w16(0x2F0E);                 // MOVE.L A6, -(A7)
        e.w16(0x2C4B);                 // MOVEA.L A3, A6
        // AddBootNode(D0 = bootPri, D1 = 0, A0 = devNode, A1 = configDev)
        // bootPri = 10 when bootable, -10 when non-bootable (mounts in Workbench below DH0: pri 0)
        e.w16(bootable_ ? 0x700Au : 0x70F6u);  // MOVEQ #10 or #-10, D0
        e.w16(0x7200);                         // MOVEQ #0, D1
        e.w16(0x204A);                         // MOVEA.L A2, A0
        e.w16(0x2247);                         // MOVEA.L D7, A1 (configDev)
        e.w16(0x4EAE); e.w16(0xFFDC);          // JSR -$24(A6) (AddBootNode)
        e.w16(0x2C5F);                 // MOVEA.L (A7)+, A6

        const size_t skip_add_target = e.pos();
        e.patch16(patch_skip_add, static_cast<uint16_t>(skip_add_target - patch_skip_add));
        e.w16(0x4FEF); e.w16(80);      // ADDQ/LEA 80(A7), A7

        const size_t done_target = e.pos();
        e.patch16(patch_done1, static_cast<uint16_t>(done_target - patch_done1));
        e.patch16(patch_done2, static_cast<uint16_t>(done_target - patch_done2));
        e.patch16(patch_done3, static_cast<uint16_t>(done_target - patch_done3));
        e.w16(0x4CDF); e.w16(0x7CFC);  // MOVEM.L (A7)+, D2-D7/A2-A6
        e.w16(0x7001);                 // MOVEQ #1, D0
        e.w16(0x4E75);                 // RTS
    }
}

uint32_t SharedFolderDevice::alloc_lock(const std::filesystem::path& path, bool is_dir, uint32_t msg_port, Bus& bus) {
    for (size_t i = 0; i < kMaxLocks; ++i) {
        if (!locks_[i].used) {
            locks_[i].used = true;
            locks_[i].host_path = path;
            locks_[i].is_dir = is_dir;
            locks_[i].dir_entries.clear();
            locks_[i].dir_index = 0;

            const uint32_t addr = base_addr_ + kLocksBaseOffset + static_cast<uint32_t>(i) * kLockStructSize;
            const uint32_t vol_bptr = (base_addr_ + kVolumeNodeOffset) >> 2;
            write_be32_bus(bus, addr + 0x00u, 0u);  // fl_Link
            write_be32_bus(bus, addr + 0x04u, static_cast<uint32_t>(i + 1u));  // fl_Key
            write_be32_bus(bus, addr + 0x08u, 0xFFFFFFFEu);  // fl_Access = SHARED_LOCK (-2)
            write_be32_bus(bus, addr + 0x0Cu, msg_port);     // fl_Task
            write_be32_bus(bus, addr + 0x10u, vol_bptr);     // fl_Volume
            return addr >> 2;
        }
    }
    return 0u;
}

void SharedFolderDevice::free_lock(uint32_t lock_bptr) {
    if (lock_bptr == 0u) return;
    const uint32_t addr = lock_bptr << 2;
    const uint32_t base = base_addr_ + kLocksBaseOffset;
    if (addr < base) return;
    const uint32_t off = addr - base;
    if (off % kLockStructSize != 0u) return;
    const size_t idx = off / kLockStructSize;
    if (idx < kMaxLocks) {
        locks_[idx].used = false;
        locks_[idx].host_path.clear();
        locks_[idx].dir_entries.clear();
        locks_[idx].dir_index = 0;
    }
}

SharedFolderDevice::LockEntry* SharedFolderDevice::get_lock(uint32_t lock_bptr) {
    if (lock_bptr == 0u) return nullptr;
    const uint32_t addr = lock_bptr << 2;
    const uint32_t base = base_addr_ + kLocksBaseOffset;
    if (addr < base) return nullptr;
    const uint32_t off = addr - base;
    if (off % kLockStructSize != 0u) return nullptr;
    const size_t idx = off / kLockStructSize;
    if (idx >= kMaxLocks || !locks_[idx].used) return nullptr;
    return &locks_[idx];
}

std::filesystem::path SharedFolderDevice::resolve_amiga_path(uint32_t base_lock_bptr, const std::string& amiga_path) const {
    std::filesystem::path cur = root_canonical_;
    if (base_lock_bptr != 0u) {
        const uint32_t addr = base_lock_bptr << 2;
        const uint32_t base = base_addr_ + kLocksBaseOffset;
        if (addr >= base) {
            const size_t idx = (addr - base) / kLockStructSize;
            if (idx < kMaxLocks && locks_[idx].used) {
                cur = locks_[idx].host_path;
            }
        }
    }

    // Strip optional device/volume/assign prefix (e.g. "MAC0:", "Mac:", "C:", "DEVS:").
    // Only reset `cur` to root when no base_lock was provided (device/volume access),
    // or when the prefix explicitly names this device/volume; for AmigaDOS assigns
    // (`C:`, `DEVS:`, `LIBS:`, `S:`, etc.), AmigaDOS passes the assign's lock in
    // `base_lock_bptr` and expects resolution relative to that lock.
    std::string rel = amiga_path;
    const size_t colon = rel.find(':');
    if (colon != std::string::npos) {
        const std::string prefix = to_lower_ascii(rel.substr(0, colon));
        rel = rel.substr(colon + 1u);
        if (base_lock_bptr == 0u || prefix == "mac0" || prefix == to_lower_ascii(volume_name_)) {
            cur = root_canonical_;
        }
    }

    // Parse AmigaDOS path components (empty segment after '/' or leading '/' = parent dir!)
    size_t i = 0;
    while (i < rel.size()) {
        if (rel[i] == '/') {
            // Leading or consecutive '/' means parent directory in AmigaDOS
            if (cur != root_canonical_) {
                cur = cur.parent_path();
            }
            ++i;
            continue;
        }
        size_t next = rel.find('/', i);
        std::string part = (next == std::string::npos) ? rel.substr(i) : rel.substr(i, next - i);
        i = (next == std::string::npos) ? rel.size() : (next + 1u);

        if (part.empty() || part == ".") continue;
        if (part == "..") {
            if (cur != root_canonical_) cur = cur.parent_path();
            continue;
        }

        // Case-insensitive lookup inside `cur` for AmigaOS compatibility
        std::filesystem::path candidate = cur / part;
        std::error_code ec;
        if (!std::filesystem::exists(candidate, ec) && std::filesystem::is_directory(cur, ec)) {
            std::string lower_part = part;
            std::transform(lower_part.begin(), lower_part.end(), lower_part.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            for (const auto& entry : std::filesystem::directory_iterator(cur, ec)) {
                std::string ename = entry.path().filename().string();
                std::string elower = ename;
                std::transform(elower.begin(), elower.end(), elower.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (elower == lower_part) {
                    candidate = entry.path();
                    break;
                }
            }
        }
        cur = candidate;
    }

    // Clamp to root_canonical_
    std::error_code ec;
    auto norm = std::filesystem::weakly_canonical(cur, ec);
    if (!ec) {
        const auto root_str = root_canonical_.string();
        const auto norm_str = norm.string();
        if (norm == root_canonical_ ||
            (norm_str.size() > root_str.size() &&
             norm_str.rfind(root_str, 0) == 0 &&
             (root_str == "/" || norm_str[root_str.size()] == '/'))) {
            return norm;
        }
    }
    return {};
}

void SharedFolderDevice::fill_fib(uint32_t fib_addr, const std::filesystem::path& p, const std::string& name, Bus& bus) const {
    for (uint32_t i = 0; i < 260u; ++i) {
        bus.write8(fib_addr + i, 0u);
    }
    std::error_code ec;
    const bool is_dir = std::filesystem::is_directory(p, ec);
    const int32_t entry_type = is_dir ? 2 : -3;
    const uint32_t fsize = is_dir ? 0u : static_cast<uint32_t>(std::min<uintmax_t>(std::filesystem::file_size(p, ec), 0xFFFFFFFFu));
    const uint32_t blocks = (fsize + 511u) / 512u;

    write_be32_bus(bus, fib_addr + 0x00u, 1u);
    write_be32_bus(bus, fib_addr + 0x04u, static_cast<uint32_t>(entry_type));
    write_bstr_bus(bus, fib_addr + 0x08u, 108u, name);
    write_be32_bus(bus, fib_addr + 0x74u, 0u);  // RWED
    write_be32_bus(bus, fib_addr + 0x78u, static_cast<uint32_t>(entry_type));
    write_be32_bus(bus, fib_addr + 0x7Cu, fsize);
    write_be32_bus(bus, fib_addr + 0x80u, blocks);
    write_be32_bus(bus, fib_addr + 0x84u, 5000u);  // ds_Days
}

void SharedFolderDevice::fill_info_data(uint32_t info_addr, Bus& bus) const {
    const uint32_t vol_bptr = (base_addr_ + kVolumeNodeOffset) >> 2;
    write_be32_bus(bus, info_addr + 0x00u, 0u);          // id_NumSoftErrors
    write_be32_bus(bus, info_addr + 0x04u, 0u);          // id_UnitNumber
    write_be32_bus(bus, info_addr + 0x08u, read_only_ ? 80u : 82u); // ID_WRITE_PROTECTED / ID_VALIDATED
    write_be32_bus(bus, info_addr + 0x0Cu, 2097152u);    // id_NumBlocks (~1 GB)
    write_be32_bus(bus, info_addr + 0x10u, 524288u);     // id_NumBlocksUsed
    write_be32_bus(bus, info_addr + 0x14u, 512u);        // id_BytesPerBlock
    write_be32_bus(bus, info_addr + 0x18u, 0x444F5300u); // id_DiskType = DOS\0
    write_be32_bus(bus, info_addr + 0x1Cu, vol_bptr);    // id_VolumeNode
    write_be32_bus(bus, info_addr + 0x20u, 0u);          // id_InUse
}

void SharedFolderDevice::handle_packet(uint32_t pkt_addr, Bus& bus) {
    if (pkt_addr == 0u) return;

    const uint32_t msg_port = read_be32_bus(bus, pkt_addr + 0x04u);
    const int32_t type = static_cast<int32_t>(read_be32_bus(bus, pkt_addr + 0x08u));
    const uint32_t arg1 = read_be32_bus(bus, pkt_addr + 0x14u);
    const uint32_t arg2 = read_be32_bus(bus, pkt_addr + 0x18u);
    const uint32_t arg3 = read_be32_bus(bus, pkt_addr + 0x1Cu);
    const uint32_t arg4 = read_be32_bus(bus, pkt_addr + 0x20u);

    int32_t res1 = kDosFalse;
    int32_t res2 = 0;

    auto set_res = [&](int32_t r1, int32_t r2 = 0) {
        res1 = r1;
        res2 = r2;
    };

    activity_frames_ = 8;

    switch (type) {
        case kActionStartup: {
            const uint32_t dev_node = arg3 << 2;
            if (dev_node != 0u) {
                write_be32_bus(bus, dev_node + 0x08u, msg_port);  // dn_Task
            }
            // Initialize Volume DeviceList node in board_ram_
            const uint32_t vol_addr = base_addr_ + kVolumeNodeOffset;
            const uint32_t vol_bptr = vol_addr >> 2;
            const uint32_t name_addr = base_addr_ + kVolumeNameOffset;
            write_bstr_ram(&board_ram_[kVolumeNameOffset - kBoardRamOffset], 64u, volume_name_);

            write_be32_bus(bus, vol_addr + 0x04u, 2u);            // dl_Type = DLT_VOLUME
            write_be32_bus(bus, vol_addr + 0x08u, msg_port);      // dl_Task
            write_be32_bus(bus, vol_addr + 0x10u, 5000u);         // dl_VolumeDate
            write_be32_bus(bus, vol_addr + 0x20u, 0x444F5300u);   // dl_DiskType = DOS\0
            write_be32_bus(bus, vol_addr + 0x28u, name_addr >> 2);// dl_Name

            // Link Volume node into DosInfo->di_DevInfo so Workbench shows the volume icon
            if (dos_base_ != 0u) {
                const uint32_t root_node = read_be32_bus(bus, dos_base_ + 0x22u);
                if (root_node != 0u) {
                    const uint32_t dos_info = read_be32_bus(bus, root_node + 0x18u) << 2;
                    if (dos_info != 0u) {
                        const uint32_t old_head = read_be32_bus(bus, dos_info + 0x04u);
                        write_be32_bus(bus, vol_addr + 0x00u, old_head);
                        write_be32_bus(bus, dos_info + 0x04u, vol_bptr);
                    }
                }
            }
            set_res(kDosTrue, 0);
            break;
        }
        case kActionDie:
        case kActionFlush:
        case kActionSetProtect:
        case kActionSetDate:
        case kActionIsFilesystem:
            set_res(kDosTrue, 0);
            break;

        case kActionCurrentVolume:
            set_res(static_cast<int32_t>((base_addr_ + kVolumeNodeOffset) >> 2), 0);
            break;

        case kActionLocateObject: {
            const std::string name = read_bstr_bus(bus, arg2);
            const auto target = resolve_amiga_path(arg1, name);
            std::error_code ec;
            if (!std::filesystem::exists(target, ec)) {
                set_res(0, kErrObjectNotFound);
            } else {
                const bool is_dir = std::filesystem::is_directory(target, ec);
                const uint32_t lock = alloc_lock(target, is_dir, msg_port, bus);
                if (lock == 0u) {
                    set_res(0, kErrObjectInUse);
                } else {
                    set_res(static_cast<int32_t>(lock), 0);
                }
            }
            break;
        }
        case kActionFreeLock:
            free_lock(arg1);
            set_res(kDosTrue, 0);
            break;

        case kActionCopyDir: {
            if (arg1 == 0u) {
                const uint32_t lock = alloc_lock(root_canonical_, true, msg_port, bus);
                set_res(static_cast<int32_t>(lock), lock ? 0 : kErrObjectInUse);
            } else if (auto* le = get_lock(arg1)) {
                const uint32_t lock = alloc_lock(le->host_path, le->is_dir, msg_port, bus);
                set_res(static_cast<int32_t>(lock), lock ? 0 : kErrObjectInUse);
            } else {
                set_res(0, kErrInvalidLock);
            }
            break;
        }
        case kActionParent: {
            auto* le = get_lock(arg1);
            if (!le) {
                set_res(0, 0);
            } else if (le->host_path == root_canonical_) {
                set_res(0, 0);
            } else {
                const uint32_t lock = alloc_lock(le->host_path.parent_path(), true, msg_port, bus);
                set_res(static_cast<int32_t>(lock), 0);
            }
            break;
        }
        case kActionSameLock: {
            auto* l1 = get_lock(arg1);
            auto* l2 = get_lock(arg2);
            const auto p1 = l1 ? l1->host_path : root_canonical_;
            const auto p2 = l2 ? l2->host_path : root_canonical_;
            set_res((p1 == p2) ? kDosTrue : kDosFalse, 0);
            break;
        }
        case kActionExamineObject: {
            std::filesystem::path p = root_canonical_;
            std::string name = volume_name_;
            if (arg1 != 0u) {
                auto* le = get_lock(arg1);
                if (!le) {
                    set_res(0, kErrInvalidLock);
                    break;
                }
                p = le->host_path;
                if (p != root_canonical_) {
                    name = p.filename().string();
                }
                if (le->is_dir) {
                    le->dir_entries.clear();
                    std::error_code ec;
                    for (const auto& entry : std::filesystem::directory_iterator(p, ec)) {
                        const std::string fn = entry.path().filename().string();
                        if (!fn.empty() && fn[0] == '.') continue;
                        le->dir_entries.push_back(entry);
                    }
                    std::sort(le->dir_entries.begin(), le->dir_entries.end(),
                              [](const auto& a, const auto& b) {
                                  return a.path().filename().string() < b.path().filename().string();
                              });
                    le->dir_index = 0;
                }
            }
            fill_fib(arg2 << 2, p, name, bus);
            set_res(kDosTrue, 0);
            break;
        }
        case kActionExamineNext: {
            auto* le = get_lock(arg1);
            if (!le || !le->is_dir) {
                set_res(0, kErrNoMoreEntries);
                break;
            }
            if (le->dir_index >= le->dir_entries.size()) {
                set_res(0, kErrNoMoreEntries);
                break;
            }
            const auto& entry = le->dir_entries[le->dir_index++];
            fill_fib(arg2 << 2, entry.path(), entry.path().filename().string(), bus);
            set_res(kDosTrue, 0);
            break;
        }
        case kActionCreateDir: {
            if (read_only_) {
                set_res(0, 214);
                break;
            }
            const std::string name = read_bstr_bus(bus, arg2);
            const auto target = resolve_amiga_path(arg1, name);
            std::error_code ec;
            if (target.empty()) {
                set_res(0, kErrDirNotFound);
            } else if (std::filesystem::exists(target, ec)) {
                set_res(0, kErrObjectExists);
            } else if (std::filesystem::create_directories(target, ec)) {
                const uint32_t lock = alloc_lock(target, true, msg_port, bus);
                set_res(static_cast<int32_t>(lock), 0);
            } else {
                set_res(0, kErrDirNotFound);
            }
            break;
        }
        case kActionDeleteObject: {
            if (read_only_) {
                set_res(0, 214);
                break;
            }
            const std::string name = read_bstr_bus(bus, arg2);
            const auto target = resolve_amiga_path(arg1, name);
            std::error_code ec;
            if (target.empty() || target == root_canonical_ || !std::filesystem::exists(target, ec)) {
                set_res(0, kErrObjectNotFound);
            } else if (std::filesystem::remove(target, ec)) {
                set_res(kDosTrue, 0);
            } else {
                set_res(0, kErrObjectInUse);
            }
            break;
        }
        case kActionRenameObject: {
            if (read_only_) {
                set_res(0, 214);
                break;
            }
            const auto src = resolve_amiga_path(arg1, read_bstr_bus(bus, arg2));
            const auto dst = resolve_amiga_path(arg3, read_bstr_bus(bus, arg4));
            std::error_code ec;
            if (src.empty() || dst.empty()) {
                set_res(kDosFalse, kErrObjectNotFound);
            } else {
                std::filesystem::rename(src, dst, ec);
                set_res(ec ? kDosFalse : kDosTrue, ec ? kErrObjectNotFound : 0);
            }
            break;
        }
        case kActionDiskInfo:
            fill_info_data(arg1 << 2, bus);
            set_res(kDosTrue, 0);
            break;
        case kActionInfo:
            fill_info_data(arg2 << 2, bus);
            set_res(kDosTrue, 0);
            break;

        case kActionFindInput:
        case kActionFindOutput:
        case kActionFindUpdate: {
            const uint32_t fh_addr = arg1 << 2;
            const std::string name = read_bstr_bus(bus, arg3);
            const auto target = resolve_amiga_path(arg2, name);
            std::error_code ec;
            if (std::filesystem::is_directory(target, ec)) {
                set_res(kDosFalse, kErrObjectNotFound);
                break;
            }
            if (type != kActionFindInput && read_only_) {
                set_res(kDosFalse, 214); // ERROR_DISK_WRITE_PROTECTED
                break;
            }
            auto of = std::make_unique<OpenFile>();
            of->host_path = target;
            if (type == kActionFindInput) {
                of->stream.open(target, std::ios::binary | std::ios::in);
                of->writable = false;
            } else if (type == kActionFindOutput) {
                of->stream.open(target, std::ios::binary | std::ios::out | std::ios::trunc);
                of->writable = true;
                of->write_only = true;
            } else {
                if (!std::filesystem::exists(target, ec)) {
                    std::ofstream create_empty(target, std::ios::binary);
                }
                of->stream.open(target, std::ios::binary | std::ios::in | std::ios::out);
                of->writable = true;
            }
            if (!of->stream.is_open()) {
                set_res(kDosFalse, kErrObjectNotFound);
                break;
            }
            const uint32_t fid = next_file_id_++;
            open_files_[fid] = std::move(of);
            write_be32_bus(bus, fh_addr + 0x24u, fid);  // fh_Arg1
            set_res(kDosTrue, 0);
            break;
        }
        case kActionEnd:
            open_files_.erase(arg1);
            set_res(kDosTrue, 0);
            break;

        case kActionRead: {
            auto it = open_files_.find(arg1);
            if (it == open_files_.end()) {
                set_res(-1, kErrInvalidLock);
                break;
            }
            const uint32_t len = arg3;
            uint8_t tmp[65536];
            uint32_t total_got = 0;
            uint32_t phys_page = 0;
            it->second->stream.clear();
            while (total_got < len) {
                const uint32_t chunk = std::min<uint32_t>(len - total_got, sizeof(tmp));
                it->second->stream.read(reinterpret_cast<char*>(tmp), static_cast<std::streamsize>(chunk));
                const auto got = static_cast<uint32_t>(it->second->stream.gcount());
                for (uint32_t i = 0; i < got; ++i) {
                    const uint32_t la = arg2 + total_got + i;
                    if ((total_got + i) == 0u || (la & 0xFFFu) == 0u) {
                        phys_page = bus.translate_dma_addr(la & ~0xFFFu, true);
                    }
                    bus.write8(phys_page | (la & 0xFFFu), tmp[i]);
                }
                total_got += got;
                if (got < chunk) break;
            }
            set_res(static_cast<int32_t>(total_got), 0);
            break;
        }
        case kActionWrite: {
            auto it = open_files_.find(arg1);
            if (it == open_files_.end() || !it->second->writable) {
                set_res(-1, kErrInvalidLock);
                break;
            }
            const uint32_t len = arg3;
            uint8_t tmp[65536];
            uint32_t done = 0;
            uint32_t phys_page = 0;
            it->second->stream.clear();
            bool ok = true;
            while (done < len) {
                const uint32_t chunk = std::min<uint32_t>(len - done, sizeof(tmp));
                for (uint32_t i = 0; i < chunk; ++i) {
                    const uint32_t la = arg2 + done + i;
                    if ((done + i) == 0u || (la & 0xFFFu) == 0u) {
                        phys_page = bus.translate_dma_addr(la & ~0xFFFu, false);
                    }
                    tmp[i] = bus.read8(phys_page | (la & 0xFFFu));
                }
                it->second->stream.write(reinterpret_cast<const char*>(tmp), static_cast<std::streamsize>(chunk));
                if (!it->second->stream.good()) {
                    ok = false;
                    break;
                }
                done += chunk;
            }
            it->second->stream.flush();
            set_res((ok && it->second->stream.good()) ? static_cast<int32_t>(len) : -1, 0);
            break;
        }
        case kActionSeek: {
            auto it = open_files_.find(arg1);
            if (it == open_files_.end()) {
                set_res(-1, kErrSeekError);
                break;
            }
            auto& st = it->second->stream;
            st.clear();
            const std::streamoff old_pos = it->second->write_only ? st.tellp() : st.tellg();
            const int32_t offset = static_cast<int32_t>(arg2);
            const int32_t mode = static_cast<int32_t>(arg3);
            std::ios::seekdir dir = std::ios::cur;
            if (mode == -1) dir = std::ios::beg;
            else if (mode == 1) dir = std::ios::end;
            if (!it->second->write_only) {
                st.seekg(offset, dir);
            }
            if (it->second->writable) {
                st.seekp(offset, dir);
            }
            if (st.fail()) {
                st.clear();
                set_res(-1, kErrSeekError);
            } else {
                set_res(static_cast<int32_t>(old_pos), 0);
            }
            break;
        }
        default:
            set_res(kDosFalse, kErrActionNotKnown);
            break;
    }

    write_be32_bus(bus, pkt_addr + 0x0Cu, static_cast<uint32_t>(res1));
    write_be32_bus(bus, pkt_addr + 0x10u, static_cast<uint32_t>(res2));
    bus.invalidate_dcache();
}

}  // namespace amiga
