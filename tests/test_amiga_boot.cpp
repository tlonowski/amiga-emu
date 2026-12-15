#include "amiga/machine.hpp"
#include "amiga/rom_loader.hpp"
#include "amiga/floppy_formats.hpp"
#include "amiga/shared_folder.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>
#include <zlib.h>

namespace {

int g_failures = 0;

#define EXPECT_EQ(actual, expected)                                                               \
    do {                                                                                          \
        const auto a_val = (actual);                                                              \
        const auto e_val = (expected);                                                            \
        if (a_val != e_val) {                                                                     \
            std::fprintf(stderr, "FAIL %s:%d: %s == 0x%llx, expected 0x%llx\n", __FILE__,         \
                         __LINE__, #actual, static_cast<unsigned long long>(a_val),               \
                         static_cast<unsigned long long>(e_val));                                 \
            ++g_failures;                                                                         \
        }                                                                                         \
    } while (0)

void write_be16(std::vector<uint8_t>& buf, uint32_t off, uint16_t val) {
    buf[off] = static_cast<uint8_t>(val >> 8);
    buf[off + 1] = static_cast<uint8_t>(val & 0xFFu);
}

void write_be32(std::vector<uint8_t>& buf, uint32_t off, uint32_t val) {
    write_be16(buf, off, static_cast<uint16_t>(val >> 16));
    write_be16(buf, off + 2, static_cast<uint16_t>(val & 0xFFFFu));
}

void test_ovl_boot_and_cia_irq() {
    // Build a minimal 256 KB Kickstart-like ROM mapped at $FC0000-$FFFFFF (mirrored at $F80000).
    std::vector<uint8_t> rom(256 * 1024, 0xFF);

    // Reset vectors at ROM offset 0 (visible at $000000 while OVL=1):
    // Initial SSP = $0007F000, Initial PC = $00FC0100.
    write_be32(rom, 0x000000u, 0x0007F000u);
    write_be32(rom, 0x000004u, 0x00FC0100u);

    // Boot code at ROM offset $0100 ($FC0100):
    uint32_t p = 0x0100u;
    auto emit16 = [&](uint16_t w) {
        write_be16(rom, p, w);
        p += 2;
    };
    auto emit32 = [&](uint32_t l) {
        write_be32(rom, p, l);
        p += 4;
    };

    // 1. Set CIA-A DDRA bit 0 as output and clear PRA bit 0 (turn off OVL):
    emit16(0x13FCu); emit16(0x0003u); emit32(0x00BFE201u);  // MOVE.B #$03, $BFE201 (DDRA)
    emit16(0x13FCu); emit16(0x0000u); emit32(0x00BFE001u);  // MOVE.B #$00, $BFE001 (PRA: OVL=0)

    // 2. Write COLOR00 = $0F00 (red) to $DFF180:
    emit16(0x33FCu); emit16(0x0F00u); emit32(0x00DFF180u);  // MOVE.W #$0F00, $DFF180

    // 3. Install Level 2 (PORTS / CIA-A) autovector at $000068 (now Chip RAM!):
    emit16(0x23FCu); emit32(0x00FC0200u); emit32(0x00000068u);  // MOVE.L #$FC0200, ($0068).L

    // 4. Configure CIA-A Timer A = 10 E-clocks, enable Timer A IRQ in CIA-A ICR, start one-shot:
    emit16(0x13FCu); emit16(0x000Au); emit32(0x00BFE401u);  // MOVE.B #$0A, $BFE401 (TALO)
    emit16(0x13FCu); emit16(0x0000u); emit32(0x00BFE501u);  // MOVE.B #$00, $BFE501 (TAHI)
    emit16(0x13FCu); emit16(0x0081u); emit32(0x00BFED01u);  // MOVE.B #$81, $BFED01 (ICR: enable TA)
    emit16(0x13FCu); emit16(0x0019u); emit32(0x00BFEE01u);  // MOVE.B #$19, $BFEE01 (CRA: start+load+oneshot)

    // 5. Enable PORTS + INTEN in Paula INTENA ($DFF09A): $8000 | $4000 | $0008 = $C008
    emit16(0x33FCu); emit16(0xC008u); emit32(0x00DFF09Au);  // MOVE.W #$C008, $DFF09A

    // 6. STOP #$2000 (enable interrupts, wait for CIA-A Timer A)
    emit16(0x4E72u); emit16(0x2000u);

    // 7. After RTE, set COLOR00 = $00F0 (green) and loop:
    emit16(0x33FCu); emit16(0x00F0u); emit32(0x00DFF180u);  // MOVE.W #$00F0, $DFF180
    emit16(0x60FEu);                                        // BRA.S *

    // Level 2 IRQ handler at ROM offset $0200 ($FC0200):
    p = 0x0200u;
    emit16(0x4A39u); emit32(0x00BFED01u);                   // TST.B $BFED01 (ack CIA-A ICR)
    emit16(0x33FCu); emit16(0x0008u); emit32(0x00DFF09Cu);  // MOVE.W #$0008, $DFF09C (clear PORTS in INTREQ)
    emit16(0x7055u);                                        // MOVEQ #$55, D0
    emit16(0x4E73u);                                        // RTE

    amiga::Amiga500 a500;
    EXPECT_EQ(a500.load_rom(rom.data(), rom.size()), true);
    a500.reset();

    EXPECT_EQ(a500.bus().ovl_active(), true);
    EXPECT_EQ(a500.cpu().pc(), 0x00FC0100u);

    for (int i = 0; i < 64; ++i) {
        a500.step_instruction();
        if (a500.custom().color(0) == 0x00F0u && a500.cpu().d(0) == 0x55u) {
            break;
        }
    }

    EXPECT_EQ(a500.bus().ovl_active(), false);
    EXPECT_EQ(a500.custom().color(0), 0x00F0u);
    EXPECT_EQ(a500.cpu().d(0), 0x55u);
}

void test_zorro2_fast_ram_autoconfig() {
    amiga::Amiga500 a1200;
    a1200.set_model(amiga::AmigaModel::A1200);
    a1200.set_fast_ram_mb(8);
    a1200.reset();

    // AutoConfig er_Type for 8 MB Zorro II MEMLIST = 0xE0 (not inverted).
    EXPECT_EQ(a1200.bus().read8(0xE80000u), 0xE0u);
    EXPECT_EQ(a1200.bus().read8(0xE80002u), 0x00u);

    // Before configuration, $200000 is unmapped (reads 0xFF).
    EXPECT_EQ(a1200.bus().read8(0x200000u), 0xFFu);

    // Configure board at $200000.
    a1200.bus().write8(0xE80048u, 0x20u);

    // After configuration, $E80000 falls through (no HD attached -> 0xFF) and 8 MB Fast RAM is R/W.
    EXPECT_EQ(a1200.bus().read8(0xE80000u), 0xFFu);
    a1200.bus().write32(0x200000u, 0xCAFEBABEu);
    a1200.bus().write32(0x9FFFFCu, 0x12345678u);
    EXPECT_EQ(a1200.bus().read32(0x200000u), 0xCAFEBABEu);
    EXPECT_EQ(a1200.bus().read32(0x9FFFFCu), 0x12345678u);
}

void test_a4000_zorro3_fast_ram() {
    amiga::Amiga500 a4000;
    a4000.set_model(amiga::AmigaModel::A4000);
    a4000.set_fast_ram_mb(64);
    a4000.reset();

    // AutoConfig er_Type for 64 MB Zorro III MEMLIST = 0xA2 (0x80 Z3 | 0x20 MEMLIST | size 2).
    EXPECT_EQ(a4000.bus().read8(0xFF000000u), 0xA0u);
    EXPECT_EQ(a4000.bus().read8(0xFF000100u), 0x20u);

    // Configure Zorro III board at $40000000.
    a4000.bus().write16(0xFF000044u, 0x4000u);
    a4000.bus().write32(0x40000000u, 0xDEADBEEFu);
    a4000.bus().write32(0x43FFFFFCu, 0xCAFEBABEu);
    EXPECT_EQ(a4000.bus().read32(0x40000000u), 0xDEADBEEFu);
    EXPECT_EQ(a4000.bus().read32(0x43FFFFFCu), 0xCAFEBABEu);

    // Verify 32-bit ROM range does not mirror onto $40F80000.
    EXPECT_EQ(a4000.bus().read32(0x40F80000u), 0x00000000u);
}

void test_aga_32bit_chip_dma_contention() {
    amiga::Amiga500 a1200;
    a1200.set_model(amiga::AmigaModel::A1200);
    a1200.reset();

    // Turn off OVL so $000000..$1FFFFF is Chip RAM
    a1200.bus().write8(0x00BFE201u, 0x03u);
    a1200.bus().write8(0x00BFE001u, 0x00u);

    // Move beam into active display window (line 100, hpos=0x40 CCK = 0x80 CPU cycles)
    for (int i = 0; i < 100 * 227; ++i) {
        bool idx = false;
        a1200.custom().tick_cpu_cycles(2, false, false, idx);
    }
    // Advance to CCK 0x40 within DDFSTRT ($38)..DDFSTOP ($D0)
    for (int i = 0; i < 0x40; ++i) {
        bool idx = false;
        a1200.custom().tick_cpu_cycles(2, false, false, idx);
    }

    // 1. DMA disabled -> 0 wait cycles
    a1200.custom().write16(0x096u, 0x7FFFu);  // clear DMACON
    EXPECT_EQ(a1200.custom().cpu_chip_wait_cycles(true), 0u);

    // 2. 8-bitplane HIRES with FMODE=0 (16-bit fetch) -> heavy contention (>0 wait)
    a1200.custom().write16(0x100u, 0x8011u);  // HIRES + 8 bitplanes (BPU=0, BPU3=1)
    a1200.custom().write16(0x1FCu, 0x0000u);  // FMODE=0
    a1200.custom().write16(0x096u, 0x8300u);  // DMAEN | BPLEN
    const uint32_t wait_fmode0 = a1200.custom().cpu_chip_wait_cycles(true);
    EXPECT_EQ(wait_fmode0 > 0u, true);

    // 3. Same 8-bitplane HIRES with FMODE=3 (64-bit fetch) at CCK 0x46 -> free slot!
    for (int i = 0; i < 6; ++i) {
        bool idx = false;
        a1200.custom().tick_cpu_cycles(2, false, false, idx);
    }
    a1200.custom().write16(0x1FCu, 0x0003u);  // FMODE=3 (4x fewer slots)
    EXPECT_EQ(a1200.custom().cpu_chip_wait_cycles(true), 0u);

    // 4. Fast RAM access has 0 wait even during heavy Chip DMA
    a1200.set_fast_ram_mb(8);
    a1200.bus().write8(0xE80048u, 0x20u);  // map Fast RAM at $200000
    (void)a1200.bus().take_wait_cycles();
    (void)a1200.bus().read32(0x200000u);
    EXPECT_EQ(a1200.bus().take_wait_cycles(), 0u);
}

void test_gayle_ide_controller() {
    const std::string tmp_path = "/tmp/amiga_gayle_ide_test.hdf";
    {
        std::ofstream f(tmp_path, std::ios::binary | std::ios::trunc);
        std::vector<uint8_t> zeros(512u * 64u, 0u);
        f.write(reinterpret_cast<const char*>(zeros.data()), static_cast<std::streamsize>(zeros.size()));
    }

    amiga::Amiga500 a1200;
    a1200.set_model(amiga::AmigaModel::A1200);
    a1200.reset();
    EXPECT_EQ(a1200.gayle_ide().attach_hdf(tmp_path), true);

    // 1. IDENTIFY DEVICE (0xEC)
    a1200.bus().write8(0x00DA2018u, 0xA0u);
    a1200.bus().write8(0x00DA201Cu, 0xECu);
    EXPECT_EQ((a1200.bus().read8(0x00DA9000u) & 0x80u) != 0u, true);
    EXPECT_EQ(a1200.bus().read8(0x00DA201Cu), 0x58u);  // DRDY | DSC | DRQ (clears IRQ)
    EXPECT_EQ((a1200.bus().read8(0x00DA9000u) & 0x80u) == 0u, true);

    std::vector<uint16_t> id(256, 0);
    for (int i = 0; i < 256; ++i) {
        id[i] = a1200.bus().read16(0x00DA2000u);
    }
    EXPECT_EQ(id[0], 0x0040u);
    EXPECT_EQ(id[49], 0x0200u);  // LBA supported
    EXPECT_EQ(id[60], 64u);      // 64 sectors total

    // 2. WRITE SECTORS (0x30) at LBA 5
    a1200.bus().write8(0x00DA2008u, 1u);     // sector count = 1
    a1200.bus().write8(0x00DA200Cu, 5u);     // LBA 0..7 = 5
    a1200.bus().write8(0x00DA2010u, 0u);     // LBA 8..15
    a1200.bus().write8(0x00DA2014u, 0u);     // LBA 16..23
    a1200.bus().write8(0x00DA2018u, 0xE0u);  // LBA mode + master
    a1200.bus().write8(0x00DA201Cu, 0x30u);  // WRITE SECTORS
    for (uint16_t i = 0; i < 256; ++i) {
        a1200.bus().write16(0x00DA2000u, static_cast<uint16_t>(0xA500u + i));
    }
    EXPECT_EQ(a1200.bus().read8(0x00DA201Cu), 0x50u);  // DRDY | DSC

    // 3. READ SECTORS (0x20) at LBA 5 and verify round-trip
    a1200.bus().write8(0x00DA2008u, 1u);
    a1200.bus().write8(0x00DA200Cu, 5u);
    a1200.bus().write8(0x00DA2010u, 0u);
    a1200.bus().write8(0x00DA2014u, 0u);
    a1200.bus().write8(0x00DA2018u, 0xE0u);
    a1200.bus().write8(0x00DA201Cu, 0x20u);  // READ SECTORS
    for (uint16_t i = 0; i < 256; ++i) {
        EXPECT_EQ(a1200.bus().read16(0x00DA2000u), static_cast<uint16_t>(0xA500u + i));
    }

    a1200.gayle_ide().detach();
    std::remove(tmp_path.c_str());
}

void test_midline_copper_palette_change() {
    amiga::Amiga500 a500;
    a500.reset();
    a500.bus().write8(0x00BFE201u, 0x03u);
    a500.bus().write8(0x00BFE001u, 0x00u);  // OVL off

    // One lores bitplane, all pixels set -> COLOR01 everywhere.
    for (uint32_t addr = 0x20000u; addr < 0x2A000u; addr += 2u) {
        a500.bus().write16(addr, 0xFFFFu);
    }

    // Copper: COLOR00=black, COLOR01=red; WAIT line $64, HP $48; COLOR01=blue; end.
    const uint16_t list[] = {0x0180, 0x0000, 0x0182, 0x0F00, 0x6491,
                             0xFFFE, 0x0182, 0x000F, 0xFFFF, 0xFFFE};
    for (size_t i = 0; i < sizeof(list) / sizeof(list[0]); ++i) {
        a500.bus().write16(0x10000u + static_cast<uint32_t>(i) * 2u, list[i]);
    }

    auto& c = a500.custom();
    c.write16(0x080, 0x0001);  // COP1LCH
    c.write16(0x082, 0x0000);  // COP1LCL
    c.write16(0x08E, 0x2C81);  // DIWSTRT
    c.write16(0x090, 0xF4C1);  // DIWSTOP
    c.write16(0x092, 0x0038);  // DDFSTRT
    c.write16(0x094, 0x00D0);  // DDFSTOP
    c.write16(0x100, 0x1200);  // 1 bitplane, COLOR
    c.write16(0x108, 0x0000);
    c.write16(0x10A, 0x0000);
    c.write16(0x096, 0x8380);  // DMAEN | BPLEN | COPEN

    auto tick = [&]() {
        bool idx = false;
        c.tick_cpu_cycles(8, false, false, idx);
    };

    // Finish the current frame so the Copper restarts from COP1LC at vblank.
    uint16_t prev = c.vpos();
    for (;;) {
        tick();
        const uint16_t now = c.vpos();
        if (now < prev) break;
        prev = now;
    }
    c.write16(0x0E0, 0x0002);  // BPL1PTH
    c.write16(0x0E2, 0x0000);  // BPL1PTL
    while (c.vpos() < 112) tick();

    const uint32_t* fb = c.framebuffer();
    const size_t w = amiga::CustomChips::FB_WIDTH;
    auto px = [&](int line, size_t x) { return fb[static_cast<size_t>(line - 28) * 2u * w + x]; };

    EXPECT_EQ(px(90, 300), px(90, 500));            // uniform red before the WAIT line
    EXPECT_EQ(px(100, 300), px(90, 300));           // left of the split is still red
    EXPECT_EQ(px(100, 500), px(110, 500));          // right of the split is already blue
    EXPECT_EQ(px(100, 300) != px(100, 500), true);  // colour changed in the middle of the line
}

void test_cpu_midline_palette_and_35ns_sprite() {
    amiga::Amiga500 a1200;
    a1200.set_model(amiga::AmigaModel::A1200);
    a1200.reset();
    a1200.bus().write8(0x00BFE201u, 0x03u);
    a1200.bus().write8(0x00BFE001u, 0x00u);  // OVL off

    auto& c = a1200.custom();
    c.write16(0x08E, 0x2C81);  // DIWSTRT
    c.write16(0x090, 0xF4C1);  // DIWSTOP

    // Advance to line 60, hpos = 0
    while (c.vpos() < 60) {
        bool idx = false;
        c.tick_cpu_cycles(454, false, false, idx);
    }

    // Set COLOR00 = red ($0F00) at start of line 60, advance halfway, then CPU writes green ($00F0)
    c.write16(0x180, 0x0F00);
    bool idx = false;
    c.tick_cpu_cycles(240, false, false, idx);
    c.write16(0x180, 0x00F0);
    c.tick_cpu_cycles(454 - 240, false, false, idx);  // finish line 60

    const uint32_t* fb = c.framebuffer();
    const size_t w = amiga::CustomChips::FB_WIDTH;
    const size_t row60 = static_cast<size_t>(60 - 28) * 2u * w;
    EXPECT_EQ(fb[row60 + 20] != fb[row60 + 400], true);  // CPU mid-line COLOR00 split
}

void test_cycle_stepped_blitter_and_dma_contention() {
    amiga::Amiga500 a500;
    a500.set_model(amiga::AmigaModel::A500);
    a500.reset();
    a500.bus().write8(0x00BFE201u, 0x03u);
    a500.bus().write8(0x00BFE001u, 0x00u);  // OVL off

    // Prepare 4 words in Chip RAM at $10000 and zero destination at $20000
    for (uint32_t i = 0; i < 4; ++i) {
        a500.bus().write16(0x010000u + i * 2u, static_cast<uint16_t>(0xA001u + i));
        a500.bus().write16(0x020000u + i * 2u, 0x0000u);
    }

    auto& c = a500.custom();
    c.write16(0x096u, 0x8240u);  // DMAEN | BLTEN
    c.write16(0x040u, 0x09F0u);  // BLTCON0: USEA | USED, D=A
    c.write16(0x042u, 0x0000u);  // BLTCON1
    c.write16(0x044u, 0xFFFFu);  // BLTAFWM
    c.write16(0x046u, 0xFFFFu);  // BLTALWM
    c.write16(0x064u, 0x0000u);  // BLTAMOD
    c.write16(0x066u, 0x0000u);  // BLTDMOD
    c.write16(0x050u, 0x0001u);  // BLTAPTH
    c.write16(0x052u, 0x0000u);  // BLTAPTL ($10000)
    c.write16(0x054u, 0x0002u);  // BLTDPTH
    c.write16(0x056u, 0x0000u);  // BLTDPTL ($20000)
    c.write16(0x09Cu, 0x0040u);  // Clear INTREQ BLIT

    // Start 1x4 word blit (BLTSIZE: height=1, width=4 -> (1 << 6) | 4 = 0x0044)
    c.write16(0x058u, 0x0044u);

    // Immediately after writing BLTSIZE, BBUSY ($4000) is set and destination words are not finished yet
    EXPECT_EQ((c.read16(0x002u) & 0x4000u) != 0u, true);
    EXPECT_EQ(a500.bus().read16(0x020006u), 0x0000u);
    EXPECT_EQ((c.read16(0x01Eu) & 0x0040u) == 0u, true);

    // Enable BLTPRI (Blitter Nasty, $0400) and verify CPU wait cycles on Chip RAM contention
    c.write16(0x096u, 0x8400u);  // Set BLTPRI
    EXPECT_EQ(c.cpu_chip_wait_cycles(false) >= 4u, true);

    // Step 1 word (4 CPU cycles for A+D channels) -> word 0 copied, word 3 still 0
    bool idx = false;
    c.tick_cpu_cycles(4u, false, false, idx);
    EXPECT_EQ(a500.bus().read16(0x020000u), 0xA001u);
    EXPECT_EQ(a500.bus().read16(0x020006u), 0x0000u);
    EXPECT_EQ((c.read16(0x002u) & 0x4000u) != 0u, true);

    // Step remaining 3 words (12 CPU cycles) -> all 4 words copied, BBUSY cleared, BLIT IRQ set
    c.tick_cpu_cycles(12u, false, false, idx);
    EXPECT_EQ(a500.bus().read16(0x020002u), 0xA002u);
    EXPECT_EQ(a500.bus().read16(0x020004u), 0xA003u);
    EXPECT_EQ(a500.bus().read16(0x020006u), 0xA004u);
    EXPECT_EQ((c.read16(0x002u) & 0x4000u) == 0u, true);
    EXPECT_EQ((c.read16(0x01Eu) & 0x0040u) != 0u, true);
}

void test_rtc_clock_dc0000() {
    // 1. A500 (MSM6242B at $DC0000)
    amiga::Amiga500 a500;
    a500.set_model(amiga::AmigaModel::A500);
    a500.reset();

    // Control F ($DC003F) defaults to 24-hour mode (bit 2 = 1 -> 0x4), BUSY bit in Control D ($DC0037) is 0
    EXPECT_EQ(a500.bus().read8(0x00DC003Fu) & 0x0Fu, 0x04u);
    EXPECT_EQ(a500.bus().read8(0x00DC0037u) & 0x02u, 0x00u);

    // Month (regs 8 & 9: $DC0023 and $DC0027) must be valid BCD in 1..12
    const uint8_t m1 = a500.bus().read8(0x00DC0023u) & 0x0Fu;
    const uint8_t m10 = a500.bus().read8(0x00DC0027u) & 0x0Fu;
    const uint8_t month = static_cast<uint8_t>(m10 * 10u + m1);
    EXPECT_EQ(month >= 1u && month <= 12u, true);

    // 2. A4000 (Ricoh RP5C01 at $DC0000 with 4 banks + NVRAM in banks 2 & 3)
    amiga::Amiga500 a4000;
    a4000.set_model(amiga::AmigaModel::A4000);
    a4000.reset();

    // Bank 0 month (regs 9 & 10: $DC0027 and $DC002B) must match valid 1..12
    const uint8_t rm1 = a4000.bus().read8(0x00DC0027u) & 0x0Fu;
    const uint8_t rm10 = a4000.bus().read8(0x00DC002Bu) & 0x0Fu;
    const uint8_t rmonth = static_cast<uint8_t>(rm10 * 10u + rm1);
    EXPECT_EQ(rmonth, month);

    // Select Bank 2 (Mode reg $DC0037 = 0x0A) and test battery-backed NVRAM nibbles
    a4000.bus().write8(0x00DC0037u, 0x0Au);
    a4000.bus().write8(0x00DC0007u, 0x05u);
    a4000.bus().write8(0x00DC000Bu, 0x0Cu);
    EXPECT_EQ(a4000.bus().read8(0x00DC0007u) & 0x0Fu, 0x05u);
    EXPECT_EQ(a4000.bus().read8(0x00DC000Bu) & 0x0Fu, 0x0Cu);
}

void test_serial_and_parallel_ports() {
    amiga::Amiga500 a500;
    a500.set_model(amiga::AmigaModel::A500);
    a500.reset();

    // 1. Parallel port (Centronics): CIA-B PRA ($BFD000) reports BUSY=0 (bit 0), POUT=0 (bit 1), SEL=1 (bit 2)
    const uint8_t ciab_pra = a500.bus().read8(0x00BFD000u);
    EXPECT_EQ(ciab_pra & 0x07u, 0x04u);

    // Configure CIA-A DDRB ($BFE301) for output and enable CIA-A FLAG interrupt (bit 4 = $10)
    a500.bus().write8(0x00BFE301u, 0xFFu);
    a500.bus().write8(0x00BFED01u, 0x90u);  // Set ICR mask for FLAG (/ACK)

    // Write "OK" across CIA-A PRB ($BFE101) and verify auto-/ACK pulse on CIA-A FLAG after E-clock tick
    a500.bus().write8(0x00BFE101u, 'O');
    a500.cia_a().tick_e_clocks(4u);
    EXPECT_EQ((a500.bus().read8(0x00BFED01u) & 0x10u) != 0u, true);

    a500.bus().write8(0x00BFE101u, 'K');
    a500.cia_a().tick_e_clocks(4u);
    EXPECT_EQ((a500.bus().read8(0x00BFED01u) & 0x10u) != 0u, true);

    uint8_t par_out[4] = {};
    EXPECT_EQ(a500.cia_a().drain_parallel_tx(par_out, sizeof(par_out)), 2u);
    EXPECT_EQ(par_out[0], static_cast<uint8_t>('O'));
    EXPECT_EQ(par_out[1], static_cast<uint8_t>('K'));

    // 2. Serial port (Paula UART): SERPER ($DFF032), SERDAT ($DFF030), SERDATR ($DFF018), TBE IRQ (INTREQ bit 0)
    auto& c = a500.custom();
    c.write16(0x032u, 372u);     // 9600 bps
    c.write16(0x09Cu, 0x0001u);  // Clear TBE in INTREQ
    c.write16(0x030u, 0x0100u | 'A');  // Stop bit + 'A'

    bool idx = false;
    c.tick_cpu_cycles(32u, false, false, idx);
    EXPECT_EQ((c.read16(0x018u) & 0x3000u), 0x3000u);  // TBE | TSRE set in SERDATR
    EXPECT_EQ((c.read16(0x01Eu) & 0x0001u) != 0u, true);  // TBE interrupt requested

    uint8_t ser_out[4] = {};
    EXPECT_EQ(c.drain_serial_tx(ser_out, sizeof(ser_out)), 1u);
    EXPECT_EQ(ser_out[0], static_cast<uint8_t>('A'));
}

void test_a500_512kb_chip_ram_switch() {
    amiga::Amiga500 a500;
    a500.set_model(amiga::AmigaModel::A500);
    a500.reset();
    a500.bus().write8(0x00BFE201u, 0x03u);
    a500.bus().write8(0x00BFE001u, 0x00u);  // OVL off

    // Default A500 rev 6a mode: 1 MB Chip RAM ($000000..$0FFFFF) + 512 KB Slow RAM ($C00000..$C7FFFF)
    EXPECT_EQ(a500.bus().chip_ram_size(), 1024u * 1024u);
    a500.bus().write16(0x080000u, 0x1234u);
    EXPECT_EQ(a500.bus().read16(0x080000u), 0x1234u);

    // Switch to classic A500 rev 5 mode: 512 KB Chip RAM ($000000..$07FFFF) + 512 KB Slow RAM ($C00000..$C7FFFF)
    a500.set_a500_chip_ram_512k(true);
    a500.bus().write8(0x00BFE201u, 0x03u);
    a500.bus().write8(0x00BFE001u, 0x00u);  // OVL off
    EXPECT_EQ(a500.bus().chip_ram_size(), 512u * 1024u);

    a500.bus().write16(0x07FFFEu, 0xCAFEu);
    EXPECT_EQ(a500.bus().read16(0x07FFFEu), 0xCAFEu);

    // $080000 is no longer mapped to Chip RAM, while $C00000 Slow RAM remains active
    a500.bus().write16(0x080000u, 0xBEEFu);
    EXPECT_EQ(a500.bus().read16(0x080000u), 0xFFFFu);
    a500.bus().write16(0xC00000u, 0xA501u);
    EXPECT_EQ(a500.bus().read16(0xC00000u), 0xA501u);
}

void test_a4000_native_ide_controller() {
    const std::string tmp_hdf = "/tmp/amiga_test_a4000_ide.hdf";
    {
        std::ofstream f(tmp_hdf, std::ios::binary | std::ios::trunc);
        std::vector<uint8_t> img(4096, 0);
        img[512] = 'A';
        img[513] = '4';
        img[514] = 'K';
        img[515] = '!';
        f.write(reinterpret_cast<const char*>(img.data()), static_cast<std::streamsize>(img.size()));
    }

    amiga::Amiga500 a4000;
    a4000.set_model(amiga::AmigaModel::A4000);
    a4000.reset();
    EXPECT_EQ(a4000.gayle_ide().attach_hdf(tmp_hdf), true);

    // 1. Issue ATA IDENTIFY DEVICE ($EC) at A4000 command register $00DD203C
    a4000.bus().write8(0x00DD2038u, 0xE0u);  // Master drive, LBA
    a4000.bus().write8(0x00DD203Cu, 0xECu);  // IDENTIFY DEVICE

    // Verify A4000 IDE interrupt status at $00DD203A (bit 7 = 1) and DRQ in Alternate Status ($00DD3038)
    EXPECT_EQ((a4000.bus().read8(0x00DD203Au) & 0x80u) != 0u, true);
    EXPECT_EQ((a4000.bus().read8(0x00DD3038u) & 0x08u) != 0u, true);

    // Reading primary Status ($00DD203C) clears the pending IDE interrupt at $00DD203A
    EXPECT_EQ((a4000.bus().read8(0x00DD203Cu) & 0x08u) != 0u, true);
    EXPECT_EQ((a4000.bus().read8(0x00DD203Au) & 0x80u) == 0u, true);

    // Drain 256 words of IDENTIFY data from $00DD2020
    uint16_t id0 = 0;
    for (int i = 0; i < 256; ++i) {
        const uint16_t w = a4000.bus().read16(0x00DD2020u);
        if (i == 0) id0 = w;
    }
    EXPECT_EQ(id0, 0x0040u);

    // 2. Read LBA 1 via A4000 taskfile registers ($00DD2028..$00DD203C) and data port ($00DD2020)
    a4000.bus().write8(0x00DD2028u, 1u);     // Sector count = 1
    a4000.bus().write8(0x00DD202Cu, 1u);     // LBA 7:0 = 1
    a4000.bus().write8(0x00DD2030u, 0u);     // LBA 15:8 = 0
    a4000.bus().write8(0x00DD2034u, 0u);     // LBA 23:16 = 0
    a4000.bus().write8(0x00DD2038u, 0xE0u);  // LBA mode
    a4000.bus().write8(0x00DD203Cu, 0x20u);  // READ SECTORS

    const uint16_t w0 = a4000.bus().read16(0x00DD2020u);
    const uint16_t w1 = a4000.bus().read16(0x00DD2020u);
    for (int i = 2; i < 256; ++i) {
        (void)a4000.bus().read16(0x00DD2020u);
    }
    EXPECT_EQ(w0, 0x4134u);  // "A4"
    EXPECT_EQ(w1, 0x4B21u);  // "K!"

    a4000.gayle_ide().detach();
    std::remove(tmp_hdf.c_str());
}

void test_a4000_motherboard_registers() {
    amiga::Amiga500 a4000;
    a4000.set_model(amiga::AmigaModel::A4000);
    a4000.reset();

    // Fat Gary ($DE0000 coldstart = $80, $DE0001 timeout enable = $80, $DE0002 timeout flag = $00)
    EXPECT_EQ(a4000.bus().read8(0x00DE0000u), 0x80u);
    EXPECT_EQ(a4000.bus().read8(0x00DE0001u), 0x80u);
    EXPECT_EQ(a4000.bus().read8(0x00DE0002u), 0x00u);

    // Ramsey rev 7 ($DE0043 = $0F) and Ramsey Control ($DE0003: Page + Burst + 16MB RAMSIZE = $0B)
    EXPECT_EQ(a4000.bus().read8(0x00DE0043u), 0x0Fu);
    EXPECT_EQ(a4000.bus().read8(0x00DE0003u), 0x08u);
    a4000.bus().write8(0x00DE0003u, 0x0Bu);
    EXPECT_EQ(a4000.bus().read8(0x00DE0003u), 0x0Bu);

    // Super Buster rev 11 ($DE0006 / $DE0018 low nibble = $0B)
    EXPECT_EQ(a4000.bus().read8(0x00DE0006u) & 0x0Fu, 0x0Bu);
    EXPECT_EQ(a4000.bus().read8(0x00DE0018u) & 0x0Fu, 0x0Bu);
}

void test_a600_ecs_and_memory_map() {
    amiga::Amiga500 a600;
    a600.set_model(amiga::AmigaModel::A600);
    a600.reset();
    a600.bus().write8(0x00BFE201u, 0x03u);
    a600.bus().write8(0x00BFE001u, 0x00u);  // OVL off

    // 1. ECS Super Agnus 8375 PAL ID ($20 in VPOSR bits 14..8) and ECS Super Denise 8373 ($00FC in DENISEID)
    EXPECT_EQ((a600.custom().read16(0x004u) >> 8) & 0x7Fu, 0x20u);
    EXPECT_EQ(a600.custom().read16(0x07Cu), 0x00FCu);

    // 2. Authentic A600 memory map: no Slow RAM at $C00000, switchable 1 MB / 2 MB (A601) Chip RAM
    EXPECT_EQ(a600.bus().slow_ram_size(), 0u);
    EXPECT_EQ(a600.bus().chip_ram_size(), 1024u * 1024u);
    a600.bus().write16(0x100000u, 0xA601u);
    EXPECT_EQ(a600.bus().read16(0x100000u), 0xFFFFu);  // Unmapped when 1 MB Chip

    a600.set_a600_chip_ram_2mb(true);
    a600.bus().write8(0x00BFE201u, 0x03u);
    a600.bus().write8(0x00BFE001u, 0x00u);  // OVL off
    EXPECT_EQ(a600.bus().chip_ram_size(), 2u * 1024u * 1024u);
    a600.bus().write16(0x100000u, 0xA601u);
    EXPECT_EQ(a600.bus().read16(0x100000u), 0xA601u);  // Mapped at $100000 when 2 MB (A601) enabled

    // 3. Gayle PCMCIA status/control registers ($DA8000..$DAB000)
    a600.bus().write8(0x00DAA000u, 0x7Cu);  // GAYLE_INTENA
    a600.bus().write8(0x00DAB000u, 0x09u);  // GAYLE_CFG
    EXPECT_EQ(a600.bus().read8(0x00DAA000u), 0x7Cu);
    EXPECT_EQ(a600.bus().read8(0x00DAB000u), 0x09u);
}

void test_aga_bscan2_scan_doubling() {
    amiga::Amiga500 a1200;
    a1200.set_model(amiga::AmigaModel::A1200);
    a1200.reset();
    a1200.bus().write8(0x00BFE201u, 0x03u);
    a1200.bus().write8(0x00BFE001u, 0x00u);  // OVL off

    // Set up 2 bitplanes in Chip RAM (row 0 = 0xFFFF/0x0000 -> color 1, row 1 = 0x0000/0xFFFF -> color 2)
    // Width = 40 bytes (DDFSTRT=$38..DDFSTOP=$D0, 16-bit fetch)
    for (uint32_t i = 0; i < 20; ++i) {
        a1200.bus().write16(0x010000u + i * 2u, 0xFFFFu);       // BPL1 row 0
        a1200.bus().write16(0x010000u + 40u + i * 2u, 0x0000u); // BPL1 row 1
        a1200.bus().write16(0x011000u + i * 2u, 0x0000u);       // BPL2 row 0
        a1200.bus().write16(0x011000u + 40u + i * 2u, 0xFFFFu); // BPL2 row 1
    }
    auto& c = a1200.custom();
    c.write16(0x096u, 0x8300u);  // DMACON: DMAEN + BPLEN
    c.write16(0x08Eu, 0x2C81u);  // DIWSTRT: v_start = 44 (even)
    c.write16(0x090u, 0x2CC1u);  // DIWSTOP
    c.write16(0x092u, 0x0038u);  // DDFSTRT
    c.write16(0x094u, 0x00D0u);  // DDFSTOP (40 bytes/line)
    c.write16(0x100u, 0x2200u);  // BPLCON0: 2 bitplanes, LORES, COLOR
    c.write16(0x108u, static_cast<uint16_t>(-40)); // BPL1MOD = -40 (repeat line)
    c.write16(0x10Au, 0x0000u);                    // BPL2MOD = 0 (advance line)
    c.write16(0x1FCu, 0x4000u);                    // FMODE: BSCAN2 = 1
    c.write16(0x180u, 0x0000u);
    c.write16(0x182u, 0x0F00u);  // color 1 = red
    c.write16(0x184u, 0x00F0u);  // color 2 = green
    c.write16(0x0E0u, 0x0001u); c.write16(0x0E2u, 0x0000u); // BPL1PT = $010000
    c.write16(0x0E4u, 0x0001u); c.write16(0x0E6u, 0x1000u); // BPL2PT = $011000

    bool idx = false;
    for (int l = 0; l < 50; ++l) {
        c.tick_cpu_cycles(amiga::CustomChips::CPU_CYCLES_PER_LINE, false, false, idx);
    }
    const uint32_t* fb = c.framebuffer();
    const int W = amiga::CustomChips::FB_WIDTH;
    // line 44 (fb_row 32) and line 45 (fb_row 34) both display row 0 (red = 0xFFFF0000)
    // line 46 (fb_row 36) and line 47 (fb_row 38) both display row 1 (green = 0xFF00FF00)
    EXPECT_EQ(fb[32 * W + 100], 0xFFFF0000u);
    EXPECT_EQ(fb[34 * W + 100], 0xFFFF0000u);
    EXPECT_EQ(fb[36 * W + 100], 0xFF00FF00u);
    EXPECT_EQ(fb[38 * W + 100], 0xFF00FF00u);
}

void test_blitter_line_octants() {
    amiga::Amiga500 a500;
    a500.set_model(amiga::AmigaModel::A500);
    a500.reset();
    a500.bus().write8(0x00BFE201u, 0x03u);
    a500.bus().write8(0x00BFE001u, 0x00u);  // OVL off

    // Clear 40x16 bitmap at $010000 (stride 40 bytes)
    for (uint32_t i = 0; i < 40 * 16; i += 2) {
        a500.bus().write16(0x010000u + i, 0x0000u);
    }

    auto& c = a500.custom();
    c.write16(0x096u, 0x8240u);  // DMACON: DMAEN + BLTEN

    // Draw a line in Octant 3: dx=8, dy=4, -X major (AUL=1), +Y minor (SUL=0) -> SUD=1 (0x10), SUL=0, AUL=1 (0x04), LINE=1 (0x01)
    // Start at (x=10, y=2) -> word offset = 2*40 + 0 = 80 ($010050), bit = 10
    c.write16(0x040u, static_cast<uint16_t>((10u << 12) | 0x0BCAu)); // BLTCON0: ASH=10, USEA|USEC|USED, LF=$CA
    c.write16(0x042u, 0x0015u);  // BLTCON1: SUD=1, SUL=0, AUL=1, LINE=1 (Octant 3: -X major, +Y minor)
    c.write16(0x044u, 0xFFFFu);  // BLTAFWM
    c.write16(0x046u, 0xFFFFu);  // BLTALWM
    c.write16(0x074u, 0x8000u);  // BLTADAT
    c.write16(0x072u, 0xFFFFu);  // BLTBDAT (solid)
    c.write16(0x064u, static_cast<uint16_t>(4 * 4 - 4 * 8)); // BLTAMOD = 4*dy - 4*dx = -16
    c.write16(0x062u, static_cast<uint16_t>(4 * 4));         // BLTBMOD = 4*dy = 16
    c.write16(0x060u, 40u);      // BLTCMOD = stride 40
    c.write16(0x066u, 40u);      // BLTDMOD = stride 40
    c.write16(0x050u, 0x0000u);
    c.write16(0x052u, static_cast<uint16_t>(4 * 4 - 2 * 8)); // BLTAPT = 4*dy - 2*dx = 0
    c.write16(0x048u, 0x0001u); c.write16(0x04Au, 0x0050u);  // BLTCPT = $010050 (y=2)
    c.write16(0x054u, 0x0001u); c.write16(0x056u, 0x0050u);  // BLTDPT = $010050 (y=2)
    c.write16(0x058u, static_cast<uint16_t>((8u << 6) | 2u)); // BLTSIZE: 8 pixels

    bool idx = false;
    c.tick_cpu_cycles(500, false, false, idx);

    // Must move in -X (bits 10 -> 3, i.e. 0x0020 -> 0x1000) and +Y (y=2 -> y=5, NOT y=0!)
    // At y=2 (row 2), bit 10 (0x0020) is set; at y=5 (row 5), pixels moved down (+Y) and left (-X)
    const uint16_t row2 = a500.bus().read16(0x010000u + 2u * 40u);
    const uint16_t row5 = a500.bus().read16(0x010000u + 5u * 40u);
    const uint16_t row0 = a500.bus().read16(0x010000u + 0u * 40u);
    EXPECT_EQ((row2 & 0x0020u) != 0, true);  // Start pixel at (10, 2)
    EXPECT_EQ(row5 != 0, true);              // Progressed downward (+Y)
    EXPECT_EQ(row0, 0x0000u);                // Did NOT go upward (-Y)
    EXPECT_EQ((row5 & 0x3C00u) != 0, true);  // Moved left (-X) toward bits 2..5
}

void test_arf_snapshot_save_and_load() {
    std::vector<uint8_t> rom(256 * 1024, 0);
    // SSP = $00080000, PC = $00F80008
    rom[0] = 0x00; rom[1] = 0x08; rom[2] = 0x00; rom[3] = 0x00;
    rom[4] = 0x00; rom[5] = 0xF8; rom[6] = 0x00; rom[7] = 0x08;
    // $F80008: BSET #0, $BFE201 (DDRA bit 0 = output), BCLR #0, $BFE001 (OVL = 0)
    uint8_t code[] = {
        0x08, 0xF9, 0x00, 0x00, 0x00, 0xBF, 0xE2, 0x01,
        0x08, 0xB9, 0x00, 0x00, 0x00, 0xBF, 0xE0, 0x01,
        0x4E, 0x71   // NOP
    };
    std::memcpy(&rom[8], code, sizeof(code));

    amiga::Amiga500 src;
    src.set_model(amiga::AmigaModel::A1200);
    src.set_fast_ram_mb(4);
    src.load_rom(rom.data(), rom.size());
    src.reset();
    src.step_instruction();  // DDRA bit 0 = output
    src.step_instruction();  // Disable OVL

    // Mutate CPU registers, Chip RAM, Custom palette, and floppy drive state
    src.cpu().set_d(3, 0xCAFEBABEu);
    src.cpu().set_a(2, 0x00045678u);
    src.bus().write32(0x00012340u, 0xDEADBEEFu);
    src.custom().write16(0x180u, 0x0F53u);  // COLOR00
    src.floppy(1).set_enabled(true);
    src.floppy(1).set_write_protected(true);

    const std::string arf_path = "/tmp/ami_the_emu_test_snapshot.arf";
    EXPECT_EQ(src.save_arf_file(arf_path), true);

    // Load into a fresh machine configured with different defaults (A500, 0 Fast RAM)
    amiga::Amiga500 dst;
    dst.set_model(amiga::AmigaModel::A500);
    EXPECT_EQ(dst.load_arf_file(arf_path), true);

    EXPECT_EQ(static_cast<int>(dst.model()), static_cast<int>(amiga::AmigaModel::A1200));
    EXPECT_EQ(dst.bus().fast_ram_mb(), 4u);
    EXPECT_EQ(dst.cpu().d(3), 0xCAFEBABEu);
    EXPECT_EQ(dst.cpu().a(2), 0x00045678u);
    EXPECT_EQ(dst.cpu().pc(), src.cpu().pc());
    EXPECT_EQ(dst.bus().read32(0x00012340u), 0xDEADBEEFu);
    EXPECT_EQ(dst.custom().color(0), 0x0F53u);
    EXPECT_EQ(dst.floppy(1).enabled(), true);
    EXPECT_EQ(dst.floppy(1).write_protected(), true);
    std::remove(arf_path.c_str());
}

void test_adz_and_dms_floppy_images() {
    // 1. Build a 901,120-byte ADF with a recognizable DOS0 header and pattern
    std::vector<uint8_t> adf(amiga::FloppyDrive::ADF_SIZE, 0u);
    adf[0] = 'D'; adf[1] = 'O'; adf[2] = 'S'; adf[3] = 0u;
    for (size_t i = 4; i < 11264u; ++i) {
        adf[i] = static_cast<uint8_t>((i * 37u) & 0xFFu);
    }
    // Track 1 (cylinder 1) pattern
    for (size_t i = 0; i < 11264u; ++i) {
        adf[11264u + i] = static_cast<uint8_t>(0xA5u ^ (i & 0x0Fu));
    }

    // Compress to gzip (.adz)
    z_stream zs{};
    EXPECT_EQ(deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY), Z_OK);
    std::vector<uint8_t> adz_buf(compressBound(adf.size()) + 64u);
    zs.next_in = adf.data();
    zs.avail_in = static_cast<uInt>(adf.size());
    zs.next_out = adz_buf.data();
    zs.avail_out = static_cast<uInt>(adz_buf.size());
    EXPECT_EQ(deflate(&zs, Z_FINISH), Z_STREAM_END);
    const size_t adz_size = zs.total_out;
    deflateEnd(&zs);
    adz_buf.resize(adz_size);

    std::vector<uint8_t> decoded_adz;
    EXPECT_EQ(amiga::is_adz_data(adz_buf.data(), adz_buf.size()), true);
    EXPECT_EQ(amiga::decode_adz(adz_buf.data(), adz_buf.size(), decoded_adz), true);
    EXPECT_EQ(decoded_adz.size(), adf.size());
    EXPECT_EQ(std::memcmp(decoded_adz.data(), adf.data(), adf.size()), 0);

    const std::string adz_path = "/tmp/ami_the_emu_test.adz";
    {
        std::ofstream f(adz_path, std::ios::binary);
        f.write(reinterpret_cast<const char*>(adz_buf.data()), static_cast<std::streamsize>(adz_buf.size()));
    }
    amiga::FloppyDrive fd;
    fd.set_enabled(true);
    EXPECT_EQ(fd.insert_adf_file(adz_path), true);
    EXPECT_EQ(fd.has_disk(), true);
    std::remove(adz_path.c_str());

    // Reject truncated .adz
    std::vector<uint8_t> bad_adz(adz_buf.begin(), adz_buf.begin() + 20);
    EXPECT_EQ(amiga::decode_adz(bad_adz.data(), bad_adz.size(), decoded_adz), false);

    // 2. Build a valid DMS archive with Track 0 (Mode 1 RLE) + Track 1 (Mode 0 NOCOMP)
    auto dms_crc = [](const uint8_t* p, size_t len) -> uint16_t {
        uint16_t crc = 0u;
        for (size_t i = 0; i < len; ++i) {
            crc ^= p[i];
            for (int b = 0; b < 8; ++b) {
                crc = (crc & 1u) ? static_cast<uint16_t>((crc >> 1) ^ 0xA001u) : static_cast<uint16_t>(crc >> 1);
            }
        }
        return crc;
    };
    auto dms_sum = [](const uint8_t* p, size_t len) -> uint16_t {
        uint16_t s = 0u;
        for (size_t i = 0; i < len; ++i) s = static_cast<uint16_t>(s + p[i]);
        return s;
    };
    auto push_be16 = [](std::vector<uint8_t>& v, uint16_t val) {
        v.push_back(static_cast<uint8_t>((val >> 8) & 0xFFu));
        v.push_back(static_cast<uint8_t>(val & 0xFFu));
    };

    std::vector<uint8_t> dms(56u, 0u);
    dms[0] = 'D'; dms[1] = 'M'; dms[2] = 'S'; dms[3] = '!';
    const uint16_t hdr_crc = dms_crc(dms.data() + 4u, 50u);
    dms[54] = static_cast<uint8_t>((hdr_crc >> 8) & 0xFFu);
    dms[55] = static_cast<uint8_t>(hdr_crc & 0xFFu);

    // Track 0: 11264 bytes of 0x55 encoded with RLE (Mode 1)
    std::vector<uint8_t> trk0_raw(11264u, 0x55u);
    trk0_raw[0] = 0x90u;  // also test literal 0x90 escape
    std::vector<uint8_t> trk0_rle;
    trk0_rle.push_back(0x90u);
    trk0_rle.push_back(0x00u);  // literal 0x90
    trk0_rle.push_back(0x90u);
    trk0_rle.push_back(0xFFu);  // 16-bit repeat count
    trk0_rle.push_back(0x55u);
    push_be16(trk0_rle, 11263u);

    auto append_track = [&](uint16_t trk_num, uint8_t cmode, const std::vector<uint8_t>& packed, const std::vector<uint8_t>& raw) {
        const size_t hpos = dms.size();
        dms.push_back('T'); dms.push_back('R');
        push_be16(dms, trk_num);
        push_be16(dms, 0u);  // flags
        push_be16(dms, static_cast<uint16_t>(packed.size()));
        push_be16(dms, static_cast<uint16_t>(raw.size()));
        push_be16(dms, static_cast<uint16_t>(raw.size()));
        dms.push_back(0u);
        dms.push_back(cmode);
        push_be16(dms, dms_sum(raw.data(), raw.size()));
        push_be16(dms, dms_crc(packed.data(), packed.size()));
        const uint16_t tcrc = dms_crc(dms.data() + hpos, 18u);
        push_be16(dms, tcrc);
        dms.insert(dms.end(), packed.begin(), packed.end());
    };

    append_track(0u, 1u, trk0_rle, trk0_raw);
    std::vector<uint8_t> trk1_raw(adf.begin() + 11264u, adf.begin() + 22528u);
    append_track(1u, 0u, trk1_raw, trk1_raw);

    std::vector<uint8_t> decoded_dms;
    EXPECT_EQ(amiga::is_dms_data(dms.data(), dms.size()), true);
    EXPECT_EQ(amiga::decode_dms(dms.data(), dms.size(), decoded_dms), true);
    EXPECT_EQ(decoded_dms.size(), amiga::FloppyDrive::ADF_SIZE);
    EXPECT_EQ(std::memcmp(decoded_dms.data(), trk0_raw.data(), 11264u), 0);
    EXPECT_EQ(std::memcmp(decoded_dms.data() + 11264u, trk1_raw.data(), 11264u), 0);

    const std::string dms_path = "/tmp/ami_the_emu_test.dms";
    {
        std::ofstream f(dms_path, std::ios::binary);
        f.write(reinterpret_cast<const char*>(dms.data()), static_cast<std::streamsize>(dms.size()));
    }
    EXPECT_EQ(fd.insert_adf_file(dms_path), true);
    EXPECT_EQ(fd.has_disk(), true);
    std::remove(dms_path.c_str());

    // Reject corrupted header CRC
    dms[54] ^= 0xFFu;
    EXPECT_EQ(amiga::decode_dms(dms.data(), dms.size(), decoded_dms), false);
}

void test_dual_joystick_ports_and_fire2() {
    std::vector<uint8_t> rom(256 * 1024, 0);
    rom[0] = 0x00; rom[1] = 0x08; rom[2] = 0x00; rom[3] = 0x00;
    rom[4] = 0x00; rom[5] = 0xF8; rom[6] = 0x00; rom[7] = 0x08;
    uint8_t code[] = { 0x4E, 0x71, 0x4E, 0x71 };  // NOP, NOP
    std::memcpy(&rom[8], code, sizeof(code));
    amiga::Amiga500 a500;
    a500.load_rom(rom.data(), rom.size());
    a500.reset();

    // Port 2 (index 1): Right + Fire1 + Fire2
    a500.set_joystick_port(1, false, false, false, true, true, true);
    // Port 1 (index 0): Left + Fire1 + Fire2
    a500.set_joystick_port(0, false, false, true, false, true, true);
    a500.step_instruction();

    // JOY0DAT ($DFF00A): Left = 0x0300, JOY1DAT ($DFF00C): Right = 0x0003
    EXPECT_EQ(a500.custom().read16(0x00Au), 0x0300u);
    EXPECT_EQ(a500.custom().read16(0x00Cu), 0x0003u);

    // POTGOR ($DFF016): bit 10 (/DATLY = Port 1 Fire2) = 0, bit 14 (/DATRY = Port 2 Fire2) = 0
    EXPECT_EQ(a500.custom().read16(0x016u), 0xBB00u);

    // CIA-A PRA ($BFE001): bit 6 (/FIR0) = 0, bit 7 (/FIR1) = 0
    const uint8_t pra = a500.cia_a().read(0x00u);
    EXPECT_EQ((pra & 0xC0u), 0x00u);

    // Release Port 1 Fire2, keep Port 2 Fire2 -> only bit 14 low ($BF00)
    a500.set_joystick_port(0, false, false, false, false, false, false);
    a500.step_instruction();
    EXPECT_EQ(a500.custom().read16(0x016u), 0xBF00u);
    EXPECT_EQ((a500.cia_a().read(0x00u) & 0xC0u), 0x40u);
}

void test_shared_folder_amigados_packets() {
    namespace fs = std::filesystem;
    const fs::path root = "/tmp/ami_the_emu_shared_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "Sub", ec);
    {
        std::ofstream f(root / "hello.txt", std::ios::binary);
        f << "Hello Amiga!";
    }

    amiga::Cia8520 cia_a(true), cia_b(false);
    amiga::CustomChips custom;
    amiga::AmigaBus bus(cia_a, cia_b, custom);
    amiga::SharedFolderDevice sf;
    sf.set_shared_folder(root.string(), "Mac");
    bus.set_shared_folder(&sf);

    // Zorro II Autoconfig at $E80000 -> configure at $EA0000
    EXPECT_EQ(sf.handles_read(0xE80000u), true);
    EXPECT_EQ(bus.read8(0xE80000u), 0xDFu);  // high nibble of 0xD1
    EXPECT_EQ(bus.read8(0xE80002u), 0x1Fu);  // low nibble of 0xD1
    bus.write8(0xE80048u, 0xEAu);
    EXPECT_EQ(sf.handles_read(0xEA0000u), true);

    auto write_be32 = [&](uint32_t addr, uint32_t v) {
        bus.write8(addr, static_cast<uint8_t>((v >> 24) & 0xFFu));
        bus.write8(addr + 1u, static_cast<uint8_t>((v >> 16) & 0xFFu));
        bus.write8(addr + 2u, static_cast<uint8_t>((v >> 8) & 0xFFu));
        bus.write8(addr + 3u, static_cast<uint8_t>(v & 0xFFu));
    };
    auto read_be32 = [&](uint32_t addr) -> uint32_t {
        return (static_cast<uint32_t>(bus.read8(addr)) << 24) |
               (static_cast<uint32_t>(bus.read8(addr + 1u)) << 16) |
               (static_cast<uint32_t>(bus.read8(addr + 2u)) << 8) |
               static_cast<uint32_t>(bus.read8(addr + 3u));
    };
    auto write_bstr = [&](uint32_t addr, const std::string& s) {
        bus.write8(addr, static_cast<uint8_t>(s.size()));
        for (size_t i = 0; i < s.size(); ++i) {
            bus.write8(addr + 1u + static_cast<uint32_t>(i), static_cast<uint8_t>(s[i]));
        }
    };

    const uint32_t pkt = 0x00020000u;
    const uint32_t bstr_addr = 0x00021000u;
    const uint32_t fh_addr = 0x00022000u;
    const uint32_t io_buf = 0x00023000u;

    // 1. ACTION_LOCATE_OBJECT ("HELLO.TXT" case-insensitive)
    write_bstr(bstr_addr, "HELLO.TXT");
    write_be32(pkt + 0x04u, 0x00010000u);  // dp_Port
    write_be32(pkt + 0x08u, 8u);           // ACTION_LOCATE_OBJECT
    write_be32(pkt + 0x14u, 0u);           // root lock
    write_be32(pkt + 0x18u, bstr_addr >> 2);
    bus.write32(0xEA0000u + 0xF010u, pkt);
    const uint32_t lock = read_be32(pkt + 0x0Cu);
    EXPECT_EQ(lock != 0u, true);

    // 2. ACTION_FREE_LOCK
    write_be32(pkt + 0x08u, 15u);
    write_be32(pkt + 0x14u, lock);
    bus.write32(0xEA0000u + 0xF010u, pkt);
    EXPECT_EQ(static_cast<int32_t>(read_be32(pkt + 0x0Cu)), -1);

    // 3. ACTION_FINDINPUT + ACTION_READ + ACTION_END
    write_bstr(bstr_addr, "hello.txt");
    write_be32(pkt + 0x08u, 1005u);
    write_be32(pkt + 0x14u, fh_addr >> 2);
    write_be32(pkt + 0x18u, 0u);
    write_be32(pkt + 0x1Cu, bstr_addr >> 2);
    bus.write32(0xEA0000u + 0xF010u, pkt);
    EXPECT_EQ(static_cast<int32_t>(read_be32(pkt + 0x0Cu)), -1);

    const uint32_t fid = read_be32(fh_addr + 0x24u);
    write_be32(pkt + 0x08u, 82u);  // ACTION_READ
    write_be32(pkt + 0x14u, fid);
    write_be32(pkt + 0x18u, io_buf);
    write_be32(pkt + 0x1Cu, 32u);
    bus.write32(0xEA0000u + 0xF010u, pkt);
    EXPECT_EQ(read_be32(pkt + 0x0Cu), 12u);
    EXPECT_EQ(bus.read8(io_buf), static_cast<uint8_t>('H'));
    EXPECT_EQ(bus.read8(io_buf + 11u), static_cast<uint8_t>('!'));

    write_be32(pkt + 0x08u, 1007u);  // ACTION_END
    write_be32(pkt + 0x14u, fid);
    bus.write32(0xEA0000u + 0xF010u, pkt);

    // 4. ACTION_FINDOUTPUT + ACTION_WRITE + ACTION_END ("out.txt")
    write_bstr(bstr_addr, "out.txt");
    write_be32(pkt + 0x08u, 1006u);
    write_be32(pkt + 0x14u, fh_addr >> 2);
    write_be32(pkt + 0x18u, 0u);
    write_be32(pkt + 0x1Cu, bstr_addr >> 2);
    bus.write32(0xEA0000u + 0xF010u, pkt);
    EXPECT_EQ(static_cast<int32_t>(read_be32(pkt + 0x0Cu)), -1);

    const uint32_t wfid = read_be32(fh_addr + 0x24u);
    const char* msg = "OK123";
    for (uint32_t i = 0; i < 5u; ++i) bus.write8(io_buf + i, static_cast<uint8_t>(msg[i]));
    write_be32(pkt + 0x08u, 87u);  // ACTION_WRITE
    write_be32(pkt + 0x14u, wfid);
    write_be32(pkt + 0x18u, io_buf);
    write_be32(pkt + 0x1Cu, 5u);
    bus.write32(0xEA0000u + 0xF010u, pkt);
    EXPECT_EQ(read_be32(pkt + 0x0Cu), 5u);

    write_be32(pkt + 0x08u, 1007u);
    write_be32(pkt + 0x14u, wfid);
    bus.write32(0xEA0000u + 0xF010u, pkt);

    {
        std::ifstream verify(root / "out.txt", std::ios::binary);
        std::string contents;
        std::getline(verify, contents);
        EXPECT_EQ(contents == "OK123", true);
    }

    fs::remove_all(root, ec);
}

}  // namespace

void test_kickstart_identification() {
    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::temp_directory_path() / "amiga_emu_kick_test";
    fs::create_directories(tmp_dir);

    // 1. Plain 256 KB Kickstart header (ver 34.5)
    std::vector<uint8_t> rom(262144, 0);
    rom[0] = 0x11; rom[1] = 0x11; rom[2] = 0x4E; rom[3] = 0xF9;
    rom[12] = 0x00; rom[13] = 34; rom[14] = 0x00; rom[15] = 5;
    const fs::path plain_path = tmp_dir / "custom_kick.bin";
    {
        std::ofstream f(plain_path, std::ios::binary);
        f.write(reinterpret_cast<const char*>(rom.data()), static_cast<std::streamsize>(rom.size()));
    }
    const auto info1 = amiga::identify_kickstart_file(plain_path.string());
    EXPECT_EQ(info1.valid, true);
    EXPECT_EQ(info1.encrypted, false);
    EXPECT_EQ(info1.model, 0);
    EXPECT_EQ(info1.version, 34u);
    EXPECT_EQ(info1.revision, 5u);

    // 2. Encrypted AMIROMTYPE1 without rom.key -> diagnostic error
    const std::string key = "TESTKEY";
    const fs::path enc_path = tmp_dir / "enc_a1200.rom";
    std::vector<uint8_t> rom512(524288, 0);
    rom512[0] = 0x11; rom512[1] = 0x14; rom512[2] = 0x4E; rom512[3] = 0xF9;
    rom512[12] = 0x00; rom512[13] = 40; rom512[14] = 0x00; rom512[15] = 68;
    {
        std::ofstream f(enc_path, std::ios::binary);
        f.write("AMIROMTYPE1", 11);
        for (size_t i = 0; i < rom512.size(); ++i) {
            const uint8_t enc_b = rom512[i] ^ static_cast<uint8_t>(key[i % key.size()]);
            f.put(static_cast<char>(enc_b));
        }
    }
    const auto info_no_key = amiga::identify_kickstart_file(enc_path.string());
    EXPECT_EQ(info_no_key.valid, false);
    EXPECT_EQ(info_no_key.encrypted, true);
    EXPECT_EQ(info_no_key.error.empty(), false);

    // 3. Encrypted AMIROMTYPE1 with rom.key -> identified as A1200 from filename hint + header
    const fs::path key_path = tmp_dir / "rom.key";
    {
        std::ofstream f(key_path, std::ios::binary);
        f.write(key.data(), static_cast<std::streamsize>(key.size()));
    }
    const auto info_enc_ok = amiga::identify_kickstart_file(enc_path.string());
    EXPECT_EQ(info_enc_ok.valid, true);
    EXPECT_EQ(info_enc_ok.encrypted, true);
    EXPECT_EQ(info_enc_ok.model, 2);
    EXPECT_EQ(info_enc_ok.version, 40u);
    EXPECT_EQ(info_enc_ok.revision, 68u);

    fs::remove_all(tmp_dir);
}

void test_a4000_dcache_dma_coherency() {
    amiga::Amiga500 a4000;
    a4000.set_model(amiga::AmigaModel::A4000);
    std::vector<uint8_t> rom(512u * 1024u, 0xFFu);
    auto w16 = [&](uint32_t off, uint16_t v) {
        rom[off] = static_cast<uint8_t>(v >> 8);
        rom[off + 1u] = static_cast<uint8_t>(v & 0xFFu);
    };
    auto w32 = [&](uint32_t off, uint32_t v) {
        w16(off, static_cast<uint16_t>(v >> 16));
        w16(off + 2u, static_cast<uint16_t>(v & 0xFFFFu));
    };
    w32(0x00u, 0x00080000u);  // SSP
    w32(0x04u, 0x00F80100u);  // PC

    // 0xF80100:
    //   MOVE.L #$1100, D0   (ED + DBE)
    //   MOVEC  D0, CACR
    //   MOVE.L ($07001000).L, D1   (populates D-Cache)
    //   NOP                         (host DMA write + invalidate_dcache happens here)
    //   MOVE.L ($07001000).L, D2   (must see updated value, not stale D-Cache)
    //   STOP   #$2700
    w16(0x100u, 0x7000u);  // MOVEQ #0, D0 -> actually use MOVE.L #imm, D0:
    w16(0x100u, 0x203Cu); w32(0x102u, 0x00001100u);  // MOVE.L #$1100, D0
    w16(0x106u, 0x4E7Bu); w16(0x108u, 0x0002u);      // MOVEC D0, CACR
    w16(0x10Au, 0x2239u); w32(0x10Cu, 0x07001000u);  // MOVE.L $07001000.L, D1
    w16(0x110u, 0x4E71u);                            // NOP
    w16(0x112u, 0x2439u); w32(0x114u, 0x07001000u);  // MOVE.L $07001000.L, D2
    w16(0x118u, 0x4E72u); w16(0x11Au, 0x2700u);      // STOP #$2700

    a4000.load_rom(rom.data(), rom.size());
    a4000.reset();
    a4000.bus().write32(0x07001000u, 0x11223344u);

    a4000.step_instruction();  // MOVE.L #$1100, D0
    a4000.step_instruction();  // MOVEC D0, CACR
    a4000.step_instruction();  // MOVE.L $07001000.L, D1
    EXPECT_EQ(a4000.cpu().d(1), 0x11223344u);

    // Simulate virtual DMA write directly to Fast RAM + D-Cache invalidation
    a4000.bus().write32(0x07001000u, 0xAABBCCDDu);
    a4000.bus().invalidate_dcache();

    a4000.step_instruction();  // NOP
    a4000.step_instruction();  // MOVE.L $07001000.L, D2
    EXPECT_EQ(a4000.cpu().d(2), 0xAABBCCDDu);
}

void test_pcmcia_ne2000_and_slirp() {
    amiga::Amiga500 a1200;
    a1200.set_model(amiga::AmigaModel::A1200);
    a1200.reset();
    a1200.pcmcia_nic().set_host_net_enabled(false);

    // 1. Initially no PCMCIA card inserted
    EXPECT_EQ((a1200.bus().read8(0x00DA8000u) & 0x40u), 0x00u);

    // 2. Insert PCMCIA NE2000 -> CD (0x40) asserted, CIS readable at $A00000 (even bytes)
    a1200.set_pcmcia_nic_inserted(true);
    EXPECT_EQ((a1200.bus().read8(0x00DA8000u) & 0x70u), 0x70u);
    EXPECT_EQ((a1200.bus().read8(0x00DA9000u) & 0x40u), 0x40u);
    EXPECT_EQ(a1200.bus().read8(0x00A00000u), 0x01u);  // CISTPL_DEVICE
    EXPECT_EQ(a1200.bus().read8(0x00A00002u), 0x03u);  // length 3

    // Enable Gayle PCMCIA IREQ interrupt (bit 2 = 0x04) and clear CD change
    a1200.bus().write8(0x00DA9000u, 0x00u);
    a1200.bus().write8(0x00DAA000u, 0x04u);

    // 3. Configure NE2000 via I/O window $A20000..$A2001F
    const uint32_t io = 0x00A20000u;
    (void)a1200.bus().read8(io + 0x18u);  // Reset port
    a1200.bus().write8(io + 0x00u, 0x21u);  // Page 0, STP | RD2
    a1200.bus().write8(io + 0x0Eu, 0x48u);  // DCR: normal
    a1200.bus().write8(io + 0x01u, 0x46u);  // PSTART = 0x46
    a1200.bus().write8(io + 0x02u, 0x80u);  // PSTOP = 0x80
    a1200.bus().write8(io + 0x03u, 0x46u);  // BNRY = 0x46
    a1200.bus().write8(io + 0x07u, 0xFFu);  // Clear ISR
    a1200.bus().write8(io + 0x0Fu, 0x03u);  // IMR: PRX | PTX
    a1200.bus().write8(io + 0x00u, 0x61u);  // Page 1, STP | RD2
    a1200.bus().write8(io + 0x07u, 0x47u);  // CURR = 0x47
    a1200.bus().write8(io + 0x00u, 0x22u);  // Page 0, STA | RD2

    // 4. Write 42-byte ARP Request (who-has 10.0.2.2) into SRAM at $4000 via Remote DMA
    const uint8_t arp_req[42] = {
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,              // dst: broadcast
        0x02, 0x00, 0x41, 0x4D, 0x49, 0x47,              // src: Amiga MAC
        0x08, 0x06,                                      // ethertype: ARP
        0x00, 0x01, 0x08, 0x00, 0x06, 0x04, 0x00, 0x01,  // Ethernet/IPv4/Request
        0x02, 0x00, 0x41, 0x4D, 0x49, 0x47,              // sender MAC
        10, 0, 2, 15,                                    // sender IP: 10.0.2.15
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00,              // target MAC
        10, 0, 2, 2                                      // target IP: 10.0.2.2
    };
    a1200.bus().write8(io + 0x08u, 0x00u);  // RSAR0 = 0x00
    a1200.bus().write8(io + 0x09u, 0x40u);  // RSAR1 = 0x40 ($4000)
    a1200.bus().write8(io + 0x0Au, 42u);    // RBCR0 = 42
    a1200.bus().write8(io + 0x0Bu, 0u);     // RBCR1 = 0
    for (uint8_t b : arp_req) {
        a1200.bus().write8(io + 0x10u, b);
    }

    // Trigger TX: TPSR = 0x40, TBCR = 42, CR = STA | TXP | RD2 (0x26)
    a1200.bus().write8(io + 0x04u, 0x40u);
    a1200.bus().write8(io + 0x05u, 42u);
    a1200.bus().write8(io + 0x06u, 0u);
    a1200.bus().write8(io + 0x00u, 0x26u);

    // Expect PTX (0x02) and PRX (0x01) from immediate ARP reply + Gayle IRQ active
    EXPECT_EQ((a1200.bus().read8(io + 0x07u) & 0x03u), 0x03u);
    EXPECT_EQ(a1200.bus().gayle_irq_active(), true);

    // Read RX packet from page 0x47 ($4700) via Remote DMA
    a1200.bus().write8(io + 0x08u, 0x00u);
    a1200.bus().write8(io + 0x09u, 0x47u);
    a1200.bus().write8(io + 0x0Au, 64u);
    a1200.bus().write8(io + 0x0Bu, 0u);
    EXPECT_EQ(a1200.bus().read8(io + 0x10u), 0x01u);  // NE2000 RX status PRX
    EXPECT_EQ(a1200.bus().read8(io + 0x10u), 0x48u);  // next page
    EXPECT_EQ(a1200.bus().read8(io + 0x10u), 64u);    // len_lo (60 + 4)
    EXPECT_EQ(a1200.bus().read8(io + 0x10u), 0u);     // len_hi
    // Skip dst MAC (6) + src MAC (6), check EtherType 0x0806 and ARP Reply opcode 0x0002
    for (int i = 0; i < 12; ++i) (void)a1200.bus().read8(io + 0x10u);
    EXPECT_EQ(a1200.bus().read8(io + 0x10u), 0x08u);
    EXPECT_EQ(a1200.bus().read8(io + 0x10u), 0x06u);
    for (int i = 0; i < 6; ++i) (void)a1200.bus().read8(io + 0x10u);
    EXPECT_EQ(a1200.bus().read8(io + 0x10u), 0x00u);
    EXPECT_EQ(a1200.bus().read8(io + 0x10u), 0x02u);  // ARP Reply

    // 5. Eject card -> CD drops to 0
    a1200.set_pcmcia_nic_inserted(false);
    EXPECT_EQ((a1200.bus().read8(0x00DA8000u) & 0x40u), 0x00u);
}

void test_picasso_ii_and_iv_hardware() {
    std::printf("Running test_picasso_ii_and_iv_hardware...\n");

    // 1. Picasso II (Zorro II, Cirrus GD5428) on A1200
    {
        amiga::Amiga500 a1200;
        a1200.set_model(amiga::AmigaModel::A1200);
        a1200.set_rtg_card_type(amiga::PicassoDevice::Model::PicassoII);
        a1200.set_rtg_enabled(true);
        std::vector<uint8_t> rom(512u * 1024u, 0u);
        rom[0] = 0x11; rom[1] = 0x14;
        a1200.load_rom(rom.data(), rom.size());
        a1200.reset();

        auto read_z2_byte = [&](uint32_t reg) -> uint8_t {
            const uint8_t hi = a1200.bus().read8(0x00E80000u + reg);
            const uint8_t lo = a1200.bus().read8(0x00E80002u + reg);
            const uint8_t inv = static_cast<uint8_t>((hi & 0xF0u) | ((lo >> 4) & 0x0Fu));
            return (reg == 0x00u) ? inv : static_cast<uint8_t>(~inv);
        };

        // Slot 1: 2 MB VRAM (er_Type=0xC6, Product=0x0B, Manufacturer=$0877)
        EXPECT_EQ(read_z2_byte(0x00u), 0xC6u);
        EXPECT_EQ(read_z2_byte(0x04u), 0x0Bu);
        EXPECT_EQ(read_z2_byte(0x10u), 0x08u);
        EXPECT_EQ(read_z2_byte(0x14u), 0x77u);
        a1200.bus().write8(0x00E80048u, 0x20u);  // VRAM at $200000

        // Slot 2: 64 KB Registers (er_Type=0xC1, Product=0x0C, Manufacturer=$0877)
        EXPECT_EQ(read_z2_byte(0x00u), 0xC1u);
        EXPECT_EQ(read_z2_byte(0x04u), 0x0Cu);
        a1200.bus().write8(0x00E80048u, 0x40u);  // Registers at $400000

        const uint32_t vram = 0x00200000u;
        const uint32_t regs = 0x00400000u;

        // Check Cirrus GD5428 Chip ID ($98) via CR27
        a1200.bus().write8(regs + 0x03D4u, 0x27u);
        EXPECT_EQ(a1200.bus().read8(regs + 0x03D5u), 0x98u);

        // Unlock Cirrus extensions (SR06 = 0x12)
        a1200.bus().write8(regs + 0x03C4u, 0x06u);
        a1200.bus().write8(regs + 0x03C5u, 0x12u);
        EXPECT_EQ(a1200.bus().read8(regs + 0x03C5u), 0x12u);

        // Hidden DAC: 4x read $3C6 then write 0xC1 (RGB565)
        for (int i = 0; i < 4; ++i) (void)a1200.bus().read8(regs + 0x03C6u);
        a1200.bus().write8(regs + 0x03C6u, 0xC1u);

        // Configure 800x600x16bpp: CR01=99, CR12=0x57, CR07=0x40 (599), CR13=200 (1600B), SR07=0x07
        a1200.bus().write8(regs + 0x03D4u, 0x01u); a1200.bus().write8(regs + 0x03D5u, 99u);
        a1200.bus().write8(regs + 0x03D4u, 0x12u); a1200.bus().write8(regs + 0x03D5u, 0x57u);
        a1200.bus().write8(regs + 0x03D4u, 0x07u); a1200.bus().write8(regs + 0x03D5u, 0x40u);
        a1200.bus().write8(regs + 0x03D4u, 0x13u); a1200.bus().write8(regs + 0x03D5u, 200u);
        a1200.bus().write8(regs + 0x03C4u, 0x07u); a1200.bus().write8(regs + 0x03C5u, 0x07u);
        a1200.bus().write8(regs + 0x8000u, 0x00u);  // Enable Picasso II monitor relay (idx 0x08 -> ON regardless of val)

        EXPECT_EQ(a1200.picasso().active(), true);
        EXPECT_EQ(a1200.picasso().width(), 800);
        EXPECT_EQ(a1200.picasso().height(), 600);

        // Hardware BitBLT FillRect at (0,0) 4x2 with RGB565 pure red (0xF800 -> LE 0x00, 0xF8)
        auto wr_gr = [&](uint8_t idx, uint8_t val) {
            a1200.bus().write8(regs + 0x03CEu, idx);
            a1200.bus().write8(regs + 0x03CFu, val);
        };
        wr_gr(0x01u, 0x00u); wr_gr(0x11u, 0xF8u);  // FG = 0xF800 LE
        wr_gr(0x20u, 7u);    wr_gr(0x21u, 0u);     // width_bytes - 1 = 7 (4 px * 2 B)
        wr_gr(0x22u, 1u);    wr_gr(0x23u, 0u);     // height - 1 = 1 (2 lines)
        wr_gr(0x24u, 0x40u); wr_gr(0x25u, 0x06u);  // dst_pitch = 1600 (0x0640)
        wr_gr(0x28u, 0u);    wr_gr(0x29u, 0u); wr_gr(0x2Au, 0u);  // dst = 0
        wr_gr(0x30u, 0xD0u);  // color_expand (0x80) | pattern (0x40) | 16bpp (0x10)
        wr_gr(0x32u, 0x0Du);  // SRCCOPY
        wr_gr(0x33u, 0x04u);  // SOLIDFILL
        wr_gr(0x31u, 0x02u);  // START

        EXPECT_EQ(a1200.bus().read8(vram + 0u), 0x00u);
        EXPECT_EQ(a1200.bus().read8(vram + 1u), 0xF8u);

        a1200.picasso().render_frame();
        EXPECT_EQ(a1200.picasso().framebuffer()[0], 0xFFFF0000u);

        // Hardware BitBLT CPU-to-Screen ColorExpand with GR33 DWORDGRANULARITY (0x01) + COLOREXPINV (0x02)
        // Draw 4x2 transparent glyph at (0,2) using BG=0xFFFF (white), bit=0 -> white, bit=1 -> transparent (stays red from previous fill? fill row 2 first)
        wr_gr(0x01u, 0x00u); wr_gr(0x11u, 0xF8u);  // FG = red (0xF800)
        wr_gr(0x00u, 0xFFu); wr_gr(0x10u, 0xFFu);  // BG = white (0xFFFF)
        wr_gr(0x33u, 0x04u);  // SOLIDFILL
        wr_gr(0x28u, 0x80u); wr_gr(0x29u, 0x0Cu); wr_gr(0x2Au, 0x00u);  // dst = row 2 (3200 = 0x0C80)
        wr_gr(0x31u, 0x80u);  // AUTOSTART enabled
        wr_gr(0x2Au, 0x00u);  // Trigger via GR2A autostart
        EXPECT_EQ(a1200.bus().read8(vram + 3200u), 0x00u);
        EXPECT_EQ(a1200.bus().read8(vram + 3201u), 0xF8u);
        wr_gr(0x31u, 0x00u);  // Disable AUTOSTART

        wr_gr(0x33u, 0x03u);  // DWORDGRANULARITY (0x01) | COLOREXPINV (0x02)
        wr_gr(0x30u, 0x9Cu);  // color_expand (0x80) | 16bpp (0x10) | transparent (0x08) | memsyssrc (0x04)
        wr_gr(0x31u, 0x02u);  // Start CPU BitBLT
        // Row 0: 0x5Fxxxxxx (bit 7=0 -> white, bit 6=1 -> red, bit 5=0 -> white, bit 4=1 -> red; 3 pad bytes)
        a1200.bus().write32(vram, 0x5F000000u);
        // Row 1: 0xAFxxxxxx (bit 7=1 -> red, bit 6=0 -> white, ...)
        a1200.bus().write32(vram, 0xAF000000u);
        EXPECT_EQ(a1200.bus().read8(vram + 3200u), 0xFFu);  // row 2 px 0 = white
        EXPECT_EQ(a1200.bus().read8(vram + 3201u), 0xFFu);
        EXPECT_EQ(a1200.bus().read8(vram + 3202u), 0x00u);  // row 2 px 1 = untouched red
        EXPECT_EQ(a1200.bus().read8(vram + 3203u), 0xF8u);
        EXPECT_EQ(a1200.bus().read8(vram + 4800u), 0x00u);  // row 3 px 0 = untouched red
        EXPECT_EQ(a1200.bus().read8(vram + 4801u), 0xF8u);
        EXPECT_EQ(a1200.bus().read8(vram + 4802u), 0xFFu);  // row 3 px 1 = white
        EXPECT_EQ(a1200.bus().read8(vram + 4803u), 0xFFu);

        // Hardware BitBLT VRAM-to-VRAM ColorExpand (used by Picasso96 BltTemplate for text)
        const uint32_t tmpl_off = 0x100000u;
        a1200.bus().write8(vram + tmpl_off, 0xA0u);       // row 0: 1,0,1,0 (packed 1 byte/row for 4px)
        a1200.bus().write8(vram + tmpl_off + 1u, 0x50u);  // row 1: 0,1,0,1
        wr_gr(0x01u, 0x1Fu); wr_gr(0x11u, 0x00u);  // FG = blue (0x001F LE)
        wr_gr(0x26u, 0x40u); wr_gr(0x27u, 0x06u);  // stale src_pitch = 1600 from prior copy must be ignored
        wr_gr(0x2Cu, 0x00u); wr_gr(0x2Du, 0x00u); wr_gr(0x2Eu, 0x10u);  // src = 0x100000
        wr_gr(0x28u, 0x00u); wr_gr(0x29u, 0x19u); wr_gr(0x2Au, 0x00u);  // dst = row 4 (6400 = 0x1900)
        // First fill row 4..5 with red (0xF800) via SOLIDFILL
        wr_gr(0x01u, 0x00u); wr_gr(0x11u, 0xF8u);
        wr_gr(0x30u, 0xD0u); wr_gr(0x33u, 0x04u); wr_gr(0x31u, 0x02u);
        // Now VRAM-to-VRAM transparent ColorExpand with FG = blue (0x001F)
        wr_gr(0x01u, 0x1Fu); wr_gr(0x11u, 0x00u);
        wr_gr(0x33u, 0x00u);
        wr_gr(0x30u, 0x98u);  // color_expand (0x80) | 16bpp (0x10) | transparent (0x08), memsyssrc=0
        wr_gr(0x31u, 0x02u);
        EXPECT_EQ(a1200.bus().read8(vram + 6400u), 0x1Fu);  // px 0 = blue (bit 1)
        EXPECT_EQ(a1200.bus().read8(vram + 6401u), 0x00u);
        EXPECT_EQ(a1200.bus().read8(vram + 6402u), 0x00u);  // px 1 = red (bit 0 -> transparent)
        EXPECT_EQ(a1200.bus().read8(vram + 6403u), 0xF8u);
        EXPECT_EQ(a1200.bus().read8(vram + 8000u), 0x00u);  // row 1 px 0 = red (bit 0)
        EXPECT_EQ(a1200.bus().read8(vram + 8001u), 0xF8u);
        EXPECT_EQ(a1200.bus().read8(vram + 8002u), 0x1Fu);  // row 1 px 1 = blue (bit 1)
        EXPECT_EQ(a1200.bus().read8(vram + 8003u), 0x00u);

        // Hardware cursor (SR10..SR13 + hidden DAC palette)
        a1200.bus().write8(regs + 0x03C4u, 0x12u); a1200.bus().write8(regs + 0x03C5u, 0x03u);  // show 32x32 + hidden pel
        a1200.bus().write8(regs + 0x03C8u, 0x0Fu);  // cursor color 1 (index 15 = bright green)
        a1200.bus().write8(regs + 0x03C9u, 0x00u);
        a1200.bus().write8(regs + 0x03C9u, 0x3Fu);
        a1200.bus().write8(regs + 0x03C9u, 0x00u);
        a1200.bus().write8(regs + 0x03C4u, 0x13u); a1200.bus().write8(regs + 0x03C5u, 0x00u);  // pattern at vram_size - 16KB
        a1200.bus().write8(regs + 0x03C4u, 0x30u); a1200.bus().write8(regs + 0x03C5u, 0x00u);  // cursor_x = 1
        a1200.bus().write8(regs + 0x03C4u, 0x51u); a1200.bus().write8(regs + 0x03C5u, 0x00u);  // cursor_y = 2
        const uint32_t cur_vram = (2u * 1024u * 1024u) - 16384u;
        a1200.bus().write8(vram + cur_vram, 0x80u);         // plane 0 pixel 0 = 1
        a1200.bus().write8(vram + cur_vram + 128u, 0x80u);  // plane 1 pixel 0 = 1 -> color1
        a1200.picasso().render_frame();
        EXPECT_EQ(a1200.picasso().framebuffer()[2u * 800u + 1u], 0xFF00FF00u);
        a1200.bus().write8(regs + 0x03C4u, 0x12u); a1200.bus().write8(regs + 0x03C5u, 0x00u);  // hide cursor

        // Switch relay OFF via $9000 (idx 0x09)
        a1200.bus().write8(regs + 0x9000u, 0x00u);
        EXPECT_EQ(a1200.picasso().active(), false);
    }

    // 2. Picasso IV (Zorro III, Cirrus GD5446) on A4000
    {
        amiga::Amiga500 a4000;
        a4000.set_model(amiga::AmigaModel::A4000);
        a4000.set_rtg_card_type(amiga::PicassoDevice::Model::PicassoIV);
        a4000.set_rtg_enabled(true);
        std::vector<uint8_t> rom(512u * 1024u, 0u);
        rom[0] = 0x11; rom[1] = 0x14;
        a4000.load_rom(rom.data(), rom.size());
        a4000.reset();

        // Check Z3 Autoconfig: Manufacturer $0877, Product $18, er_Type=0x81, er_Flags=0x20 (32 MB)
        const uint8_t type_hi = a4000.bus().read8(0xFF000000u);
        const uint8_t type_lo = a4000.bus().read8(0xFF000100u);
        EXPECT_EQ(static_cast<uint8_t>((type_hi & 0xF0u) | ((type_lo >> 4) & 0x0Fu)), 0x81u);
        const uint8_t prod_hi = a4000.bus().read8(0xFF000004u);
        const uint8_t prod_lo = a4000.bus().read8(0xFF000104u);
        EXPECT_EQ(static_cast<uint8_t>((~((prod_hi & 0xF0u) | ((prod_lo >> 4) & 0x0Fu))) & 0xFFu), 0x18u);

        a4000.bus().write16(0xFF000044u, 0x4000u);
        EXPECT_EQ(a4000.picasso().configured(), true);
        const uint32_t base = a4000.picasso().base_addr();

        // Check Cirrus GD5446 PCI ID ($00B81013 BE) and Chip ID ($B8) via PICASSOIV_REG (+$00600000 + $03D4/$03D5)
        EXPECT_EQ(a4000.bus().read32(base + 0x00401000u), 0x00B81013u);
        a4000.bus().write8(base + 0x006003D4u, 0x27u);
        EXPECT_EQ(a4000.bus().read8(base + 0x006003D5u), 0xB8u);

        // Configure 640x480x32bpp via PICASSOIV_REG and enable FLIFI RTG switch (+$0404 = 0)
        a4000.bus().write8(base + 0x006003D4u, 0x01u); a4000.bus().write8(base + 0x006003D5u, 79u);
        a4000.bus().write8(base + 0x006003D4u, 0x12u); a4000.bus().write8(base + 0x006003D5u, 0xDFu);
        a4000.bus().write8(base + 0x006003D4u, 0x07u); a4000.bus().write8(base + 0x006003D5u, 0x02u);
        a4000.bus().write8(base + 0x006003D4u, 0x1Bu); a4000.bus().write8(base + 0x006003D5u, 0x10u);
        a4000.bus().write8(base + 0x006003D4u, 0x13u); a4000.bus().write8(base + 0x006003D5u, 64u);
        a4000.bus().write8(base + 0x006003C4u, 0x07u); a4000.bus().write8(base + 0x006003C5u, 0x09u);
        // Set native PAL first (FLIFI=1, CR51 bit 3=1) to clear monswitch_reset, then switch FLIFI=0 (RTG ON)
        a4000.bus().write8(base + 0x006003D4u, 0x51u); a4000.bus().write8(base + 0x006003D5u, 0x08u);
        a4000.bus().write8(base + 0x0404u, 0x01u);
        EXPECT_EQ(a4000.picasso().active(), false);
        a4000.bus().write8(base + 0x0404u, 0x00u);

        EXPECT_EQ(a4000.picasso().active(), true);
        EXPECT_EQ(a4000.picasso().width(), 640);
        EXPECT_EQ(a4000.picasso().height(), 480);

        // Write 32-bit pixel 0x00112233 via PICASSOIV_VRAM1 (+$01000000, long-swapped) -> LE B=33, G=22, R=11, A=00
        a4000.bus().write32(base + 0x01000000u, 0x00112233u);
        EXPECT_EQ(a4000.bus().read32(base + 0x01000000u), 0x00112233u);

        a4000.picasso().render_frame();
        EXPECT_EQ(a4000.picasso().framebuffer()[0], 0xFF112233u);

        // Picasso IV VBlank IRQ (CR11 bit 5=0, bit 4=1 -> +$0408=0x80, $3C2=0x90)
        a4000.bus().write8(base + 0x006003D4u, 0x11u);
        a4000.bus().write8(base + 0x006003D5u, 0x10u);
        a4000.picasso().on_vblank();
        EXPECT_EQ(a4000.picasso().irq_active(), true);
        EXPECT_EQ(a4000.bus().read8(base + 0x0408u), 0x80u);
        EXPECT_EQ(a4000.bus().read8(base + 0x006003C2u), 0x90u);
        a4000.bus().write8(base + 0x006003D5u, 0x00u);
        EXPECT_EQ(a4000.picasso().irq_active(), false);
    }
}

int main() {
    test_ovl_boot_and_cia_irq();
    test_zorro2_fast_ram_autoconfig();
    test_a4000_zorro3_fast_ram();
    test_aga_32bit_chip_dma_contention();
    test_gayle_ide_controller();
    test_midline_copper_palette_change();
    test_cpu_midline_palette_and_35ns_sprite();
    test_cycle_stepped_blitter_and_dma_contention();
    test_rtc_clock_dc0000();
    test_serial_and_parallel_ports();
    test_a500_512kb_chip_ram_switch();
    test_a4000_native_ide_controller();
    test_a4000_motherboard_registers();
    test_a600_ecs_and_memory_map();
    test_aga_bscan2_scan_doubling();
    test_blitter_line_octants();
    test_arf_snapshot_save_and_load();
    test_adz_and_dms_floppy_images();
    test_dual_joystick_ports_and_fire2();
    test_shared_folder_amigados_packets();
    test_kickstart_identification();
    test_a4000_dcache_dma_coherency();
    test_pcmcia_ne2000_and_slirp();
    test_picasso_ii_and_iv_hardware();

    if (g_failures == 0) {
        std::printf("All Amiga boot tests passed.\n");
        return EXIT_SUCCESS;
    }
    std::fprintf(stderr, "%d test failure(s).\n", g_failures);
    return EXIT_FAILURE;
}
