#include "amiga/machine.hpp"
#include "amiga/amiga_format.hpp"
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
    // Clear OVL bit (CIA-A DDRA bit 0 = output, PRA bit 0 = 0) so low Chip RAM ($00000..$7FFFF) is writable.
    a4000.bus().write8(0x00BFE201u, 0x03u);
    a4000.bus().write8(0x00BFE001u, 0x00u);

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
    // Clear OVL bit (CIA-A DDRA bit 0 = output, PRA bit 0 = 0) so low Chip RAM ($00000..$7FFFF) is writable.
    a4000.bus().write8(0x00BFE201u, 0x03u);
    a4000.bus().write8(0x00BFE001u, 0x00u);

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

    // RP5C01 Bank 1 detection probe (Kickstart 3.1 battclock.resource)
    a4000.bus().write8(0x00DC0037u, 0x09u);  // Bank 1, TIMER EN = 1
    a4000.bus().write8(0x00DC0033u, 0x05u);  // reg 0xC is unused on RP5C01 -> must read 0
    EXPECT_EQ(a4000.bus().read8(0x00DC0033u) & 0x0Fu, 0x00u);
    EXPECT_EQ(a4000.bus().read8(0x00DC002Bu) & 0x0Fu, 0x01u);  // reg 0xA 24h flag

    // ALARM RESET clears alarm regs (0x2..0x8) without clearing 24h flag (0xA)
    a4000.bus().write8(0x00DC000Bu, 0x07u);  // alarm reg 0x2
    EXPECT_EQ(a4000.bus().read8(0x00DC000Bu) & 0x0Fu, 0x07u);
    a4000.bus().write8(0x00DC003Fu, 0x01u);  // ALARM RESET strobe
    EXPECT_EQ(a4000.bus().read8(0x00DC000Bu) & 0x0Fu, 0x00u);
    EXPECT_EQ(a4000.bus().read8(0x00DC002Bu) & 0x0Fu, 0x01u);

    // Atomic freeze on Bank 0 (TIMER EN = 0) still exposes valid host RTC month
    a4000.bus().write8(0x00DC0037u, 0x00u);
    const uint8_t fm1 = a4000.bus().read8(0x00DC0027u) & 0x0Fu;
    const uint8_t fm10 = a4000.bus().read8(0x00DC002Bu) & 0x0Fu;
    EXPECT_EQ(static_cast<uint8_t>(fm10 * 10u + fm1), month);
    a4000.bus().write8(0x00DC0037u, 0x08u);  // restore TIMER EN = 1

    // 3. MSM6242B HOLD latch + A600 & A1200 host RTC sync
    a500.bus().write8(0x00DC0037u, 0x01u);  // HOLD=1
    EXPECT_EQ(a500.bus().read8(0x00DC0037u) & 0x01u, 0x01u);
    a500.bus().write8(0x00DC0037u, 0x00u);  // HOLD=0
    for (auto model : {amiga::AmigaModel::A600, amiga::AmigaModel::A1200}) {
        amiga::Amiga500 m;
        m.set_model(model);
        m.reset();
        const uint8_t mm1 = m.bus().read8(0x00DC0023u) & 0x0Fu;
        const uint8_t mm10 = m.bus().read8(0x00DC0027u) & 0x0Fu;
        EXPECT_EQ(static_cast<uint8_t>(mm10 * 10u + mm1), month);
    }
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
    // Clear OVL bit (CIA-A DDRA bit 0 = output, PRA bit 0 = 0) so low Chip RAM ($00000..$7FFFF) is writable.
    a4000.bus().write8(0x00BFE201u, 0x03u);
    a4000.bus().write8(0x00BFE001u, 0x00u);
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
    // Clear OVL bit (CIA-A DDRA bit 0 = output, PRA bit 0 = 0) so low Chip RAM ($00000..$7FFFF) is writable.
    a4000.bus().write8(0x00BFE201u, 0x03u);
    a4000.bus().write8(0x00BFE001u, 0x00u);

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
    // Clear OVL bit (CIA-A DDRA bit 0 = output, PRA bit 0 = 0) so low Chip RAM ($00000..$7FFFF) is writable.
    a4000.bus().write8(0x00BFE201u, 0x03u);
    a4000.bus().write8(0x00BFE001u, 0x00u);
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
        a1200.bus().write8(regs + 0x03C4u, 0x10u);
        EXPECT_EQ(a1200.bus().read8(regs + 0x03C5u), 0x00u);  // SR10 readback
        a1200.bus().write8(regs + 0x03C4u, 0x11u);
        EXPECT_EQ(a1200.bus().read8(regs + 0x03C5u), 0x00u);  // SR11 readback
        a1200.bus().write8(regs + 0x03C4u, 0x12u); a1200.bus().write8(regs + 0x03C5u, 0x00u);  // hide cursor

        // GR2F dstskipleft=1 masks first pixel in CPU-to-VRAM ColorExpand
        a1200.bus().write8(vram + 9600u, 0xAAu);
        a1200.bus().write8(vram + 9601u, 0xBBu);
        wr_gr(0x2Fu, 0x01u);  // dstskipleft = 1 pixel
        wr_gr(0x00u, 0x00u); wr_gr(0x10u, 0x00u);  // BG = black
        wr_gr(0x01u, 0x1Fu); wr_gr(0x11u, 0x00u);  // FG = blue (0x001F LE)
        wr_gr(0x20u, 0x03u); wr_gr(0x21u, 0x00u);  // width - 1 = 3 (4 bytes = 2 px @ 16bpp)
        wr_gr(0x22u, 0x00u); wr_gr(0x23u, 0x00u);  // height - 1 = 0
        wr_gr(0x28u, 0x80u); wr_gr(0x29u, 0x25u); wr_gr(0x2Au, 0x00u);  // dst = 9600 (0x2580)
        wr_gr(0x30u, 0x94u);  // color_expand | 16bpp | memsyssrc
        wr_gr(0x31u, 0x02u);
        a1200.bus().write32(vram, 0xC0000000u);  // bits 7,6 = 1 -> px 0 skipped, px 1 = FG
        EXPECT_EQ(a1200.bus().read8(vram + 9600u), 0xAAu);
        EXPECT_EQ(a1200.bus().read8(vram + 9601u), 0xBBu);
        EXPECT_EQ(a1200.bus().read8(vram + 9602u), 0x1Fu);
        EXPECT_EQ(a1200.bus().read8(vram + 9603u), 0x00u);
        wr_gr(0x2Fu, 0x00u);

        // CR09 bit 7 scan-doubling halves reported display height
        a1200.bus().write8(regs + 0x03D4u, 0x09u); a1200.bus().write8(regs + 0x03D5u, 0x80u);
        EXPECT_EQ(a1200.picasso().height(), 300);
        a1200.bus().write8(regs + 0x03D4u, 0x09u); a1200.bus().write8(regs + 0x03D5u, 0x00u);
        EXPECT_EQ(a1200.picasso().height(), 600);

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
    // Clear OVL bit (CIA-A DDRA bit 0 = output, PRA bit 0 = 0) so low Chip RAM ($00000..$7FFFF) is writable.
    a4000.bus().write8(0x00BFE201u, 0x03u);
    a4000.bus().write8(0x00BFE001u, 0x00u);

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

        // CR17 bit 2 doubles vertical timing, including display end.
        a4000.bus().write8(base + 0x006003D4u, 0x17u);
        a4000.bus().write8(base + 0x006003D5u, 0x04u);
        EXPECT_EQ(a4000.picasso().height(), 960);
        a4000.bus().write8(base + 0x006003D5u, 0x00u);
        EXPECT_EQ(a4000.picasso().height(), 480);
        // 1280 x 1024 interlaced: 512 visible lines per field.
        a4000.bus().write8(base + 0x006003D4u, 0x01u); a4000.bus().write8(base + 0x006003D5u, 159u);
        a4000.bus().write8(base + 0x006003D4u, 0x12u); a4000.bus().write8(base + 0x006003D5u, 0xffu);
        a4000.bus().write8(base + 0x006003D4u, 0x07u); a4000.bus().write8(base + 0x006003D5u, 0xbau);
        a4000.bus().write8(base + 0x006003D4u, 0x1au); a4000.bus().write8(base + 0x006003D5u, 0x01u);
        EXPECT_EQ(a4000.picasso().width(), 1280);
        EXPECT_EQ(a4000.picasso().height(), 1024);
        a4000.bus().write8(base + 0x006003D5u, 0u);
        a4000.bus().write8(base + 0x006003D4u, 0x01u); a4000.bus().write8(base + 0x006003D5u, 79u);
        a4000.bus().write8(base + 0x006003D4u, 0x12u); a4000.bus().write8(base + 0x006003D5u, 0xdfu);
        a4000.bus().write8(base + 0x006003D4u, 0x07u); a4000.bus().write8(base + 0x006003D5u, 0x02u);
        // Interlace timings count a field; both fields form the image.
        a4000.bus().write8(base + 0x006003D4u, 0x1Au);
        a4000.bus().write8(base + 0x006003D5u, 0x01u);
        EXPECT_EQ(a4000.picasso().height(), 960);
        a4000.bus().write8(base + 0x006003D5u, 0x00u);
        EXPECT_EQ(a4000.picasso().height(), 480);

        // PICASSOIV_VRAM1 is the direct aperture: bytes are B, G, R, A.
        a4000.bus().write32(base + 0x01000000u, 0x33221100u);
        EXPECT_EQ(a4000.bus().read32(base + 0x01000000u), 0x33221100u);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800000u), 0x33u);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800001u), 0x22u);

        a4000.picasso().render_frame();
        EXPECT_EQ(a4000.picasso().framebuffer()[0], 0xFF112233u);

        // Picasso IV VBlank IRQ (CR11 bit 5=0, bit 4=1 -> +$0408=0x80, $3C2=0x90)
        a4000.bus().write8(base + 0x006003D4u, 0x11u);
        a4000.bus().write8(base + 0x006003D5u, 0x10u);
        a4000.picasso().on_vblank();
        EXPECT_EQ(a4000.picasso().irq_active(), true);
        // BLT autostart is a readable control bit, not an idle-status bit.
        a4000.bus().write8(base + 0x006003CEu, 0x31u);
        a4000.bus().write8(base + 0x006003CFu, 0x80u);
        EXPECT_EQ(a4000.bus().read8(base + 0x006003CFu) & 0x80u, 0x80u);
        EXPECT_EQ(a4000.bus().read8(base + 0x0408u), 0x80u);
        EXPECT_EQ(a4000.bus().read8(base + 0x006003C2u), 0x90u);
        a4000.bus().write8(base + 0x006003D5u, 0x00u);
        EXPECT_EQ(a4000.picasso().irq_active(), false);
        // CR11 bit 5 and +$0408 write also clear pending IRQ
        a4000.bus().write8(base + 0x006003D5u, 0x10u);
        a4000.picasso().on_vblank();
        EXPECT_EQ(a4000.picasso().irq_active(), true);
        a4000.bus().write8(base + 0x006003D5u, 0x30u);
        EXPECT_EQ(a4000.picasso().irq_active(), false);
        a4000.bus().write8(base + 0x006003D5u, 0x10u);
        a4000.picasso().on_vblank();
        a4000.bus().write8(base + 0x006003CEu, 0x17u);
        a4000.bus().write8(base + 0x006003CFu, 0x04u);
        EXPECT_EQ(a4000.picasso().irq_active(), true);
        a4000.bus().write8(base + 0x006003CFu, 0x00u);
        a4000.picasso().on_vblank();
        EXPECT_EQ(a4000.picasso().irq_active(), true);
        a4000.bus().write8(base + 0x0408u, 0x00u);
        EXPECT_EQ(a4000.picasso().irq_active(), false);
        // Real Picasso IV startup trace: GR17=0x0c must not suppress CR11-enabled VBlank.
        a4000.bus().write8(base + 0x006003CEu, 0x17u);
        a4000.bus().write8(base + 0x006003CFu, 0x0cu);
        a4000.bus().write8(base + 0x006003D4u, 0x11u);
        a4000.bus().write8(base + 0x006003D5u, 0x19u);
        a4000.picasso().on_vblank();
        EXPECT_EQ(a4000.picasso().irq_active(), true);

        // Picasso IV VRAM2 unswapped (+$00800000) vs 16-bit word-swapped (+$00C00000)
        a4000.bus().write8(base + 0x00800004u, 0xABu);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800004u), 0xABu);
        a4000.bus().write32(base + 0x00C00008u, 0x11223344u);
        EXPECT_EQ(a4000.bus().read32(base + 0x00C00008u), 0x11223344u);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800008u), 0x22u);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800009u), 0x11u);

        // PCI BAR0/BAR1 size probing (0xFFFFFFFF) and MMIO readback
        a4000.bus().write32(base + 0x00401010u, 0xFFFFFFFFu);
        EXPECT_EQ(a4000.bus().read32(base + 0x00401010u), 0xFE000000u);
        a4000.bus().write32(base + 0x00401014u, 0xFFFFFFFFu);
        EXPECT_EQ(a4000.bus().read32(base + 0x00401014u), 0xFFFF8000u);
        a4000.bus().write32(base + 0x00401014u, 0x00200000u);
        a4000.bus().write8(base + 0x0000u, 0x06u);  // enable MMIO (bit 2) & disable AutoMem (bit 1)
        a4000.bus().write8(base + 0x00200004u, 0x5Au);  // MMIO write to blt_fg_
        EXPECT_EQ(a4000.bus().read8(base + 0x00200004u), 0x5Au);

        // GD5446 MMIO: 0x17 is GR2F and 0x18 is GR30 (not the next byte).
        const uint32_t mmio = base + 0x00200000u;
        a4000.bus().write8(mmio + 0x17u, 0u);
        a4000.bus().write8(mmio + 0x18u, 0xC0u);
        EXPECT_EQ(a4000.bus().read8(mmio + 0x18u), 0xC0u);
        a4000.bus().write8(mmio + 0x1Au, 0x0Du);
        a4000.bus().write8(mmio + 0x1Bu, 0x04u);
        a4000.bus().write8(mmio + 0x08u, 3u);
        a4000.bus().write8(mmio + 0x09u, 0u);
        a4000.bus().write8(mmio + 0x0Au, 0u);
        a4000.bus().write8(mmio + 0x0Bu, 0u);
        a4000.bus().write8(mmio + 0x0Cu, 4u);
        a4000.bus().write8(mmio + 0x0Du, 0u);
        a4000.bus().write8(mmio + 0x10u, 0x40u);
        a4000.bus().write8(mmio + 0x11u, 0u);
        a4000.bus().write8(mmio + 0x12u, 0u);  // autostart
        for (uint32_t i = 0; i < 4u; ++i) {
            EXPECT_EQ(a4000.bus().read8(base + 0x00800040u + i), 0x5Au);
        }
        // GR2F bits 4:3 extend the left mask only in packed 24-bit mode.
        a4000.bus().write8(base + 0x00800100u, 0x80u);
        a4000.bus().write8(base + 0x00800200u, 0x11u);
        a4000.bus().write8(mmio + 0x04u, 0xA5u);
        a4000.bus().write8(mmio + 0x17u, 0x18u);
        a4000.bus().write8(mmio + 0x18u, 0x88u);
        a4000.bus().write8(mmio + 0x1Bu, 0u);
        a4000.bus().write8(mmio + 0x08u, 0u);
        a4000.bus().write8(mmio + 0x14u, 0u);
        a4000.bus().write8(mmio + 0x15u, 1u);
        a4000.bus().write8(mmio + 0x16u, 0u);
        a4000.bus().write8(mmio + 0x10u, 0u);
        a4000.bus().write8(mmio + 0x11u, 2u);
        a4000.bus().write8(mmio + 0x12u, 0u);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800200u), 0xA5u);

        // The driver uploads monochrome glyphs as longwords through VRAM1.
        // Two 9-pixel rows exercise byte order across a 32-bit boundary.
        a4000.bus().write32(base + 0x01000300u, 0x80804080u);
        a4000.bus().write8(mmio + 0x17u, 0u);
        a4000.bus().write8(mmio + 0x18u, 0x80u);
        a4000.bus().write8(mmio + 0x1Bu, 0u);
        a4000.bus().write8(mmio + 0x08u, 8u);
        a4000.bus().write8(mmio + 0x0Au, 1u);
        a4000.bus().write8(mmio + 0x0Cu, 16u);
        a4000.bus().write8(mmio + 0x14u, 0u);
        a4000.bus().write8(mmio + 0x15u, 3u);
        a4000.bus().write8(mmio + 0x16u, 0u);
        a4000.bus().write8(mmio + 0x10u, 0u);
        a4000.bus().write8(mmio + 0x11u, 5u);
        a4000.bus().write8(mmio + 0x12u, 0u);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800500u), 0xA5u);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800501u), 0u);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800508u), 0xA5u);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800510u), 0u);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800511u), 0xA5u);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800518u), 0xA5u);
        a4000.bus().write8(mmio + 0x05u, 0x5Au);
        a4000.bus().write8(mmio + 0x18u, 0x90u);
        a4000.bus().write8(mmio + 0x08u, 17u);
        a4000.bus().write8(mmio + 0x0Cu, 32u);
        a4000.bus().write8(mmio + 0x11u, 6u);
        a4000.bus().write8(mmio + 0x12u, 0u);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800600u), 0xA5u);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800601u), 0x5Au);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800602u), 0u);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800620u), 0u);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800622u), 0xA5u);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800623u), 0x5Au);
        a4000.bus().write8(mmio + 0x0Au, 0u);

        // Inverted transparent expansion draws foreground for zero bits.
        a4000.bus().write8(base + 0x00800300u, 0x40u);
        for (uint32_t i = 0; i < 6u; ++i)
            a4000.bus().write8(base + 0x00800400u + i, 0x11u);
        a4000.bus().write8(mmio + 0x04u, 0xAAu);
        a4000.bus().write8(mmio + 0x05u, 0x77u);
        a4000.bus().write8(mmio + 0x06u, 0x55u);
        a4000.bus().write8(mmio + 0x17u, 0u);
        a4000.bus().write8(mmio + 0x18u, 0xA8u);
        a4000.bus().write8(mmio + 0x1Bu, 0x02u);
        a4000.bus().write8(mmio + 0x08u, 5u);
        a4000.bus().write8(mmio + 0x14u, 0u);
        a4000.bus().write8(mmio + 0x15u, 3u);
        a4000.bus().write8(mmio + 0x16u, 0u);
        a4000.bus().write8(mmio + 0x10u, 0u);
        a4000.bus().write8(mmio + 0x11u, 4u);
        a4000.bus().write8(mmio + 0x12u, 0u);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800400u), 0xAAu);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800401u), 0x77u);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800402u), 0x55u);
        EXPECT_EQ(a4000.bus().read8(base + 0x00800403u), 0x11u);

        // AutoMem/Flash ROM takes priority over 0x0404 when p4_bank_ bit 1 is clear
        std::vector<uint8_t> fake_rom(16384u, 0x00u);
        fake_rom[256u + 0x0102u] = 0x5Au;  // maps to p4_automem_[0x0200 + 2 * 0x0102] = p4_automem_[0x0404]
        EXPECT_EQ(a4000.picasso().load_p4_rom(fake_rom.data(), fake_rom.size()), true);
        a4000.bus().write8(base + 0x0404u, 0x01u);  // switch native PAL so 0x0404 reg != 0x5A
        a4000.bus().write8(base + 0x0000u, 0x04u);  // clear p4_bank_ bit 1 (AutoMem ON)
        EXPECT_EQ(a4000.bus().read8(base + 0x0404u), 0x5Au);

        // 16-bit write to p4_bank_ (0x0000) and FLIFI (0x0404) uses MSB byte lane
        a4000.bus().write16(base + 0x0000u, 0x0600u);  // disable AutoMem (bit 1), enable MMIO (bit 2)
        EXPECT_EQ(a4000.bus().read16(base + 0x0000u), 0x0600u);
        a4000.bus().write16(base + 0x0404u, 0x0001u);  // MSB=0x00 -> FLIFI RTG ON
        EXPECT_EQ(a4000.picasso().active(), true);

        // MMIO write must not clobber VGA 0x03CE (gr_index_)
        a4000.bus().write8(base + 0x006003CEu, 0x05u);
        a4000.bus().write32(base + 0x00200000u, 0x12345678u);
        EXPECT_EQ(a4000.bus().read8(base + 0x006003CEu), 0x05u);
    }
}

void test_a4000_hdf_mmu_copy_and_ks3x() {
    std::printf("Running test_a4000_hdf_mmu_copy_and_ks3x...\n");
    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::temp_directory_path() / "amiga_emu_test_a4000_hdf";
    fs::remove_all(tmp_dir);
    fs::create_directories(tmp_dir);
    const fs::path hdf_path = tmp_dir / "a4000_rdb.hdf";
    const fs::path sf_dir = tmp_dir / "shared";
    fs::create_directories(sf_dir);

    // 1. Create a 256 KB HDF with an RDB + PART block having a 24-bit Mask (0x00FFFFFE).
    {
        std::vector<uint8_t> img(256u * 1024u, 0u);
        auto be32 = [&](size_t off, uint32_t v) {
            img[off + 0u] = static_cast<uint8_t>((v >> 24) & 0xFFu);
            img[off + 1u] = static_cast<uint8_t>((v >> 16) & 0xFFu);
            img[off + 2u] = static_cast<uint8_t>((v >> 8) & 0xFFu);
            img[off + 3u] = static_cast<uint8_t>(v & 0xFFu);
        };
        // Sector 0: RDSK
        std::memcpy(img.data(), "RDSK", 4);
        be32(4, 64);
        be32(28, 1);           // PartitionList -> sector 1
        be32(32, 0xFFFFFFFFu); // FileSysHeaderList -> none
        be32(64, 16);          // Cylinders
        // Sector 1: PART
        size_t p = 512u;
        std::memcpy(img.data() + p, "PART", 4);
        be32(p + 4, 64);
        be32(p + 16, 0xFFFFFFFFu);
        img[p + 36] = 3;
        std::memcpy(img.data() + p + 37, "DH0", 3);
        be32(p + 128 + 3 * 4, 1);            // Surfaces
        be32(p + 128 + 4 * 4, 1);            // SectorsPerBlock
        be32(p + 128 + 5 * 4, 32);           // BlocksPerTrack
        be32(p + 128 + 6 * 4, 2);            // Reserved
        be32(p + 128 + 9 * 4, 1);            // LowCyl
        be32(p + 128 + 10 * 4, 15);          // HighCyl
        be32(p + 128 + 11 * 4, 30);          // NumBuffers
        be32(p + 128 + 13 * 4, 0x00100000u); // MaxTransfer
        be32(p + 128 + 14 * 4, 0x00FFFFFEu); // 24-bit Mask in RDB
        be32(p + 128 + 15 * 4, 0);           // BootPri
        be32(p + 128 + 16 * 4, 0x444F5303u); // DOS\3

        std::ofstream f(hdf_path, std::ios::binary);
        f.write(reinterpret_cast<const char*>(img.data()), static_cast<std::streamsize>(img.size()));
    }

    amiga::Amiga500 a4000;
    a4000.set_model(amiga::AmigaModel::A4000);
    a4000.set_fast_ram_mb(16);

    // 2. Load a 1 MB KS 3.X ROM (v45.66): first 512 KB at $E00000, second 512 KB at $F80000.
    std::vector<uint8_t> rom1m(1024u * 1024u, 0xFFu);
    auto rw16 = [&](size_t off, uint16_t v) {
        rom1m[off] = static_cast<uint8_t>(v >> 8);
        rom1m[off + 1u] = static_cast<uint8_t>(v & 0xFFu);
    };
    auto rw32 = [&](size_t off, uint32_t v) {
        rw16(off, static_cast<uint16_t>(v >> 16));
        rw16(off + 2u, static_cast<uint16_t>(v & 0xFFFFu));
    };
    rom1m[0] = 0xAA; rom1m[1] = 0xBB; // marker in $E00000 ext ROM
    const size_t kBase = 512u * 1024u;
    rw16(kBase + 0u, 0x1114u);
    rw16(kBase + 2u, 0x4EF9u);
    rw32(kBase + 4u, 0x00F800D2u);
    rw16(kBase + 12u, 45u);           // KS 3.X version 45
    rw16(kBase + 14u, 66u);           // revision 66
    rw32(kBase + 0x100u, 0x00080000u);
    rw32(kBase + 0x104u, 0x00F80200u);

    // Program at $F80200: configure MMU (CRP, TC, TT0) and enable D-Cache ($3111)
    rw16(kBase + 0x200u, 0x203Cu); rw32(kBase + 0x202u, 0x00003111u);  // MOVE.L #$3111, D0
    rw16(kBase + 0x206u, 0x4E7Bu); rw16(kBase + 0x208u, 0x0002u);      // MOVEC D0, CACR
    rw16(kBase + 0x20Au, 0xF038u); rw16(kBase + 0x20Cu, 0x4C00u); rw16(kBase + 0x20Eu, 0x2100u); // PMOVE CRP, ($2100).W
    rw16(kBase + 0x210u, 0xF038u); rw16(kBase + 0x212u, 0x0800u); rw16(kBase + 0x214u, 0x2108u); // PMOVE TT0, ($2108).W
    rw16(kBase + 0x216u, 0xF038u); rw16(kBase + 0x218u, 0x4000u); rw16(kBase + 0x21Au, 0x210Cu); // PMOVE TC, ($210C).W
    rw16(kBase + 0x21Cu, 0x4E71u);                                     // NOP

    EXPECT_EQ(a4000.load_rom(rom1m.data(), rom1m.size()), true);
    EXPECT_EQ(a4000.add_hdf(hdf_path.string()), 0u);
    a4000.set_shared_folder(sf_dir.string(), "Mac", false);
    a4000.reset();
    // Clear OVL bit (CIA-A DDRA bit 0 = output, PRA bit 0 = 0) so low Chip RAM ($00000..$7FFFF) is writable.
    a4000.bus().write8(0x00BFE201u, 0x03u);
    a4000.bus().write8(0x00BFE001u, 0x00u);

    // Verify 1 MB ROM mapping and empty A4000 IDE status (0xFF floating bus so scsi.device skips fast)
    EXPECT_EQ(a4000.bus().read8(0x00E00000u), 0xAAu);
    EXPECT_EQ(a4000.bus().read16(0x00F8000Cu), 45u);
    EXPECT_EQ(a4000.bus().read8(0x00DD201Cu), 0xFFu);
    EXPECT_EQ(a4000.bus().read8(0x00DD2038u), 0xFFu);
    EXPECT_EQ(a4000.bus().read8(0x00DD203Au), 0x00u);

    // Verify HardDriveController widened 24-bit RDB Mask -> 32-bit for A4000 Fast RAM buffers
    a4000.bus().write8(0xE80048u, 0xE9u);  // Autoconfig HD at $E90000
    a4000.bus().write32(0xE9F008u, 0u);    // Select unit 0
    a4000.bus().write32(0xE9F01Cu, 0x00010000u);  // fill_parmpkt at $10000
    EXPECT_EQ(a4000.bus().read32(0x00010000u + 72u), 0x7FFFFFFEu);

    // Set up 68030 MMU tables:
    //   CRP = $80000002_00003000 (short descriptors at $3000)
    //   TT0 = $00008500 ($00xxxxxx transparent, cache-inhibit=0)
    //   TC  = $80C08C00 (E=1, PS=12 (4KB), IS=0, TIA=8, TIB=12)
    a4000.bus().write32(0x2100u, 0x80000002u);
    a4000.bus().write32(0x2104u, 0x00003000u);
    a4000.bus().write32(0x2108u, 0x00008500u);
    a4000.bus().write32(0x210Cu, 0x80C08C00u);

    // Level A entry 0x10 ($10xxxxxx) -> Level B table at $4000
    a4000.bus().write32(0x3000u + 0x10u * 4u, 0x00004002u);
    // Level B non-contiguous 4 KB physical pages in A4000 MB Fast RAM ($07xxxxxx):
    //   $10000000 -> $07020000 (write buf page 0)
    //   $10001000 -> $07050000 (write buf page 1)
    //   $10002000 -> $07060000 (read buf page 0)
    //   $10003000 -> $07080000 (read buf page 1)
    //   $10004000 -> $07090000 (IOStdReq)
    a4000.bus().write32(0x4000u + 0u * 4u, 0x07020001u);
    a4000.bus().write32(0x4000u + 1u * 4u, 0x07050001u);
    a4000.bus().write32(0x4000u + 2u * 4u, 0x07060001u);
    a4000.bus().write32(0x4000u + 3u * 4u, 0x07080001u);
    a4000.bus().write32(0x4000u + 4u * 4u, 0x07090001u);

    a4000.cpu().set_pc(0x00F80200u);
    for (int i = 0; i < 6; ++i) a4000.step_instruction();

    // Populate 8 KB logical write buffer ($10000000..$10001FFF -> phys $07020000 & $07050000)
    for (uint32_t i = 0; i < 4096u; ++i) {
        a4000.bus().write8(0x07020000u + i, static_cast<uint8_t>((i * 3u + 0x11u) & 0xFFu));
        a4000.bus().write8(0x07050000u + i, static_cast<uint8_t>((i * 7u + 0xA5u) & 0xFFu));
    }

    // Build IOStdReq at logical $10004000 (phys $07090000) for CMD_WRITE (8192 bytes at offset 64 KB)
    const uint32_t io_phys = 0x07090000u;
    a4000.bus().write32(io_phys + 0x18u, 0u);           // io_Unit = 0
    a4000.bus().write16(io_phys + 0x1Cu, 3u);           // CMD_WRITE
    a4000.bus().write32(io_phys + 0x24u, 8192u);        // io_Length = 8 KB
    a4000.bus().write32(io_phys + 0x28u, 0x10000000u);  // io_Data (logical!)
    a4000.bus().write32(io_phys + 0x2Cu, 65536u);       // io_Offset
    a4000.bus().write32(0xE9F004u, 0x10004000u);        // Trigger BeginIO with logical io_addr!

    EXPECT_EQ(a4000.bus().read8(io_phys + 0x1Fu), 0u);     // io_Error == 0
    EXPECT_EQ(a4000.bus().read32(io_phys + 0x20u), 8192u); // io_Actual == 8192

    // Read back 8 KB into logical $10002000..$10003FFF (phys $07060000 & $07080000) via CMD_READ
    a4000.bus().write16(io_phys + 0x1Cu, 2u);           // CMD_READ
    a4000.bus().write32(io_phys + 0x20u, 0u);
    a4000.bus().write32(io_phys + 0x24u, 8192u);
    a4000.bus().write32(io_phys + 0x28u, 0x10002000u);  // io_Data (logical!)
    a4000.bus().write32(io_phys + 0x2Cu, 65536u);
    a4000.bus().write32(0xE9F004u, 0x10004000u);

    EXPECT_EQ(a4000.bus().read8(io_phys + 0x1Fu), 0u);
    EXPECT_EQ(a4000.bus().read32(io_phys + 0x20u), 8192u);
    for (uint32_t i = 0; i < 4096u; ++i) {
        EXPECT_EQ(a4000.bus().read8(0x07060000u + i), static_cast<uint8_t>((i * 3u + 0x11u) & 0xFFu));
        EXPECT_EQ(a4000.bus().read8(0x07080000u + i), static_cast<uint8_t>((i * 7u + 0xA5u) & 0xFFu));
    }

    fs::remove_all(tmp_dir);
}

void test_cpu_chipset_bus_interleaving_and_dma_wait() {
    std::printf("Running test_cpu_chipset_bus_interleaving_and_dma_wait...\n");
    amiga::Amiga500 a500;
    a500.set_model(amiga::AmigaModel::A500);
    std::vector<uint8_t> rom(512u * 1024u, 0xFFu);
    auto rw16 = [&](uint32_t off, uint16_t v) {
        rom[off] = static_cast<uint8_t>(v >> 8);
        rom[off + 1u] = static_cast<uint8_t>(v & 0xFFu);
    };
    auto rw32 = [&](uint32_t off, uint32_t v) {
        rw16(off, static_cast<uint16_t>(v >> 16));
        rw16(off + 2u, static_cast<uint16_t>(v & 0xFFFFu));
    };
    rw32(0x00u, 0x00080000u);
    rw32(0x04u, 0x00F80100u);
    // $F80100: MOVE.L ($00DFF004).L, D0  (VHPOSR read mid/end-instruction)
    rw16(0x100u, 0x2039u); rw32(0x102u, 0x00DFF004u);
    // $F80106: NOP
    rw16(0x106u, 0x4E71u);
    // $F80108: MOVE.L D1, ($00010000).L (Chip RAM write affected by DMA contention)
    rw16(0x108u, 0x23C1u); rw32(0x10Au, 0x00010000u);

    a500.load_rom(rom.data(), rom.size());
    a500.reset();
    // Clear OVL so Chip RAM ($010000) is active
    a500.bus().write8(0x00BFE201u, 0x03u);
    a500.bus().write8(0x00BFE001u, 0x00u);

    // 1. Mid-instruction bus interleaving: VHPOSR read during MOVE.L ($DFF004).L, D0
    //    must reflect horizontal clock advancement from the instruction's own bus fetches.
    const uint32_t vhpos_before = a500.bus().read32(0x00DFF004u) & 0x0000FFFFu;
    a500.step_instruction();
    const uint32_t vhpos_read_by_cpu = a500.cpu().d(0) & 0x0000FFFFu;
    EXPECT_EQ(vhpos_read_by_cpu != vhpos_before, true);

    a500.step_instruction();  // NOP (aligns prefetch)

    // 2. DMA contention (take_wait_cycles): heavy 6-plane lores DMA inside visible line
    //    must add real wait cycles to Chip RAM access compared to DMA-off.
    const uint32_t cyc_no_dma = a500.step_instruction();  // MOVE.L D1, ($00010000).L with DMA off

    // Advance to visible line >= 50 and enable 6 bitplanes (heavy DMA contention across DDFSTRT..DDFSTOP)
    a500.bus().write16(0x00DFF096u, 0x8300u);  // DMACON: DMAEN | BPLEN
    a500.bus().write16(0x00DFF100u, 0x6200u);  // BPLCON0: 6 bitplanes lores
    a500.bus().write16(0x00DFF092u, 0x0038u);  // DDFSTRT
    a500.bus().write16(0x00DFF094u, 0x00D0u);  // DDFSTOP
    // Step until inside visible line (vpos >= 60) and active display window (hpos inside DDFSTRT..DDFSTOP)
    while (a500.custom().vpos() < 60u) {
        a500.cpu().set_pc(0x00F80106u);  // NOP
        a500.step_instruction();
    }
    // Position hpos near DDFSTRT ($38 CCK -> ~112 cycles into line)
    while (((a500.bus().read16(0x00DFF006u) & 0x00FFu) < 0x3Au) ||
           ((a500.bus().read16(0x00DFF006u) & 0x00FFu) > 0xB0u)) {
        a500.cpu().set_pc(0x00F80106u);
        a500.step_instruction();
    }
    a500.cpu().set_pc(0x00F80108u);  // MOVE.L D1, ($00010000).L
    const uint32_t cyc_with_dma = a500.step_instruction();
    EXPECT_EQ(cyc_with_dma > cyc_no_dma, true);
}

void test_cia_e_clock_sync_and_cascade() {
    std::printf("Running test_cia_e_clock_sync_and_cascade...\n");
    amiga::Amiga500 a500;
    a500.set_model(amiga::AmigaModel::A500);
    std::vector<uint8_t> rom(512u * 1024u, 0xFFu);
    auto rw16 = [&](uint32_t off, uint16_t v) {
        rom[off] = static_cast<uint8_t>(v >> 8);
        rom[off + 1u] = static_cast<uint8_t>(v & 0xFFu);
    };
    auto rw32 = [&](uint32_t off, uint32_t v) {
        rw16(off, static_cast<uint16_t>(v >> 16));
        rw16(off + 2u, static_cast<uint16_t>(v & 0xFFFFu));
    };
    rw32(0x00u, 0x00080000u);
    rw32(0x04u, 0x00F80100u);
    // $F80100: NOP (prime prefetch)
    rw16(0x100u, 0x4E71u);
    // $F80102: MOVE.B ($00F80000).L, D0  (ROM read: 16 cycles, 0 wait states)
    rw16(0x102u, 0x1039u); rw32(0x104u, 0x00F80000u);
    // $F80108: MOVE.B ($00BFE001).L, D0  (CIA-A read: 16 cycles + VPA/VMA E-clock wait states 6..15)
    rw16(0x108u, 0x1039u); rw32(0x10Au, 0x00BFE001u);

    a500.load_rom(rom.data(), rom.size());
    a500.reset();
    a500.bus().write8(0x00BFE201u, 0x03u);
    a500.bus().write8(0x00BFE001u, 0x00u);

    a500.step_instruction();  // NOP
    const uint32_t cyc_ram = a500.step_instruction();
    const uint32_t cyc_cia = a500.step_instruction();
    EXPECT_EQ(cyc_cia >= cyc_ram + 6u, true);
    EXPECT_EQ(cyc_cia <= cyc_ram + 15u, true);

    // 2. CIA Timer A remainder preservation + Timer B cascade mode (CRB bits 6:5 = 10 -> 0x40)
    amiga::Cia8520 cia;
    cia.write(0x4u, 3u);     // TALO = 3
    cia.write(0x5u, 0u);     // TAHI = 0
    cia.write(0x6u, 2u);     // TBLO = 2
    cia.write(0x7u, 0u);     // TBHI = 0
    cia.write(0xDu, 0x83u);  // Enable TA + TB IRQ mask
    cia.write(0xEu, 0x11u);  // CRA: force load + start continuous
    cia.write(0xFu, 0x51u);  // CRB: force load + cascade TA underflows (0x40) + start

    cia.tick_e_clocks(7u);   // TA underflows twice (at 3 and 6), 1 tick remaining -> TA=2; TB underflows once!
    EXPECT_EQ(cia.read(0x4u), 2u);
    const uint8_t icr = cia.read(0xDu);
    EXPECT_EQ((icr & 0x83u), 0x83u);  // IRQ + TA + TB all set
}

void test_fast_vs_chip_ram_timing_a1200_a4000() {
    std::printf("Running test_fast_vs_chip_ram_timing_a1200_a4000...\n");
    auto setup_rom = [](std::vector<uint8_t>& rom, uint32_t fast_addr) {
        auto rw16 = [&](uint32_t off, uint16_t v) {
            rom[off] = static_cast<uint8_t>(v >> 8);
            rom[off + 1u] = static_cast<uint8_t>(v & 0xFFu);
        };
        auto rw32 = [&](uint32_t off, uint32_t v) {
            rw16(off, static_cast<uint16_t>(v >> 16));
            rw16(off + 2u, static_cast<uint16_t>(v & 0xFFFFu));
        };
        rw32(0x00u, 0x00080000u);
        rw32(0x04u, 0x00F80100u);
        // $F80100: NOP; NOP (4 bytes, aligns next instruction to 4-byte I-Cache line)
        rw16(0x100u, 0x4E71u);
        rw16(0x102u, 0x4E71u);
        // $F80104: MOVE.W ($00010000).L, D0  (Chip RAM read, 6 bytes)
        rw16(0x104u, 0x3039u); rw32(0x106u, 0x00010000u);
        // $F8010A: NOP (2 bytes, aligns next instruction to 4-byte I-Cache line)
        rw16(0x10Au, 0x4E71u);
        // $F8010C: MOVE.W (fast_addr).L, D0   (Fast RAM read, 6 bytes)
        rw16(0x10Cu, 0x3039u); rw32(0x10Eu, fast_addr);
    };

    // 1. A1200 (68EC020 14 MHz): Chip RAM read slower than Zorro II Fast RAM ($200000)
    {
        auto a1200_ptr = std::make_unique<amiga::Amiga500>();
        auto& a1200 = *a1200_ptr;
        a1200.set_model(amiga::AmigaModel::A1200);
        a1200.set_fast_ram_mb(4);
        std::vector<uint8_t> rom(512u * 1024u, 0xFFu);
        setup_rom(rom, 0x00200000u);
        a1200.load_rom(rom.data(), rom.size());
        a1200.reset();
        a1200.bus().write8(0x00BFE201u, 0x03u);
        a1200.bus().write8(0x00BFE001u, 0x00u);
        a1200.bus().write8(0x00E80048u, 0x20u);  // Autoconfig 4 MB Fast RAM at $200000

        const uint32_t n1 = a1200.step_instruction();  // NOP
        const uint32_t n2 = a1200.step_instruction();  // NOP
        (void)n1; (void)n2;
        const uint32_t chip_cyc = a1200.step_instruction();
        a1200.step_instruction();  // NOP
        const uint32_t fast_cyc = a1200.step_instruction();
        EXPECT_EQ(chip_cyc > fast_cyc, true);
    }

    // 2. A4000 (68030 25 MHz): Chip RAM read slower than MB Fast RAM ($07000000)
    {
        auto a4000_ptr = std::make_unique<amiga::Amiga500>();
        auto& a4000 = *a4000_ptr;
        a4000.set_model(amiga::AmigaModel::A4000);
        std::vector<uint8_t> rom(512u * 1024u, 0xFFu);
        setup_rom(rom, 0x07000000u);
        a4000.load_rom(rom.data(), rom.size());
        a4000.reset();
        a4000.bus().write8(0x00BFE201u, 0x03u);
        a4000.bus().write8(0x00BFE001u, 0x00u);

        a4000.step_instruction();  // NOP
        a4000.step_instruction();  // NOP
        const uint32_t chip_cyc = a4000.step_instruction();
        a4000.step_instruction();  // NOP
        const uint32_t fast_cyc = a4000.step_instruction();
        EXPECT_EQ(chip_cyc > fast_cyc, true);
    }
}

void test_paula_adkcon_clxdat_and_bltpri() {
    std::printf("Running test_paula_adkcon_clxdat_and_bltpri...\n");
    amiga::Amiga500 a500;
    a500.set_model(amiga::AmigaModel::A500);
    a500.reset();
    a500.bus().write8(0x00BFE201u, 0x03u);
    a500.bus().write8(0x00BFE001u, 0x00u);

    auto& custom = a500.custom();
    auto& bus = a500.bus();

    // 1. Paula ADKCON AM/FM modulation: CH0 modulates CH1 volume (USE0V1 = bit 0),
    //    CH1 modulates CH2 period (USE1P2 = bit 5).
    bus.write16(0x00010000u, 0x002Au);  // vol = 42
    bus.write16(0x00010002u, 0x0015u);  // vol = 21
    bus.write16(0x00010100u, 0x0190u);  // per = 400
    bus.write16(0x00010102u, 0x0190u);
    bus.write16(0x00010200u, 0x7F00u);

    custom.write16(0x0A0u, 0x0001u); custom.write16(0x0A2u, 0x0000u);  // AUD0LC = $010000
    custom.write16(0x0A4u, 2u);       custom.write16(0x0A6u, 100u);     // AUD0LEN=2, AUD0PER=100
    custom.write16(0x0B0u, 0x0001u); custom.write16(0x0B2u, 0x0100u);  // AUD1LC = $010100
    custom.write16(0x0B4u, 2u);       custom.write16(0x0B6u, 100u);
    custom.write16(0x0C0u, 0x0001u); custom.write16(0x0C2u, 0x0200u);  // AUD2LC = $010200
    custom.write16(0x0C4u, 1u);       custom.write16(0x0C6u, 200u);

    custom.write16(0x09Eu, 0x8021u);  // ADKCON: SET | USE0V1 | USE1P2
    custom.write16(0x096u, 0x8207u);  // DMACON: SET | DMAEN | AUD0EN | AUD1EN | AUD2EN

    bool dummy_idx = false;
    // Tick past startup (~227 CCK = 454 CPU cycles) -> CH0 sets CH1.vol=42, CH1 sets CH2.per=400
    custom.tick_cpu_cycles(500u, false, false, dummy_idx);
    // Verify via capture_state()
    const auto st1 = custom.capture_state();
    EXPECT_EQ(st1.audio[1].vol, 42u);
    EXPECT_EQ(st1.audio[2].per, 400u);

    // 2. Denise pixel-accurate CLXDAT ($DFF00E): PF1 vs PF2 vs SPR0 vs SPR2
    custom.write16(0x096u, 0x0007u);  // Disable audio DMA
    custom.write16(0x096u, 0x8320u);  // DMACON: DMAEN | BPLEN | SPREN
    custom.write16(0x100u, 0x2600u);  // BPLCON0: 2 bitplanes + Dual Playfield (DPF=1)
    custom.write16(0x092u, 0x0038u);  // DDFSTRT
    custom.write16(0x094u, 0x00D0u);  // DDFSTOP
    custom.write16(0x08Eu, 0x2C81u);  // DIWSTRT
    custom.write16(0x090u, 0xF4C1u);  // DIWSTOP

    // Bitplane 1 (PF1) & Bitplane 2 (PF2) both have 0xFFFF at word 0 of line 60
    for (uint32_t i = 0; i < 40u * 80u; i += 2u) {
        bus.write16(0x00020000u + i, 0xFFFFu);
        bus.write16(0x00024000u + i, 0xFFFFu);
    }
    custom.write16(0x0E0u, 0x0002u); custom.write16(0x0E2u, 0x0000u);
    custom.write16(0x0E4u, 0x0002u); custom.write16(0x0E6u, 0x4000u);

    // Sprite 0 and Sprite 2 overlapping at HSTART=$40 (pixel x=0 inside display) on lines 50..70
    bus.write16(0x00028000u, 0x3240u);  // VSTART=50, HSTART=$80
    bus.write16(0x00028002u, 0x4600u);  // VSTOP=70
    bus.write16(0x00028004u, 0xFFFFu);  // Sprite data A
    bus.write16(0x00028006u, 0x0000u);  // Sprite data B
    bus.write16(0x00028008u, 0x0000u); bus.write16(0x0002800Au, 0x0000u);

    bus.write16(0x00029000u, 0x3240u);
    bus.write16(0x00029002u, 0x4600u);
    bus.write16(0x00029004u, 0xFFFFu);
    bus.write16(0x00029006u, 0x0000u);
    bus.write16(0x00029008u, 0x0000u); bus.write16(0x0002900Au, 0x0000u);

    custom.write16(0x120u, 0x0002u); custom.write16(0x122u, 0x8000u);  // SPR0PT
    custom.write16(0x128u, 0x0002u); custom.write16(0x12Au, 0x9000u);  // SPR2PT
    custom.write16(0x098u, 0x00C3u);  // CLXCON: ENBP1|ENBP2 (bits 6,7) + MVBP1|MVBP2 (bits 0,1)

    // Advance a full frame so lines 50..70 are rendered
    for (int f = 0; f < 312; ++f) {
        custom.tick_cpu_cycles(454u, false, false, dummy_idx);
    }
    const uint16_t clx1 = custom.read16(0x00Eu);
    const uint16_t clx2 = custom.read16(0x00Eu);
    // Expect PF1vsPF2 (bit 0), PF1vsSPR0/1 (bit 1), PF1vsSPR2/3 (bit 2),
    // PF2vsSPR0/1 (bit 5), PF2vsSPR2/3 (bit 6), SPR0/1vsSPR2/3 (bit 9)
    EXPECT_EQ((clx1 & 0x0267u), 0x0267u);
    EXPECT_EQ(clx2, 0x0000u);

    // 3. BLTPRI (DMACON bit 10) accelerates Blitter compared to shared mode
    auto run_blit = [&](bool nasty) -> uint32_t {
        custom.write16(0x096u, 0x7FFFu);  // Clear all DMACON
        custom.write16(0x096u, nasty ? 0x8640u : 0x8240u);  // DMAEN | BLTEN | (BLTPRI)
        custom.write16(0x040u, 0x09F0u);  // A->D copy
        custom.write16(0x042u, 0x0000u);
        custom.write16(0x050u, 0x0003u); custom.write16(0x052u, 0x0000u);  // BLTAPT = $030000
        custom.write16(0x054u, 0x0004u); custom.write16(0x056u, 0x0000u);  // BLTDPT = $040000
        custom.write16(0x064u, 0x0000u); custom.write16(0x066u, 0x0000u);
        custom.write16(0x058u, static_cast<uint16_t>((32u << 6) | 16u));   // 16x32 = 512 words
        uint32_t cyc = 0;
        while ((custom.read16(0x002u) & 0x4000u) != 0u && cyc < 50000u) {
            custom.tick_cpu_cycles(4u, false, false, dummy_idx);
            cyc += 4u;
        }
        return cyc;
    };
    const uint32_t cyc_shared = run_blit(false);
    const uint32_t cyc_nasty = run_blit(true);
    EXPECT_EQ(cyc_nasty < cyc_shared, true);

    // 4. Floppy drive sound panning: right-side for A500/A600/A1200, centered for A4000
    {
        auto measure_lr = [&](amiga::AmigaModel model) -> std::pair<float, float> {
            amiga::Amiga500 m;
            m.set_model(model);
            m.reset();
            // Trigger step click on DF0 (select DF0 + pulse STEP)
            m.floppy(0).write_cia_b_prb(0xF7u);  // /SEL0 = 0, /STEP = 1
            m.floppy(0).write_cia_b_prb(0xF6u);  // /STEP = 0 (falling edge -> step!)
            m.floppy(0).write_cia_b_prb(0xF7u);
            bool idx = false;
            m.custom().tick_cpu_cycles(4000u, false, false, idx);
            std::vector<float> buf(512u * 2u, 0.0f);
            const size_t got = m.custom().read_audio(buf.data(), 512u);
            float max_l = 0.0f, max_r = 0.0f;
            for (size_t i = 0; i < got; ++i) {
                max_l = std::max(max_l, std::abs(buf[i * 2u]));
                max_r = std::max(max_r, std::abs(buf[i * 2u + 1u]));
            }
            return {max_l, max_r};
        };
        auto [a500_l, a500_r] = measure_lr(amiga::AmigaModel::A500);
        auto [a1200_l, a1200_r] = measure_lr(amiga::AmigaModel::A1200);
        auto [a4000_l, a4000_r] = measure_lr(amiga::AmigaModel::A4000);
        EXPECT_EQ(a500_r > a500_l * 10.0f, true);
        EXPECT_EQ(a1200_r > a1200_l * 10.0f, true);
        EXPECT_EQ(std::abs(a4000_r - a4000_l) < 0.0001f && a4000_r > 0.001f, true);
    }
}

void test_fat_gary_bus_error_and_native_ide() {
    // 1. Fat Gary TOENB ($00DE0001 bit 7) Bus Error on A4000 (68030)
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A4000);
        m.reset();
        // Disable OVL so $00000000.. is Chip RAM
        m.bus().write8(0x00BFE201u, 0x03u);
        m.bus().write8(0x00BFE001u, 0x00u);
        m.bus().write32(0x000000u, 0x00010000u);  // Initial SSP
        m.bus().write32(0x000004u, 0x00001000u);  // Initial PC
        m.bus().write32(0x000008u, 0x00002000u);  // Vector 2 (Bus Error) handler
        m.bus().write16(0x002000u, 0x4E71u);      // NOP at handler

        uint32_t pc = 0x001000u;
        auto emit16 = [&](uint16_t w) {
            m.bus().write16(pc, w);
            pc += 2u;
        };
        // MOVE.B #$00, $00DE0001.L (disable Fat Gary TOENB)
        emit16(0x13FCu); emit16(0x0000u); emit16(0x00DEu); emit16(0x0001u);
        // MOVE.B $10000000.L, D0 (TOENB=0 -> no Bus Error, returns 0xFF)
        emit16(0x1039u); emit16(0x1000u); emit16(0x0000u);
        // MOVE.B #$80, $00DE0001.L (enable Fat Gary TOENB)
        emit16(0x13FCu); emit16(0x0080u); emit16(0x00DEu); emit16(0x0001u);
        // MOVE.B $00E80000.L, D1 (AutoConfig space must NOT fault even with TOENB=1)
        emit16(0x1239u); emit16(0x00E8u); emit16(0x0000u);
        // MOVE.B $10000000.L, D2 (unmapped read with TOENB=1 -> Bus Error!)
        emit16(0x1439u); emit16(0x1000u); emit16(0x0000u);

        m.cpu().reset();
        EXPECT_EQ(m.bus().read8(0x00DE0001u), 0x80u);

        m.cpu().step();  // MOVE.B #$00, $00DE0001.L
        EXPECT_EQ(m.bus().read8(0x00DE0001u), 0x00u);

        m.cpu().step();  // MOVE.B $10000000.L, D0
        EXPECT_EQ(m.cpu().pc(), 0x00100Eu);
        EXPECT_EQ(m.cpu().d(0) & 0xFFu, 0xFFu);

        m.cpu().step();  // MOVE.B #$80, $00DE0001.L
        EXPECT_EQ(m.bus().read8(0x00DE0001u), 0x80u);

        m.cpu().step();  // MOVE.B $00E80000.L, D1 (must not fault)
        EXPECT_EQ(m.cpu().pc(), 0x00101Cu);

        m.cpu().step();  // MOVE.B $10000000.L, D2 -> vector 2 Bus Error
        EXPECT_EQ(m.cpu().pc(), 0x002000u);
        const uint32_t sp = m.cpu().a(7);
        const uint16_t fmt_vec = m.bus().read16(sp + 6u);
        EXPECT_EQ((fmt_vec >> 12) & 0xFu, 0xAu);     // 68030 Format $A short bus fault frame
        EXPECT_EQ(fmt_vec & 0x0FFFu, 0x0008u);       // Vector 2 offset ($08)

        // Also verify unmapped write faults when TOENB=1
        m.bus().write32(0x000004u, 0x00001100u);
        m.bus().write16(0x001100u, 0x13FCu);         // MOVE.B #$55, $10000000.L
        m.bus().write16(0x001102u, 0x0055u);
        m.bus().write16(0x001104u, 0x1000u);
        m.bus().write16(0x001106u, 0x0000u);
        m.cpu().reset();
        m.bus().write8(0x00DE0001u, 0x80u);
        m.cpu().step();
        EXPECT_EQ(m.cpu().pc(), 0x002000u);
    }

    // 2. Optional .hdf routing via native Gayle IDE ($DD2000 / $DA2000)
    {
        const std::string tmp_hdf = "/tmp/amiga_emu_test_ide.hdf";
        {
            std::vector<uint8_t> img(64u * 1024u, 0u);
            const char sig[] = "IDE_TEST";
            std::memcpy(img.data(), sig, 8u);
            std::ofstream ofs(tmp_hdf, std::ios::binary | std::ios::trunc);
            ofs.write(reinterpret_cast<const char*>(img.data()), static_cast<std::streamsize>(img.size()));
        }

        // A4000 with native IDE enabled -> routes unit 0 to gayle_ide_ ($DD2000)
        amiga::Amiga500 a4000;
        a4000.set_model(amiga::AmigaModel::A4000);
        a4000.set_native_ide_enabled(true);
        EXPECT_EQ(a4000.native_ide_enabled(), true);
        EXPECT_EQ(a4000.add_hdf(tmp_hdf), size_t{0});
        EXPECT_EQ(a4000.gayle_ide().attached(), true);
        EXPECT_EQ(a4000.hd().unit_count(), size_t{0});

        // Read sector 0 via A4000 IDE registers ($00DD2000)
        a4000.bus().write8(0x00DD2018u, 0xE0u);  // Drive/Head: LBA, drive 0
        a4000.bus().write8(0x00DD2008u, 0x01u);  // Sector count = 1
        a4000.bus().write8(0x00DD200Cu, 0x00u);  // LBA 0..7
        a4000.bus().write8(0x00DD2010u, 0x00u);  // LBA 8..15
        a4000.bus().write8(0x00DD2014u, 0x00u);  // LBA 16..23
        a4000.bus().write8(0x00DD201Cu, 0x20u);  // CMD: READ SECTORS
        const uint16_t w0 = a4000.bus().read16(0x00DD2000u);
        const uint16_t w1 = a4000.bus().read16(0x00DD2000u);
        EXPECT_EQ(w0, 0x4944u);  // "ID"
        EXPECT_EQ(w1, 0x455Fu);  // "E_"

        a4000.remove_hdf(0);
        EXPECT_EQ(a4000.gayle_ide().attached(), false);

        // Regression test: Alternate-register-page accesses ($00DD3000 / $00DA3000) must not infinitely recurse
        EXPECT_EQ(a4000.add_hdf(tmp_hdf), size_t{0});
        EXPECT_EQ(a4000.bus().read16(0x00DD3000u), 0xFFFFu);
        a4000.bus().write16(0x00DD3000u, 0x1234u);
        a4000.remove_hdf(0);

        // A1200 with native IDE enabled -> routes unit 0 to gayle_ide_ ($DA2000)
        amiga::Amiga500 a1200;
        a1200.set_model(amiga::AmigaModel::A1200);
        a1200.set_native_ide_enabled(true);
        EXPECT_EQ(a1200.add_hdf(tmp_hdf), size_t{0});
        EXPECT_EQ(a1200.gayle_ide().attached(), true);
        EXPECT_EQ(a1200.hd().unit_count(), size_t{0});

        // Toggling back to false re-routes to AutoConfig HD controller
        a1200.set_native_ide_enabled(false);
        EXPECT_EQ(a1200.gayle_ide().attached(), false);
        EXPECT_EQ(a1200.hd().unit_count(), size_t{1});

        std::remove(tmp_hdf.c_str());
    }
}

void test_ipf_format_and_drive_mechanics() {
    auto push_be32 = [](std::vector<uint8_t>& buf, uint32_t v) {
        buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
        buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
        buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
        buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    };
    auto crc32 = [](const uint8_t* p, size_t len, bool zero_crc) -> uint32_t {
        uint32_t c = 0xFFFFFFFFu;
        for (size_t i = 0; i < len; ++i) {
            const uint8_t b = (zero_crc && i >= 8u && i < 12u) ? 0u : p[i];
            c ^= b;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) ? ((c >> 1) ^ 0xEDB88320u) : (c >> 1);
            }
        }
        return c ^ 0xFFFFFFFFu;
    };
    auto finalize_rec = [&](std::vector<uint8_t>& buf, size_t start) {
        const uint32_t len = static_cast<uint32_t>(buf.size() - start);
        buf[start + 4u] = static_cast<uint8_t>((len >> 24) & 0xFFu);
        buf[start + 5u] = static_cast<uint8_t>((len >> 16) & 0xFFu);
        buf[start + 6u] = static_cast<uint8_t>((len >> 8) & 0xFFu);
        buf[start + 7u] = static_cast<uint8_t>(len & 0xFFu);
        const uint32_t c = crc32(buf.data() + start, len, true);
        buf[start + 8u] = static_cast<uint8_t>((c >> 24) & 0xFFu);
        buf[start + 9u] = static_cast<uint8_t>((c >> 16) & 0xFFu);
        buf[start + 10u] = static_cast<uint8_t>((c >> 8) & 0xFFu);
        buf[start + 11u] = static_cast<uint8_t>(c & 0xFFu);
    };

    // 1. Synthetic CAPS .ipf image with Sync ($4489), Data, Gap, and Fuzzy chunks
    std::vector<uint8_t> ipf;
    // CAPS record (12 bytes)
    {
        const size_t s = ipf.size();
        ipf.insert(ipf.end(), {'C', 'A', 'P', 'S'});
        push_be32(ipf, 0u);
        push_be32(ipf, 0u);
        finalize_rec(ipf, s);
    }
    // INFO record (96 bytes)
    {
        const size_t s = ipf.size();
        ipf.insert(ipf.end(), {'I', 'N', 'F', 'O'});
        push_be32(ipf, 0u); push_be32(ipf, 0u);
        push_be32(ipf, 1u); push_be32(ipf, 1u); push_be32(ipf, 1u);
        for (int i = 0; i < 18; ++i) push_be32(ipf, 0u);
        finalize_rec(ipf, s);
    }
    // IMGE record (80 bytes) for track 0, side 0, data_key 1
    {
        const size_t s = ipf.size();
        ipf.insert(ipf.end(), {'I', 'M', 'G', 'E'});
        push_be32(ipf, 0u); push_be32(ipf, 0u);
        push_be32(ipf, 0u);      // track
        push_be32(ipf, 0u);      // side
        push_be32(ipf, 2u);      // density
        push_be32(ipf, 1u);      // signal_type
        push_be32(ipf, 12500u);  // track_bytes
        push_be32(ipf, 0u);      // start_byte_pos
        push_be32(ipf, 0u);      // start_bit_pos
        push_be32(ipf, 160u);    // data_bits
        push_be32(ipf, 160u);    // gap_bits
        push_be32(ipf, 100000u); // track_bits
        push_be32(ipf, 1u);      // block_count
        push_be32(ipf, 0u);      // encoder_process
        push_be32(ipf, 0u);      // track_flags
        push_be32(ipf, 1u);      // data_key
        push_be32(ipf, 0u); push_be32(ipf, 0u); push_be32(ipf, 0u);
        finalize_rec(ipf, s);
    }
    // DATA payload: 1 block descriptor (32 bytes) + stream
    std::vector<uint8_t> payload;
    push_be32(payload, 160u);  // data_bits (20 MFM bytes)
    push_be32(payload, 160u);  // gap_bits
    push_be32(payload, 20u);   // data_bytes
    push_be32(payload, 20u);   // gap_bytes
    push_be32(payload, 1u);    // encoder_type = CAPS
    push_be32(payload, 0u);    // block_flags
    push_be32(payload, 0xAAu); // gap_default
    push_be32(payload, 32u);   // data_offset
    // Stream: Data 2 bytes (0x00, 0x00) -> 4 MFM bytes; Sync 4 bytes ($4489 $4489); Data 6 bytes; End
    payload.push_back(0x22u); payload.push_back(2u); payload.push_back(0x00u); payload.push_back(0x00u);
    payload.push_back(0x21u); payload.push_back(4u);
    payload.push_back(0x44u); payload.push_back(0x89u); payload.push_back(0x44u); payload.push_back(0x89u);
    payload.push_back(0x22u); payload.push_back(6u);
    payload.insert(payload.end(), {0xDEu, 0xADu, 0xBEu, 0xEFu, 0xCAu, 0xFEu});
    payload.push_back(0x25u); payload.push_back(2u);  // Fuzzy 2 MFM bytes
    payload.push_back(0x00u);
    // DATA record (28 bytes) + payload
    {
        const size_t s = ipf.size();
        ipf.insert(ipf.end(), {'D', 'A', 'T', 'A'});
        push_be32(ipf, 0u); push_be32(ipf, 0u);
        push_be32(ipf, static_cast<uint32_t>(payload.size()));
        push_be32(ipf, 320u);
        push_be32(ipf, crc32(payload.data(), payload.size(), false));
        push_be32(ipf, 1u);  // data_key
        finalize_rec(ipf, s);
        ipf.insert(ipf.end(), payload.begin(), payload.end());
    }

    EXPECT_EQ(amiga::is_ipf_data(ipf.data(), ipf.size()), true);
    std::vector<amiga::IpfTrack> ipf_tracks;
    EXPECT_EQ(amiga::decode_ipf(ipf.data(), ipf.size(), ipf_tracks), true);
    EXPECT_EQ(ipf_tracks.size(), size_t{1});

    amiga::FloppyDrive fd;
    fd.reset();
    EXPECT_EQ(fd.insert_ipf(ipf.data(), ipf.size()), true);
    EXPECT_EQ(fd.write_protected(), true);
    bool idx = false;
    EXPECT_EQ(fd.sync_to_word(0x4489u, 64u, idx), true);
    EXPECT_EQ(fd.read_mfm_word(idx), 0x4489u);

    // Corrupted CRC-32 must be rejected
    std::vector<uint8_t> bad_ipf = ipf;
    bad_ipf[20] ^= 0xFFu;
    EXPECT_EQ(amiga::decode_ipf(bad_ipf.data(), bad_ipf.size(), ipf_tracks), false);

    // 2. Real downloaded .ipf demo images (if present)
    const char* sample_ipfs[] = {
        "/Users/tomasz/AmigaEmu/Floppies/Demos/Shadow of the Beast (demo-rolling) (1989)(Psygnosis).ipf",
        "/Users/tomasz/AmigaEmu/Floppies/Demos/Rally Cross Challenge (demo-rolling) (1989)(Anco).ipf"
    };
    for (const char* path : sample_ipfs) {
        std::ifstream f(path, std::ios::binary);
        if (f.good()) {
            amiga::FloppyDrive real_fd;
            real_fd.reset();
            EXPECT_EQ(real_fd.insert_adf_file(path), true);
            bool real_idx = false;
            EXPECT_EQ(real_fd.sync_to_word(0x4489u, 6400u, real_idx), true);
        }
    }
    // Verify all 11 sectors on Track 0 Side 0 of Shadow of the Beast (100,150-bit wrap) have valid data checksums
    {
        const char* sotb = sample_ipfs[0];
        std::ifstream f(sotb, std::ios::binary);
        if (f.good()) {
            amiga::FloppyDrive sotb_fd;
            sotb_fd.reset();
            EXPECT_EQ(sotb_fd.insert_adf_file(sotb), true);
            for (int sec = 0; sec < 11; ++sec) {
                bool s_idx = false;
                EXPECT_EQ(sotb_fd.sync_to_word(0x4489u, 7000u, s_idx), true);
                uint16_t w = sotb_fd.read_mfm_word(s_idx);
                if (w == 0x4489u) w = sotb_fd.read_mfm_word(s_idx);
                for (int i = 0; i < 23; ++i) (void)sotb_fd.read_mfm_word(s_idx);
                const uint32_t d_odd_s = (static_cast<uint32_t>(sotb_fd.read_mfm_word(s_idx)) << 16) | sotb_fd.read_mfm_word(s_idx);
                const uint32_t d_even_s = (static_cast<uint32_t>(sotb_fd.read_mfm_word(s_idx)) << 16) | sotb_fd.read_mfm_word(s_idx);
                const uint32_t data_stored = ((d_odd_s & 0x55555555u) << 1) | (d_even_s & 0x55555555u);
                uint32_t data_calc = 0;
                for (int i = 0; i < 256; ++i) {
                    const uint32_t l = (static_cast<uint32_t>(sotb_fd.read_mfm_word(s_idx)) << 16) | sotb_fd.read_mfm_word(s_idx);
                    data_calc ^= l;
                }
                data_calc &= 0x55555555u;
                EXPECT_EQ(data_calc, data_stored);
            }
        }
    }

    // 3. Drive mechanics: motor spin-up (/RDY), step settle, DSKCHANGE latch, and INDEX pulse
    fd.reset();
    EXPECT_EQ(fd.insert_ipf(ipf.data(), ipf.size()), true);
    // Select DF0 with /MTR=0 -> motor_on=true, motor_ready=false (/RDY bit 5 == 1)
    fd.write_cia_b_prb(0x77u);
    EXPECT_EQ(fd.motor_on(), true);
    EXPECT_EQ(fd.motor_ready(), false);
    EXPECT_EQ((fd.cia_a_status_bits() & 0x20u) != 0u, true);

    fd.tick_cycles(amiga::FloppyDrive::MOTOR_SPINUP_CYCLES);
    EXPECT_EQ(fd.motor_ready(), true);
    EXPECT_EQ((fd.cia_a_status_bits() & 0x20u) == 0u, true);

    // Step inward -> step settle timer active, clears after STEP_SETTLE_CYCLES
    fd.write_cia_b_prb(0x75u);  // DIR=0 (inward), /STEP=1
    fd.write_cia_b_prb(0x74u);  // /STEP=0
    EXPECT_EQ(fd.cylinder(), 1u);
    EXPECT_EQ(fd.is_step_settling(), true);
    fd.tick_cycles(amiga::FloppyDrive::STEP_SETTLE_CYCLES);
    EXPECT_EQ(fd.is_step_settling(), false);

    // Eject -> /CHNG=0; re-insert -> /CHNG stays 0 until STEP pulse
    fd.eject();
    EXPECT_EQ((fd.cia_a_status_bits() & 0x04u) == 0u, true);
    EXPECT_EQ(fd.insert_ipf(ipf.data(), ipf.size()), true);
    EXPECT_EQ((fd.cia_a_status_bits() & 0x04u) == 0u, true);
    fd.write_cia_b_prb(0x77u);  // /STEP=1, DIR=1 (outward)
    fd.write_cia_b_prb(0x76u);  // /STEP=0
    EXPECT_EQ((fd.cia_a_status_bits() & 0x04u) != 0u, true);

    // Full revolution fires out_index == true
    bool saw_index = false;
    for (size_t i = 0; i < 7000u; ++i) {
        bool w_idx = false;
        (void)fd.read_mfm_word(w_idx);
        if (w_idx) {
            saw_index = true;
            break;
        }
    }
    EXPECT_EQ(saw_index, true);
}

void test_a2065_zorro2_ethernet_and_slirp() {
    amiga::Amiga500 a4000;
    a4000.set_model(amiga::AmigaModel::A4000);
    a4000.set_fast_ram_mb(64u);  // Zorro III Fast RAM ($FF000000) so A2065 is first on Zorro II ($E80000)
    a4000.set_a2065_inserted(true);
    a4000.a2065().set_host_net_enabled(false);  // Pure local SLIRP (ARP/ICMP/DHCP) without host sockets
    a4000.reset();

    // 1. Zorro II AutoConfig ($00E80000): 64 KB ($C1), Product $70 (112), Manufacturer $0202 (Commodore)
    auto dec_inv_byte = [&](uint32_t off) -> uint8_t {
        const uint8_t hi = static_cast<uint8_t>((~a4000.bus().read8(0x00E80000u + off) >> 4) & 0x0Fu);
        const uint8_t lo = static_cast<uint8_t>((~a4000.bus().read8(0x00E80000u + off + 2u) >> 4) & 0x0Fu);
        return static_cast<uint8_t>((hi << 4) | lo);
    };
    for (int slot = 0; slot < 8; ++slot) {
        if (dec_inv_byte(0x04u) == 0x70u && dec_inv_byte(0x10u) == 0x02u) break;
        a4000.bus().write8(0x00E8004Cu, 0x00u);  // Shut up preceding AutoConfig board
    }
    EXPECT_EQ(a4000.bus().read8(0x00E80000u) & 0xF0u, 0xC0u);
    EXPECT_EQ(a4000.bus().read8(0x00E80002u) & 0xF0u, 0x10u);
    EXPECT_EQ(dec_inv_byte(0x04u), 0x70u);  // Product 112 (A2065)
    EXPECT_EQ(dec_inv_byte(0x10u), 0x02u);  // Manufacturer hi
    EXPECT_EQ(dec_inv_byte(0x14u), 0x02u);  // Manufacturer lo

    // Configure board at $00E90000
    a4000.bus().write8(0x00E80048u, 0xE9u);
    EXPECT_EQ(a4000.a2065().configured(), true);
    EXPECT_EQ(a4000.a2065().base_address(), 0x00E90000u);

    // 2. Write LANCE InitBlock at SRAM +$0000 ($00E98000)
    const uint32_t sram = 0x00E98000u;
    a4000.bus().write16(sram + 0u, 0x0000u);   // MODE = normal
    // PADR = 00:80:10:80:12:34
    const uint8_t mac[6] = {0x00, 0x80, 0x10, 0x80, 0x12, 0x34};
    for (uint32_t i = 0; i < 6; ++i) a4000.bus().write8(sram + 2u + i, mac[i]);
    // RX ring at +$0100 (len=1 -> RLEN=0), TX ring at +$0200 (len=1 -> TLEN=0)
    a4000.bus().write16(sram + 16u, 0x0100u);
    a4000.bus().write16(sram + 18u, 0x0000u);
    a4000.bus().write16(sram + 20u, 0x0200u);
    a4000.bus().write16(sram + 22u, 0x0000u);

    // RX descriptor 0 at +$0100 -> buffer at +$1000, size 1536 bytes (-1536 = 0xFA00)
    a4000.bus().write16(sram + 0x0100u, 0x1000u);
    a4000.bus().write16(sram + 0x0102u, 0x8000u);  // OWN = 1 (LANCE)
    a4000.bus().write16(sram + 0x0104u, 0xFA00u);
    a4000.bus().write16(sram + 0x0106u, 0x0000u);

    // Program CSR1=0, CSR2=0, then CSR0 = INEA | STRT | INIT (0x0043)
    const uint32_t rdp = 0x00E94000u;
    const uint32_t rap = 0x00E94002u;
    a4000.bus().write16(rap, 1u); a4000.bus().write16(rdp, 0x0000u);
    a4000.bus().write16(rap, 2u); a4000.bus().write16(rdp, 0x0000u);
    a4000.bus().write16(rap, 0u); a4000.bus().write16(rdp, 0x0043u);

    const uint16_t csr0 = a4000.bus().read16(rdp);
    EXPECT_EQ((csr0 & 0x01F0u), 0x01F0u);  // IDON | INTR | INEA | RXON | TXON
    EXPECT_EQ(a4000.a2065().irq_pending(), true);
    a4000.bus().write16(rdp, 0x0140u);     // Clear IDON, keep INEA

    // 3. Transmit ARP Request for 10.0.2.2 -> SLIRP replies with ARP Reply into RX ring
    const uint8_t arp_req[42] = {
        0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
        0x00,0x80,0x10,0x80,0x12,0x34,
        0x08,0x06,
        0x00,0x01, 0x08,0x00, 6, 4, 0x00,0x01,
        0x00,0x80,0x10,0x80,0x12,0x34, 10,0,2,15,
        0x00,0x00,0x00,0x00,0x00,0x00, 10,0,2,2
    };
    for (uint32_t i = 0; i < 42u; ++i) a4000.bus().write8(sram + 0x2000u + i, arp_req[i]);
    a4000.bus().write16(sram + 0x0200u, 0x2000u);
    a4000.bus().write16(sram + 0x0202u, 0x8300u);  // OWN | STP | ENP
    a4000.bus().write16(sram + 0x0204u, static_cast<uint16_t>((-42) & 0xFFFF));
    a4000.bus().write16(rdp, 0x0048u);             // INEA | TDMD

    EXPECT_EQ((a4000.bus().read16(rdp) & 0x0600u), 0x0600u);  // RINT | TINT
    EXPECT_EQ((a4000.bus().read16(sram + 0x0202u) & 0x8000u), 0u);  // TX OWN cleared
    EXPECT_EQ((a4000.bus().read16(sram + 0x0102u) & 0x8300u), 0x0300u);  // RX OWN cleared, STP|ENP set
    EXPECT_EQ(a4000.bus().read8(sram + 0x1000u + 12u), 0x08u);  // EtherType 0x0806
    EXPECT_EQ(a4000.bus().read8(sram + 0x1000u + 13u), 0x06u);
    EXPECT_EQ(a4000.bus().read8(sram + 0x1000u + 21u), 0x02u);  // ARP Reply opcode 2
}

void test_midi_uart_and_toccata_ahi() {
    // 1. Paula UART MIDI (SERPER = 113 -> 31,250 bps) TX & RX
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A500);
        m.reset();
        m.custom().write16(0x032u, 113u);  // SERPER = 31,250 bps MIDI
        m.custom().write16(0x030u, 0x0190u);
        m.custom().write16(0x030u, 0x013Cu);
        m.custom().write16(0x030u, 0x017Fu);

        uint8_t tx[8]{};
        EXPECT_EQ(m.custom().consume_midi_tx(tx, sizeof(tx)), size_t{3});
        EXPECT_EQ(tx[0], 0x90u);
        EXPECT_EQ(tx[1], 0x3Cu);
        EXPECT_EQ(tx[2], 0x7Fu);
        EXPECT_EQ(m.custom().serial_tx_buffer().empty(), true);

        m.custom().push_midi_rx(0x80u);
        m.custom().push_midi_rx(0x3Cu);
        bool idx = false;
        m.custom().tick_cpu_cycles(100u, false, false, idx);
        EXPECT_EQ((m.custom().read16(0x018u) & 0x40FFu), 0x4080u);  // RBF + 0x80
        m.custom().write16(0x09Cu, 0x0800u);                        // Clear RBF (bit 11)
        m.custom().tick_cpu_cycles(100u, false, false, idx);
        EXPECT_EQ((m.custom().read16(0x018u) & 0x40FFu), 0x403Cu);  // Next RX byte 0x3C
    }

    // 2. MacroSystem Toccata Zorro II 16-bit AHI sound card
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A4000);
        m.set_fast_ram_mb(64u);
        m.set_toccata_enabled(true);
        m.reset();

        auto dec_inv_byte = [&](uint32_t off) -> uint8_t {
            const uint8_t hi = static_cast<uint8_t>((~m.bus().read8(0x00E80000u + off) >> 4) & 0x0Fu);
            const uint8_t lo = static_cast<uint8_t>((~m.bus().read8(0x00E80000u + off + 2u) >> 4) & 0x0Fu);
            return static_cast<uint8_t>((hi << 4) | lo);
        };
        for (int slot = 0; slot < 8; ++slot) {
            if (dec_inv_byte(0x04u) == 0x0Cu && dec_inv_byte(0x10u) == 0x47u) break;
            m.bus().write8(0x00E8004Cu, 0x00u);
        }
        EXPECT_EQ(dec_inv_byte(0x04u), 0x0Cu);  // Product 12 (Toccata)
        EXPECT_EQ(dec_inv_byte(0x10u), 0x47u);  // Manufacturer 0x4754
        EXPECT_EQ(dec_inv_byte(0x14u), 0x54u);

        m.bus().write8(0x00E80048u, 0xE9u);     // Configure at $00E90000
        EXPECT_EQ(m.toccata().configured(), true);

        // Configure AD1848: reg 8 = 0xDE (48 kHz, stereo, 16-bit BE), reg 9 = 0x01 (Play Enable)
        m.bus().write8(0x00E94000u, 8u);
        m.bus().write8(0x00E94001u, 0xDEu);
        m.bus().write8(0x00E94000u, 9u);
        m.bus().write8(0x00E94001u, 0x01u);

        // Push 16-bit signed stereo PCM frames (+16384 L, -16384 R) into FIFO ($00E92000)
        for (int i = 0; i < 64; ++i) {
            m.bus().write16(0x00E92000u, 0x4000u);
            m.bus().write16(0x00E92000u, 0xC000u);
        }
        bool idx = false;
        m.custom().tick_cpu_cycles(1480u, false, false, idx);  // ~10 audio frames at 48 kHz
        std::vector<float> audio(32u * 2u, 0.0f);
        const size_t got = m.custom().read_audio(audio.data(), 32u);
        EXPECT_EQ(got > 0u, true);
        bool saw_stereo = false;
        for (size_t i = 0; i < got; ++i) {
            if (audio[i * 2u] > 0.3f && audio[i * 2u + 1u] < -0.3f) {
                saw_stereo = true;
                break;
            }
        }
        EXPECT_EQ(saw_stereo, true);
    }
}

void test_atapi_cdrom_and_cdda() {
    std::printf("Running test_atapi_cdrom_and_cdda...\n");
    const std::string bin_path = "/tmp/amiga_emu_test_disc.bin";
    const std::string cue_path = "/tmp/amiga_emu_test_disc.cue";
    {
        // Track 1: 2 sectors MODE1/2048 (4096 bytes), Track 2: 2 sectors AUDIO (2 * 2352 bytes)
        std::ofstream bf(bin_path, std::ios::binary | std::ios::trunc);
        std::vector<uint8_t> sec0(2048, 0);
        sec0[0] = 0x01;
        std::memcpy(sec0.data() + 1, "CD001", 5);
        std::vector<uint8_t> sec1(2048, 0xA5);
        bf.write(reinterpret_cast<const char*>(sec0.data()), 2048);
        bf.write(reinterpret_cast<const char*>(sec1.data()), 2048);

        // Track 2 audio (constant +16000 PCM sample)
        std::vector<uint8_t> aud(2 * 2352, 0);
        for (size_t i = 0; i < aud.size(); i += 4) {
            aud[i] = 0x80; aud[i + 1] = 0x3E;      // +16000 LE
            aud[i + 2] = 0x80; aud[i + 3] = 0x3E;  // +16000 LE
        }
        bf.write(reinterpret_cast<const char*>(aud.data()), static_cast<std::streamsize>(aud.size()));
    }
    {
        std::ofstream cf(cue_path, std::ios::trunc);
        cf << "FILE \"amiga_emu_test_disc.bin\" BINARY\n";
        cf << "  TRACK 01 MODE1/2048\n";
        cf << "    INDEX 01 00:00:00\n";
        cf << "  TRACK 02 AUDIO\n";
        cf << "    INDEX 01 00:00:02\n";
    }

    amiga::Amiga500 a1200;
    a1200.set_model(amiga::AmigaModel::A1200);
    EXPECT_EQ(a1200.gayle_ide().attach_cdrom(cue_path), true);
    EXPECT_EQ(a1200.gayle_ide().cdrom_attached(), true);
    EXPECT_EQ(a1200.gayle_ide().cdrom().tracks().size(), size_t{2});

    // Select Slave (Unit 1 = 0xB0) on Gayle IDE ($DA2000)
    a1200.bus().write8(0x00DA2018u, 0xB0u);
    // ATA IDENTIFY DEVICE (0xEC) must abort with ATAPI signature 0x14 / 0xEB
    a1200.bus().write8(0x00DA201Cu, 0xECu);
    EXPECT_EQ(a1200.bus().read8(0x00DA2010u), 0x14u);  // cyl_low
    EXPECT_EQ(a1200.bus().read8(0x00DA2014u), 0xEBu);  // cyl_high

    // ATAPI IDENTIFY PACKET DEVICE (0xA1)
    a1200.bus().write8(0x00DA201Cu, 0xA1u);
    const uint16_t id0 = a1200.bus().read16(0x00DA2000u);
    EXPECT_EQ(id0, 0x8580u);
    for (int i = 1; i < 256; ++i) {
        (void)a1200.bus().read16(0x00DA2000u);
    }

    // ATAPI PACKET (0xA0) -> READ(10) LBA 0, 1 sector
    a1200.bus().write8(0x00DA201Cu, 0xA0u);
    const uint16_t cdb_read[6] = {0x2800u, 0x0000u, 0x0000u, 0x0000u, 0x0100u, 0x0000u};
    for (uint16_t w : cdb_read) {
        a1200.bus().write16(0x00DA2000u, w);
    }
    EXPECT_EQ(a1200.bus().read16(0x00DA2000u), 0x0143u);  // 0x01, 'C'
    EXPECT_EQ(a1200.bus().read16(0x00DA2000u), 0x4430u);  // 'D', '0'
    for (int i = 2; i < 1024; ++i) {
        (void)a1200.bus().read16(0x00DA2000u);
    }

    // ATAPI PACKET -> PLAY AUDIO(10) LBA 2, 2 sectors + mix_cdda_audio
    a1200.bus().write8(0x00DA201Cu, 0xA0u);
    const uint16_t cdb_play[6] = {0x4500u, 0x0000u, 0x0002u, 0x0000u, 0x0200u, 0x0000u};
    for (uint16_t w : cdb_play) {
        a1200.bus().write16(0x00DA2000u, w);
    }
    EXPECT_EQ(a1200.gayle_ide().cdrom().is_playing_audio(), true);
    float stereo[128 * 2]{};
    a1200.gayle_ide().cdrom().mix_cdda_audio(stereo, 128, 48000);
    EXPECT_EQ((stereo[0] > 0.1f && stereo[1] > 0.1f), true);

    a1200.gayle_ide().detach_cdrom();
    std::remove(cue_path.c_str());
    std::remove(bin_path.c_str());
}

void test_cd32_akiko_c2p_nvram_and_pad() {
    std::printf("Running test_cd32_akiko_c2p_nvram_and_pad...\n");
    amiga::Amiga500 cd32;
    cd32.set_model(amiga::AmigaModel::CD32);
    EXPECT_EQ(cd32.bus().read32(0x00B80000u), 0xC0CACAFEu);

    // 1. Akiko Chunky-to-Planar (C2P) at $B80038
    // Write 32 pixels all with value 0xAA (binary 10101010: odd planes = 1, even planes = 0)
    for (int i = 0; i < 8; ++i) {
        cd32.bus().write32(0x00B80038u, 0xAAAAAAAAu);
    }
    EXPECT_EQ(cd32.bus().read32(0x00B80038u), 0x00000000u);  // Plane 0
    EXPECT_EQ(cd32.bus().read32(0x00B80038u), 0xFFFFFFFFu);  // Plane 1
    EXPECT_EQ(cd32.bus().read32(0x00B80038u), 0x00000000u);  // Plane 2
    EXPECT_EQ(cd32.bus().read32(0x00B80038u), 0xFFFFFFFFu);  // Plane 3

    // 2. Akiko I2C NVRAM ($B80030: bit7=SCL, bit6=SDA)
    auto i2c_set = [&](bool scl, bool sda) {
        cd32.bus().write8(0x00B80030u, static_cast<uint8_t>((scl ? 0x80u : 0u) | (sda ? 0x40u : 0u)));
    };
    auto i2c_send_byte = [&](uint8_t b) {
        for (int bit = 7; bit >= 0; --bit) {
            const bool d = ((b >> bit) & 1u) != 0u;
            i2c_set(false, d);
            i2c_set(true, d);
        }
        i2c_set(false, true);
        i2c_set(true, true);  // 9th ACK clock
    };
    i2c_set(true, true);
    i2c_set(true, false);   // START
    i2c_send_byte(0xA0u);   // Write device 0
    i2c_send_byte(0x10u);   // Word addr 0x10
    i2c_send_byte(0x5Au);   // Data 0x5A
    i2c_set(false, false);
    i2c_set(true, false);
    i2c_set(true, true);    // STOP
    EXPECT_EQ(cd32.akiko().nvram()[0x10u], 0x5Au);

    // 3. CD32 7-button pad serial shift via POTGO / POTGOR / CIA-A PRA
    // Buttons: Red (bit 1) | Yellow (bit 2) | Play (bit 6) = 0x0046
    cd32.custom().set_cd32_pad(1, 0x0046u);
    cd32.bus().write16(0x00DFF034u, 0x2000u);  // POTGO: OUTRX=1, DATRX=0 -> shift mode
    cd32.bus().write8(0x00BFE201u, 0xC0u);     // CIA-A DDRA: bits 6..7 output
    bool seq[9]{};
    for (int i = 0; i < 9; ++i) {
        const uint16_t pot = cd32.bus().read16(0x00DFF016u);
        seq[i] = (pot & 0x4000u) != 0u;  // active-low: false = pressed
        cd32.bus().write8(0x00BFE001u, 0x00u);
        cd32.bus().write8(0x00BFE001u, 0x80u);  // clock bit 7
    }
    EXPECT_EQ(seq[0], true);   // Blue released
    EXPECT_EQ(seq[1], false);  // Red pressed
    EXPECT_EQ(seq[2], false);  // Yellow pressed
    EXPECT_EQ(seq[3], true);   // Green released
    EXPECT_EQ(seq[4], true);   // Forward released
    EXPECT_EQ(seq[5], true);   // Reverse released
    EXPECT_EQ(seq[6], false);  // Play pressed
    EXPECT_EQ(seq[7], true);   // ID bit 1
    EXPECT_EQ(seq[8], false);  // ID bit 0

    // 4. Boot real CD32 Kickstart + Extended ROM if present on host
    const std::string cd32_rom = "/Users/tomasz/AmigaEmu/Kickstart/amiga-os-310-cd32.rom";
    const std::string cd32_ext = "/Users/tomasz/AmigaEmu/Kickstart/amiga-os-310-cd32-ext.rom";
    std::vector<uint8_t> r1, r2;
    if (amiga::load_kickstart_file(cd32_rom, r1) && amiga::load_kickstart_file(cd32_ext, r2)) {
        EXPECT_EQ(cd32.load_rom(r1.data(), r1.size()), true);
        EXPECT_EQ(cd32.load_ext_rom(r2.data(), r2.size()), true);
        cd32.reset();
        for (int i = 0; i < 5; ++i) {
            cd32.step_frame();
        }
        EXPECT_EQ((cd32.cpu().pc() >= 0x00E00000u || cd32.cpu().pc() < 0x00200000u), true);
    }
}

void test_joystick_and_cd32_controller_regression() {
    std::printf("Running test_joystick_and_cd32_controller_regression...\n");

    // 1. CIA-A PRA ($BFE001) active-low /FIR1 (bit 7) & /FIR0 (bit 6), immediate sync, and cross-sync
    {
        amiga::Amiga500 cd32;
        cd32.set_model(amiga::AmigaModel::CD32);
        cd32.reset();

        // Initially released: both /FIR0 (bit 6) and /FIR1 (bit 7) are high (1)
        EXPECT_EQ((cd32.bus().read8(0x00BFE001u) & 0xC0u), 0xC0u);

        // set_joystick_port updates CIA-A PRA immediately (without step_instruction) and syncs CD32 Blue/Red
        cd32.set_joystick_port(1, true, false, false, false, true, false);
        EXPECT_EQ((cd32.bus().read8(0x00BFE001u) & 0xC0u), 0x40u);  // /FIR1 = 0, /FIR0 = 1
        EXPECT_EQ(cd32.custom().cd32_pad_buttons(1), 0x0002u);       // Red synced

        cd32.set_joystick_port(0, false, true, false, false, true, true);
        EXPECT_EQ((cd32.bus().read8(0x00BFE001u) & 0xC0u), 0x00u);  // /FIR1 = 0, /FIR0 = 0
        EXPECT_EQ(cd32.custom().cd32_pad_buttons(0), 0x0003u);       // Blue | Red synced

        // set_cd32_pad updates CIA-A PRA /FIRx (Red = 0x0002) and POTGOR Blue (0x0001) immediately
        cd32.set_joystick_port(0, false, false, false, false, false, false);
        cd32.set_joystick_port(1, false, false, false, false, false, false);
        EXPECT_EQ((cd32.bus().read8(0x00BFE001u) & 0xC0u), 0xC0u);

        cd32.set_cd32_pad(1, 0x0046u);  // Red (0x0002) | Yellow (0x0004) | Play (0x0040)
        EXPECT_EQ((cd32.bus().read8(0x00BFE001u) & 0xC0u), 0x40u);  // /FIR1 = 0
        EXPECT_EQ((cd32.bus().read16(0x00DFF016u) & 0x4400u), 0x4400u);  // Blue not pressed

        // Cross-sync: set_joystick_port updates 0x0003 (Blue/Red) while preserving 0x007C (Yellow|Play = 0x0044)
        cd32.set_joystick_port(1, false, false, false, false, false, true);  // fire=false, fire2=true
        EXPECT_EQ(cd32.custom().cd32_pad_buttons(1), 0x0045u);               // Blue | Yellow | Play
        EXPECT_EQ((cd32.bus().read8(0x00BFE001u) & 0xC0u), 0xC0u);           // /FIR1 released
        EXPECT_EQ((cd32.bus().read16(0x00DFF016u) & 0x4400u), 0x0400u);      // Port 1 Fire2/Blue low

        // Same preservation check on Port 0
        cd32.set_cd32_pad(0, 0x0028u);  // Green (0x0008) | Reverse (0x0020)
        EXPECT_EQ((cd32.bus().read8(0x00BFE001u) & 0x40u), 0x40u);
        cd32.set_joystick_port(0, false, false, false, false, true, false);
        EXPECT_EQ(cd32.custom().cd32_pad_buttons(0), 0x002Au);               // Red | Green | Reverse
        EXPECT_EQ((cd32.bus().read8(0x00BFE001u) & 0x40u), 0x00u);           // /FIR0 = 0
    }

    // 2. POTGO ($DFF034) / POTGOR ($DFF016) driven-low pin reflection, 8-bit write8 merging, and non-shift Fire2/Blue
    {
        amiga::Amiga500 cd32;
        cd32.set_model(amiga::AmigaModel::CD32);
        cd32.reset();

        cd32.bus().write16(0x00DFF034u, 0xFF00u);
        EXPECT_EQ(cd32.bus().read16(0x00DFF016u), 0xFF00u);

        // Individual driven-low output pins: DATLX (0x0100), DATLY (0x0400), DATRX (0x1000), DATRY (0x4000)
        cd32.bus().write16(0x00DFF034u, 0x0200u);
        EXPECT_EQ(cd32.bus().read16(0x00DFF016u), 0xFE00u);
        cd32.bus().write16(0x00DFF034u, 0x0800u);
        EXPECT_EQ(cd32.bus().read16(0x00DFF016u), 0xFB00u);
        cd32.bus().write16(0x00DFF034u, 0x2000u);
        EXPECT_EQ(cd32.bus().read16(0x00DFF016u), 0xEF00u);
        cd32.bus().write16(0x00DFF034u, 0x8000u);
        EXPECT_EQ(cd32.bus().read16(0x00DFF016u), 0xBF00u);
        cd32.bus().write16(0x00DFF034u, 0xAA00u);
        EXPECT_EQ(cd32.bus().read16(0x00DFF016u), 0xAA00u);

        // 8-bit write8 byte-merging on $DFF034 (even) and $DFF035 (odd)
        cd32.bus().write16(0x00DFF034u, 0x20A5u);
        EXPECT_EQ(cd32.custom().potgo(), 0x20A5u);
        EXPECT_EQ(cd32.custom().cd32_shift_mode(1), true);

        cd32.bus().write8(0x00DFF035u, 0x5Au);  // Odd byte preserves high byte 0x20 & shift mode
        EXPECT_EQ(cd32.custom().potgo(), 0x205Au);
        EXPECT_EQ(cd32.custom().cd32_shift_mode(1), true);
        EXPECT_EQ((cd32.bus().read16(0x00DFF016u) & 0x1000u), 0x0000u);  // DATRX driven low

        cd32.bus().write8(0x00DFF034u, 0xFFu);  // Even byte preserves low byte 0x5A, exits shift mode
        EXPECT_EQ(cd32.custom().potgo(), 0xFF5Au);
        EXPECT_EQ(cd32.custom().cd32_shift_mode(1), false);
        EXPECT_EQ(cd32.bus().read16(0x00DFF016u), 0xFF00u);

        // Non-shift Fire 2 / Blue button reporting on POTGOR (0x4000 port 1, 0x0400 port 0)
        cd32.set_cd32_pad(1, 0x0001u);  // Port 1 Blue
        EXPECT_EQ(cd32.bus().read16(0x00DFF016u), 0xBF00u);
        cd32.set_cd32_pad(0, 0x0001u);  // Port 0 Blue
        EXPECT_EQ(cd32.bus().read16(0x00DFF016u), 0xBB00u);
        cd32.set_cd32_pad(0, 0x0000u);
        cd32.set_cd32_pad(1, 0x0000u);
        EXPECT_EQ(cd32.bus().read16(0x00DFF016u), 0xFF00u);
    }

    // 3. CD32 9-bit serial shift register protocol: PRA & DDRA open-drain clocking (with Red held!) + reset()
    {
        amiga::Amiga500 cd32;
        cd32.set_model(amiga::AmigaModel::CD32);
        cd32.reset();

        auto read_shift_via_ddra = [&](int port, uint16_t potgo_val) -> uint16_t {
            const uint8_t clk_bit = (port == 0) ? 0x40u : 0x80u;
            const uint16_t dat_mask = (port == 0) ? 0x0400u : 0x4000u;
            cd32.bus().write8(0x00BFE201u, 0x00u);       // DDRA: inputs (pull-up high)
            cd32.bus().write8(0x00BFE001u, 0x00u);       // PRA output latch = 0 for open-drain low
            cd32.bus().write16(0x00DFF034u, potgo_val);  // Enter shift mode

            // In shift mode with DDRA clk_bit=0, PRA clk_bit must read 1 even if Red (0x0002) is held!
            EXPECT_EQ((cd32.bus().read8(0x00BFE001u) & clk_bit), clk_bit);

            uint16_t observed = 0;
            for (int bit = 0; bit < 9; ++bit) {
                const bool high = (cd32.bus().read16(0x00DFF016u) & dat_mask) != 0u;
                if (!high) {
                    observed |= static_cast<uint16_t>(1u << bit);  // bit=1 means active-low asserted
                }
                cd32.bus().write8(0x00BFE201u, clk_bit);  // Drive clock low (DDRA=1, PRA=0)
                cd32.bus().write8(0x00BFE201u, 0x00u);    // Release clock (DDRA=0 -> pull-up 0->1 edge)
            }
            cd32.bus().write16(0x00DFF034u, 0xFF00u);     // Exit shift mode
            return observed;
        };

        auto read_shift_via_pra = [&](int port, uint16_t potgo_val) -> uint16_t {
            const uint8_t clk_bit = (port == 0) ? 0x40u : 0x80u;
            const uint16_t dat_mask = (port == 0) ? 0x0400u : 0x4000u;
            cd32.bus().write8(0x00BFE201u, clk_bit);     // DDRA: clock pin output
            cd32.bus().write8(0x00BFE001u, clk_bit);     // Clock idle high
            cd32.bus().write16(0x00DFF034u, potgo_val);

            uint16_t observed = 0;
            for (int bit = 0; bit < 9; ++bit) {
                const bool high = (cd32.bus().read16(0x00DFF016u) & dat_mask) != 0u;
                if (!high) {
                    observed |= static_cast<uint16_t>(1u << bit);
                }
                cd32.bus().write8(0x00BFE001u, 0x00u);
                cd32.bus().write8(0x00BFE001u, clk_bit);  // 0->1 clock edge
            }
            cd32.bus().write16(0x00DFF034u, 0xFF00u);
            cd32.bus().write8(0x00BFE201u, 0x00u);
            return observed;
        };

        // Expected 9-bit active-low pattern: bits 0..6 = buttons, bit 7 = high (0 in active-low), bit 8 = low (1 in active-low = 0x0100)
        // Verify each of the 7 buttons individually AND while Red (0x0002) is actively held via DDRA clocking!
        for (int b = 0; b < 7; ++b) {
            const uint16_t single_btn = static_cast<uint16_t>(1u << b);
            cd32.set_cd32_pad(1, single_btn);
            EXPECT_EQ(read_shift_via_pra(1, 0x2000u), static_cast<uint16_t>(0x0100u | single_btn));
            EXPECT_EQ(read_shift_via_ddra(1, 0x6F00u), static_cast<uint16_t>(0x0100u | single_btn));

            // Now hold Red (0x0002) simultaneously and clock via DDRA (0x6F00 & 0x2000)
            const uint16_t with_red = static_cast<uint16_t>(single_btn | 0x0002u);
            cd32.set_cd32_pad(1, with_red);
            EXPECT_EQ(read_shift_via_ddra(1, 0x6F00u), static_cast<uint16_t>(0x0100u | with_red));
            EXPECT_EQ(read_shift_via_ddra(1, 0x2000u), static_cast<uint16_t>(0x0100u | with_red));
        }

        // Combined patterns & all 7 buttons pressed simultaneously (0x007F) on both Port 1 and Port 0
        for (uint16_t mask : {uint16_t{0x0000u}, uint16_t{0x0055u}, uint16_t{0x002Au}, uint16_t{0x007Fu}}) {
            cd32.set_cd32_pad(1, mask);
            EXPECT_EQ(read_shift_via_ddra(1, 0x6F00u), static_cast<uint16_t>(0x0100u | mask));
            cd32.set_cd32_pad(0, mask);
            EXPECT_EQ(read_shift_via_ddra(0, 0x0200u), static_cast<uint16_t>(0x0100u | mask));
        }

        // Verify reset() clears potgo_, cd32_pad_buttons_, cd32_shift_idx_, and cd32_shift_mode_
        cd32.set_cd32_pad(0, 0x007Fu);
        cd32.set_cd32_pad(1, 0x007Fu);
        cd32.bus().write16(0x00DFF034u, 0x2200u);  // Both ports in shift mode
        cd32.bus().write8(0x00BFE201u, 0xC0u);
        cd32.bus().write8(0x00BFE001u, 0x00u);
        cd32.bus().write8(0x00BFE001u, 0xC0u);     // Advance shift index to 1
        EXPECT_EQ(cd32.custom().cd32_shift_mode(0), true);
        EXPECT_EQ(cd32.custom().cd32_shift_mode(1), true);

        cd32.reset();
        EXPECT_EQ(cd32.custom().potgo(), 0xFF00u);
        EXPECT_EQ(cd32.custom().cd32_pad_buttons(0), 0u);
        EXPECT_EQ(cd32.custom().cd32_pad_buttons(1), 0u);
        EXPECT_EQ(cd32.custom().cd32_shift_mode(0), false);
        EXPECT_EQ(cd32.custom().cd32_shift_mode(1), false);
        EXPECT_EQ((cd32.bus().read8(0x00BFE001u) & 0xC0u), 0xC0u);

        // Re-entering shift mode after reset must start cleanly at shift index 0 (no buttons pressed -> 0x0100)
        EXPECT_EQ(read_shift_via_ddra(1, 0x6F00u), 0x0100u);
    }

    // 4. 68k CPU execution test: reading $BFE001 and DDRA-clocked CD32 shift register with Red+Blue+Play held
    {
        std::vector<uint8_t> rom(256u * 1024u, 0xFFu);
        write_be32(rom, 0x000000u, 0x00080000u);  // SSP
        write_be32(rom, 0x000004u, 0x00F80100u);  // PC

        uint32_t p = 0x0100u;
        auto emit16 = [&](uint16_t w) { write_be16(rom, p, w); p += 2u; };
        auto emit32 = [&](uint32_t l) { write_be32(rom, p, l); p += 4u; };

        // Disable OVL: DDRA = $03, PRA = $00
        emit16(0x13FCu); emit16(0x0003u); emit32(0x00BFE201u);  // MOVE.B #$03, $BFE201
        emit16(0x13FCu); emit16(0x0000u); emit32(0x00BFE001u);  // MOVE.B #$00, $BFE001
        // Sample CIA-A PRA into Chip RAM $000100 before entering shift mode
        emit16(0x13F9u); emit32(0x00BFE001u); emit32(0x00000100u);  // MOVE.B $BFE001, $000100
        // Enter CD32 shift mode on Port 1: POTGO = $6F00
        emit16(0x33FCu); emit16(0x6F00u); emit32(0x00DFF034u);      // MOVE.W #$6F00, $DFF034
        // Sample CIA-A PRA into Chip RAM $000101 during shift mode (bit 7 must stay high!)
        emit16(0x13F9u); emit32(0x00BFE001u); emit32(0x00000101u);  // MOVE.B $BFE001, $000101
        // Clock 9 bits via DDRA ($83 <-> $03) into Chip RAM $000110..$000120
        emit16(0x41F9u); emit32(0x00000110u);                      // LEA $000110, A0
        emit16(0x7208u);                                            // MOVEQ #8, D1
        const uint32_t loop_pc = 0x00F80000u + p;
        emit16(0x30F9u); emit32(0x00DFF016u);                      // MOVE.W $DFF016, (A0)+
        emit16(0x13FCu); emit16(0x0083u); emit32(0x00BFE201u);      // MOVE.B #$83, $BFE201
        emit16(0x13FCu); emit16(0x0003u); emit32(0x00BFE201u);      // MOVE.B #$03, $BFE201
        const int16_t disp = static_cast<int16_t>(static_cast<int32_t>(loop_pc) - static_cast<int32_t>(0x00F80000u + p + 2u));
        emit16(0x51C9u); emit16(static_cast<uint16_t>(disp));       // DBF D1, loop
        emit16(0x33FCu); emit16(0xFF00u); emit32(0x00DFF034u);      // MOVE.W #$FF00, $DFF034
        emit16(0x4E72u); emit16(0x2700u);                           // STOP #$2700

        amiga::Amiga500 cd32;
        cd32.set_model(amiga::AmigaModel::CD32);
        EXPECT_EQ(cd32.load_rom(rom.data(), rom.size()), true);
        cd32.reset();
        // Hold Blue (0x0001) | Red (0x0002) | Play (0x0040) = 0x0043
        cd32.set_cd32_pad(1, 0x0043u);

        for (int i = 0; i < 64 && !cd32.cpu().halted(); ++i) {
            cd32.step_instruction();
        }
        EXPECT_EQ(cd32.cpu().halted(), true);
        EXPECT_EQ((cd32.bus().read8(0x000100u) & 0x80u), 0x00u);  // /FIR1 low before shift mode
        EXPECT_EQ((cd32.bus().read8(0x000101u) & 0x80u), 0x80u);  // Pin 6 pulled high in shift mode

        uint16_t sampled = 0;
        for (uint32_t i = 0; i < 9u; ++i) {
            const uint16_t pot = cd32.bus().read16(0x000110u + i * 2u);
            if ((pot & 0x4000u) == 0u) {
                sampled |= static_cast<uint16_t>(1u << i);
            }
        }
        EXPECT_EQ(sampled, 0x0143u);  // Blue (0) | Red (1) | Play (6) | ID0 (8)
    }
}

void test_cd32_akiko_subcode_q_and_arf() {
    std::printf("Running test_cd32_akiko_subcode_q_and_arf...\n");

    const std::string bin_path = "/tmp/amiga_emu_cd32_q_test.bin";
    const std::string cue_path = "/tmp/amiga_emu_cd32_q_test.cue";
    const std::string arf_path = "/tmp/amiga_emu_cd32_test.arf";
    {
        std::ofstream bf(bin_path, std::ios::binary | std::ios::trunc);
        std::vector<uint8_t> data(2 * 2048, 0);
        bf.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        std::vector<uint8_t> aud(10 * 2352, 0);
        bf.write(reinterpret_cast<const char*>(aud.data()), static_cast<std::streamsize>(aud.size()));
    }
    {
        std::ofstream cf(cue_path, std::ios::trunc);
        cf << "FILE \"amiga_emu_cd32_q_test.bin\" BINARY\n";
        cf << "  TRACK 01 MODE1/2048\n";
        cf << "    INDEX 01 00:00:00\n";
        cf << "  TRACK 02 AUDIO\n";
        cf << "    INDEX 01 00:00:02\n";
    }

    amiga::Amiga500 cd32;
    cd32.set_model(amiga::AmigaModel::CD32);
    cd32.reset();
    cd32.bus().set_cd32_ovl(false);  // Unmap Kickstart overlay so $00010000 accesses Chip RAM
    EXPECT_EQ(cd32.gayle_ide().attach_cdrom(cue_path), true);

    // 1. Akiko TX command 0x06 (Subcode Q) while playing Track 2 audio at LBA 2
    const uint8_t cdb_play[12] = {0x45, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00};
    std::vector<uint8_t> cdb_out;
    EXPECT_EQ(cd32.gayle_ide().cdrom().execute_cdb(cdb_play, cdb_out), true);
    EXPECT_EQ(cd32.gayle_ide().cdrom().is_playing_audio(), true);
    EXPECT_EQ(cd32.gayle_ide().cdrom().current_lba(), 2u);

    // Set up Akiko TX/RX ring buffers in Chip RAM ($B80014 sets rx_addr = $10000, tx_addr = $10200)
    const uint32_t rx_addr = 0x00010000u;
    const uint32_t tx_addr = rx_addr + 0x200u;
    cd32.bus().write32(0x00B80014u, rx_addr);      // RX_ADDR (tx_addr = rx_addr + 0x200)
    cd32.bus().write32(0x00B80024u, 0x18000000u);  // CFG_TXEN (bit 28) | CFG_RXEN (bit 27)

    // Write TX command 0x06 (2 bytes: 0x06, checksum 0xF9 -> sum 0xFF) at tx_addr + 0, then advance tx_head = 2
    cd32.bus().write8(tx_addr + 0u, 0x06u);
    cd32.bus().write8(tx_addr + 1u, 0xF9u);
    cd32.bus().write8(0x00B8001Du, 0x02u);  // tx_head = 2

    // RX buffer should receive 16 bytes (15 + checksum):
    // [0]=0x06, [1]=status, [2]=0, [3]=0x01 (audio), [4]=0x02 (track 2 BCD), [5]=0x01 (index 1)
    // rel_lba = 0 -> 00:00:00; abs_lba = 2 + 150 = 152 -> 00:02:02 (BCD: 0x00, 0x02, 0x02)
    EXPECT_EQ(cd32.bus().read8(rx_addr + 0u), 0x06u);
    EXPECT_EQ(cd32.bus().read8(rx_addr + 3u), 0x01u);
    EXPECT_EQ(cd32.bus().read8(rx_addr + 4u), 0x02u);
    EXPECT_EQ(cd32.bus().read8(rx_addr + 5u), 0x01u);
    EXPECT_EQ(cd32.bus().read8(rx_addr + 6u), 0x00u);
    EXPECT_EQ(cd32.bus().read8(rx_addr + 7u), 0x00u);
    EXPECT_EQ(cd32.bus().read8(rx_addr + 8u), 0x00u);
    EXPECT_EQ(cd32.bus().read8(rx_addr + 10u), 0x00u);
    EXPECT_EQ(cd32.bus().read8(rx_addr + 11u), 0x02u);
    EXPECT_EQ(cd32.bus().read8(rx_addr + 12u), 0x02u);

    // 2. CD32 .arf v2 save & restore (preserves CD32 model, cd32_ovl, CD path, and Akiko state)
    EXPECT_EQ(cd32.save_arf_file(arf_path), true);

    amiga::Amiga500 restored;
    EXPECT_EQ(restored.load_arf_file(arf_path), true);
    EXPECT_EQ(static_cast<int>(restored.model()), static_cast<int>(amiga::AmigaModel::CD32));
    EXPECT_EQ(restored.bus().cd32_ovl(), false);
    EXPECT_EQ(restored.gayle_ide().cdrom_attached(), true);
    EXPECT_EQ(restored.gayle_ide().cdrom().disc_path() == cue_path, true);
    EXPECT_EQ(restored.akiko().capture_state().tx_addr, tx_addr);
    EXPECT_EQ(restored.akiko().capture_state().rx_addr, rx_addr);

    restored.gayle_ide().detach_cdrom();
    cd32.gayle_ide().detach_cdrom();
    std::remove(arf_path.c_str());
    std::remove(cue_path.c_str());
    std::remove(bin_path.c_str());
}

void test_cd32_fmv_mpeg_decoder_and_autoconfig() {
    std::printf("Running test_cd32_fmv_mpeg_decoder_and_autoconfig...\n");

    amiga::Amiga500 cd32;
    cd32.set_model(amiga::AmigaModel::CD32);
    cd32.set_cd32_fmv_enabled(true);

    std::vector<uint8_t> fmv_rom;
    const std::string fmv_path = "/Users/tomasz/AmigaEmu/Kickstart/amiga-crt-310-cd32-fmv.rom";
    if (!amiga::load_kickstart_file(fmv_path, fmv_rom)) {
        fmv_rom.assign(256u * 1024u, 0xFFu);
        fmv_rom[0] = 0x11u;
        fmv_rom[1] = 0x14u;
    }
    EXPECT_EQ(fmv_rom.size(), size_t{262144});
    EXPECT_EQ(cd32.load_cd32_fmv_rom(fmv_rom.data(), fmv_rom.size()), true);
    cd32.reset();

    // 1. Zorro II AutoConfig at $E80000: er_Type=0xD5, er_Product=0x6A, Manufacturer=0x0202
    auto dec_inv_byte = [&](uint32_t off) -> uint8_t {
        const uint8_t hi = static_cast<uint8_t>((~cd32.bus().read8(0x00E80000u + off) >> 4) & 0x0Fu);
        const uint8_t lo = static_cast<uint8_t>((~cd32.bus().read8(0x00E80000u + off + 2u) >> 4) & 0x0Fu);
        return static_cast<uint8_t>((hi << 4) | lo);
    };
    EXPECT_EQ(cd32.bus().read8(0x00E80000u) & 0xF0u, 0xD0u);
    EXPECT_EQ(cd32.bus().read8(0x00E80002u) & 0xF0u, 0x50u);
    EXPECT_EQ(dec_inv_byte(0x04u), 0x6Au);  // Product 106
    EXPECT_EQ(dec_inv_byte(0x10u), 0x02u);  // Manufacturer 0x0202
    EXPECT_EQ(dec_inv_byte(0x14u), 0x02u);

    // Configure FMV board at $00200000
    cd32.bus().write8(0x00E80048u, 0x20u);
    EXPECT_EQ(cd32.cd32_fmv().configured(), true);
    EXPECT_EQ(cd32.cd32_fmv().base_address(), 0x00200000u);

    // 2. Verify ROM (+0x000000) & 512 KB DRAM (+0x080000)
    EXPECT_EQ(cd32.bus().read8(0x00200000u), fmv_rom[0]);
    EXPECT_EQ(cd32.bus().read8(0x00200001u), fmv_rom[1]);
    cd32.bus().write16(0x00280000u, 0xCAFEu);
    EXPECT_EQ(cd32.bus().read16(0x00280000u), 0xCAFEu);

    // 3. Verify I/O (+0x040000), CL450 (+0x070000) commands & INT6 IRQ
    cd32.bus().write16(0x00240000u, 0x4000u);  // Enable video path
    EXPECT_EQ((cd32.bus().read16(0x00240000u) & 0x4C00u), 0x4C00u);  // Video + FIFOs ready

    cd32.bus().write16(0x00270002u, 0x0000u);  // SetWindow X=0
    cd32.bus().write16(0x00270004u, 0x0000u);  // SetWindow Y=0
    cd32.bus().write16(0x00270006u, 352u);     // SetWindow W=352
    cd32.bus().write16(0x00270008u, 288u);     // SetWindow H=288
    cd32.bus().write16(0x00270056u, 0x0406u);  // CL_SetWindow
    EXPECT_EQ(cd32.cd32_fmv().irq_pending(), true);
    EXPECT_EQ((cd32.bus().read16(0x00240000u) & 0x8000u), 0x8000u);  // CL450INT_
    EXPECT_EQ(cd32.bus().read16(0x0027009Cu), 0x0406u);  // HOST_intvecr clears IRQ
    EXPECT_EQ(cd32.cd32_fmv().irq_pending(), false);

    // 4. Boot real CD32 Kickstart + Ext ROM + FMV ROM if present on host
    const std::string cd32_rom = "/Users/tomasz/AmigaEmu/Kickstart/amiga-os-310-cd32.rom";
    const std::string cd32_ext = "/Users/tomasz/AmigaEmu/Kickstart/amiga-os-310-cd32-ext.rom";
    std::vector<uint8_t> r1, r2;
    if (amiga::load_kickstart_file(cd32_rom, r1) && amiga::load_kickstart_file(cd32_ext, r2)) {
        EXPECT_EQ(cd32.load_rom(r1.data(), r1.size()), true);
        EXPECT_EQ(cd32.load_ext_rom(r2.data(), r2.size()), true);
        cd32.reset();
        for (int i = 0; i < 10; ++i) {
            cd32.step_frame();
        }
        EXPECT_EQ((cd32.cpu().pc() >= 0x00E00000u || cd32.cpu().pc() < 0x00300000u), true);
    }
}

void test_sd_amiga_format_and_rdb_hd() {
    std::printf("Running test_sd_amiga_format_and_rdb_hd...\n");
    const std::string floppy_path = "/tmp/amiga_emu_sd_floppy.adf";
    const std::string hd_path = "/tmp/amiga_emu_sd_hd.hdf";

    // 1. Format 880 KB OFS floppy
    EXPECT_EQ(amiga::format_amiga_media(floppy_path, amiga::AmigaFormatMode::FloppyOFS, "TestSD"), true);
    {
        amiga::Amiga500 m;
        EXPECT_EQ(m.insert_adf(0, floppy_path), true);
        EXPECT_EQ(m.floppy(0).has_disk(), true);
        std::ifstream f(floppy_path, std::ios::binary);
        uint8_t hdr[4]{};
        f.read(reinterpret_cast<char*>(hdr), 4);
        EXPECT_EQ(hdr[0], 'D');
        EXPECT_EQ(hdr[1], 'O');
        EXPECT_EQ(hdr[2], 'S');
        EXPECT_EQ(hdr[3], 0);
        f.seekg(880 * 512 + 432);
        uint8_t nlen = 0;
        f.read(reinterpret_cast<char*>(&nlen), 1);
        EXPECT_EQ(nlen, 6u);
    }

    // 2. Format 4 MB RDB + FFS bootable HD
    {
        std::ofstream z(hd_path, std::ios::binary | std::ios::trunc);
        std::vector<uint8_t> buf(4u * 1024u * 1024u, 0);
        z.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    }
    EXPECT_EQ(amiga::format_amiga_media(hd_path, amiga::AmigaFormatMode::HardDriveRdbFFS, "AmigaSD"), true);
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A1200);
        const size_t idx = m.add_hdf(hd_path);
        EXPECT_EQ(idx, size_t{0});
        EXPECT_EQ(m.hd().unit_count(), size_t{1});
    }

    std::remove(floppy_path.c_str());
    std::remove(hd_path.c_str());
}

void test_a600_ecs_brdrblnk_and_killehb() {
    amiga::Amiga500 m;
    m.set_model(amiga::AmigaModel::A600);
    std::vector<uint8_t> rom(256 * 1024, 0xFF);
    rom[0] = 0x00; rom[1] = 0x04; rom[2] = 0x00; rom[3] = 0x00; // SSP = $040000
    rom[4] = 0x00; rom[5] = 0xF8; rom[6] = 0x00; rom[7] = 0x08; // PC  = $F80008
    rom[8] = 0x60; rom[9] = 0xFE;                               // BRA.S * (idle loop)
    m.load_rom(rom.data(), rom.size());
    m.reset();

    // Setup ECS Lores 0 bitplanes + BRDRBLNK (BPLCON3=$0020) + COLOR00=$0F00 (red)
    m.custom().write16(0x096, 0x8200); // DMACON: DMAEN
    m.custom().write16(0x08E, 0x2C81); // DIWSTRT
    m.custom().write16(0x090, 0xF4C1); // DIWSTOP
    m.custom().write16(0x100, 0x0200); // BPLCON0: COLOR
    m.custom().write16(0x106, 0x0020); // BPLCON3: BRDRBLNK=1
    m.custom().write16(0x180, 0x0F00); // COLOR00: Red
    m.step_frame();

    const uint32_t* fb = m.custom().framebuffer();
    // Outside display window (top-left border pixel) must be black (0xFF000000)
    EXPECT_EQ(fb[0], 0xFF000000u);
    // Inside display window (e.g. y=100, x=300) must be COLOR00 red (0xFFFF0000), NOT black!
    const uint32_t inner = fb[100u * amiga::CustomChips::FB_WIDTH + 300u];
    EXPECT_EQ(inner, 0xFFFF0000u);
}

void test_demanding_hardware_stress() {
    // 1. A500 OCS: 6-bitplane HAM6 + Blitter copy + Copper mid-scanline COLOR00 split
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A500);
        std::vector<uint8_t> rom(256 * 1024, 0xFF);
        rom[0] = 0x00; rom[1] = 0x04; rom[2] = 0x00; rom[3] = 0x00;
        rom[4] = 0x00; rom[5] = 0xF8; rom[6] = 0x00; rom[7] = 0x08;
        rom[8] = 0x60; rom[9] = 0xFE; // BRA.S *
        m.load_rom(rom.data(), rom.size());
        m.reset();
        m.bus().write8(0xBFE201, 0x01);
        m.bus().write8(0xBFE001, 0x00); // Disable OVL so $000000..$07FFFF maps Chip RAM

        // Copper list at $010000: set COLOR00=$000F (blue), WAIT line $64 HP $48 ($6491), COLOR00=$00F0 (green), CEND
        m.bus().write16(0x010000, 0x0180); m.bus().write16(0x010002, 0x000F); // MOVE COLOR00 = Blue
        m.bus().write16(0x010004, 0x6491); m.bus().write16(0x010006, 0xFFFE); // WAIT v=100, HP=$48
        m.bus().write16(0x010008, 0x0180); m.bus().write16(0x01000A, 0x00F0); // MOVE COLOR00 = Green
        m.bus().write16(0x01000C, 0xFFFF); m.bus().write16(0x01000E, 0xFFFE); // CEND

        // Blitter copy: 16x16 words from $020000 -> $021000
        for (uint32_t i = 0; i < 64; ++i) {
            m.bus().write16(0x020000 + i * 2u, 0xA55Au);
        }
        m.custom().write16(0x096, 0x83C0); // DMAEN + BPLEN + COPEN + BLTEN
        m.custom().write16(0x08E, 0x2C81); // DIWSTRT
        m.custom().write16(0x090, 0xF4C1); // DIWSTOP
        m.custom().write16(0x092, 0x0038); // DDFSTRT
        m.custom().write16(0x094, 0x00D0); // DDFSTOP
        m.custom().write16(0x100, 0x6A00); // BPLCON0: 6 bitplanes + HAM + COLOR
        for (uint16_t p = 0; p < 6; ++p) {
            m.custom().write16(0x0E0 + p * 4u, 0x0003); // BPLxPT = $030000 (zeroed Chip RAM)
            m.custom().write16(0x0E2 + p * 4u, 0x0000);
        }
        m.custom().write16(0x080, 0x0001); // COP1LCH
        m.custom().write16(0x082, 0x0000); // COP1LCL
        m.custom().write16(0x088, 0x0000); // COPJMP1

        m.custom().write16(0x040, 0x09F0); // BLTCON0: USEA | USED | LF=$F0
        m.custom().write16(0x042, 0x0000); // BLTCON1
        m.custom().write16(0x044, 0xFFFF); // BLTAFWM
        m.custom().write16(0x046, 0xFFFF); // BLTALWM
        m.custom().write16(0x050, 0x0002); // BLTAPT = $020000
        m.custom().write16(0x052, 0x0000);
        m.custom().write16(0x054, 0x0002); // BLTDPT = $021000
        m.custom().write16(0x056, 0x1000);
        m.custom().write16(0x064, 0x0000); // BLTAMOD
        m.custom().write16(0x066, 0x0000); // BLTDMOD
        m.custom().write16(0x058, (16u << 6) | 4u); // BLTSIZE: 16 lines x 4 words

        m.step_frame();

        // Blitter finished and copied data accurately under 6-bpl + Copper contention
        EXPECT_EQ((m.custom().read16(0x002) & 0x4000u), 0u); // BBUSY == 0
        EXPECT_EQ(m.bus().read16(0x021000), 0xA55Au);
        EXPECT_EQ(m.bus().read16(0x02107E), 0xA55Au);

        // Copper mid-scanline split at line 100
        const uint32_t row = (100u - 28u) * 2u;
        const uint32_t* fb = m.custom().framebuffer();
        EXPECT_EQ(fb[row * amiga::CustomChips::FB_WIDTH + 300u], 0xFF0000FFu); // Blue before HP=$48
        EXPECT_EQ(fb[row * amiga::CustomChips::FB_WIDTH + 500u], 0xFF00FF00u); // Green after HP=$48
    }

    // 2. A600 ECS: KILLEHB (BPLCON2 bit 9) disables half-brite dimming on 6-bitplane screen
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A600);
        std::vector<uint8_t> rom(256 * 1024, 0xFF);
        rom[0] = 0x00; rom[1] = 0x04; rom[2] = 0x00; rom[3] = 0x00;
        rom[4] = 0x00; rom[5] = 0xF8; rom[6] = 0x00; rom[7] = 0x08;
        rom[8] = 0x60; rom[9] = 0xFE;
        m.load_rom(rom.data(), rom.size());
        m.reset();
        m.bus().write8(0xBFE201, 0x01);
        m.bus().write8(0xBFE001, 0x00); // Disable OVL

        // Fill plane 0 and plane 5 across full screen -> color_idx = 33 (color 1 + EHB bit)
        for (uint32_t i = 0; i < 4000; ++i) {
            m.bus().write16(0x030000 + i * 2u, 0xFFFFu);
        }
        m.custom().write16(0x096, 0x8300); // DMAEN + BPLEN
        m.custom().write16(0x08E, 0x2C81);
        m.custom().write16(0x090, 0xF4C1);
        m.custom().write16(0x092, 0x0038);
        m.custom().write16(0x094, 0x00D0);
        m.custom().write16(0x100, 0x6200); // 6 bitplanes, no HAM, no DPF
        m.custom().write16(0x104, 0x0200); // BPLCON2: KILLEHB=1
        m.custom().write16(0x182, 0x0F00); // COLOR01 = Full Red
        for (uint16_t p = 0; p < 6; ++p) {
            const uint16_t hi = (p == 0 || p == 5) ? 0x0003u : 0x0004u;
            m.custom().write16(0x0E0 + p * 4u, hi);
            m.custom().write16(0x0E2 + p * 4u, 0x0000u);
        }
        m.step_frame();
        const uint32_t* fb = m.custom().framebuffer();
        const uint32_t px = fb[100u * amiga::CustomChips::FB_WIDTH + 200u];
        EXPECT_EQ(px, 0xFFFF0000u); // Full red (0xFF), NOT halved EHB (0x77)
    }

    // 3. A4000: 68030 + 68882 FPU + nested VERTB interrupt stress
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A4000);
        std::vector<uint8_t> rom(512 * 1024, 0xFF);
        rom[0] = 0x00; rom[1] = 0x04; rom[2] = 0x00; rom[3] = 0x00; // SSP = $040000
        rom[4] = 0x00; rom[5] = 0xF8; rom[6] = 0x00; rom[7] = 0x10; // PC  = $F80010
        // Level 3 IRQ vector ($006C) -> $010000: acknowledge VERTB ($0020 -> INTREQ) + RTE
        // Main program in Chip RAM at $020000:
        //   $020000: MOVE.W #$C020, $DFF09A  (enable INTEN + VERTB)
        //   $020008: FMOVE.S #1.0, FP0       (0xF23C 0x4400 0x3F800000)
        //   $020010: FSIN.X FP0, FP1         (0xF200 0x008E)
        //   $020014: MOVE.L #$CAFEBABE, D7   (0x2E3C 0xCAFEBABE)
        //   $02001A: BRA.S *                 (0x60FE)
        // ROM $F80010: JMP $020000 (0x4EF9 0x00020000)
        rom[0x10] = 0x4E; rom[0x11] = 0xF9;
        rom[0x12] = 0x00; rom[0x13] = 0x02; rom[0x14] = 0x00; rom[0x15] = 0x00;
        m.load_rom(rom.data(), rom.size());
        m.reset();
        m.bus().write8(0xBFE201, 0x01);
        m.bus().write8(0xBFE001, 0x00); // Disable OVL so JMP $020000 hits Chip RAM

        m.bus().write32(0x00006C, 0x00010000u);
        // Handler at $010000: MOVE.W #$0020, $DFF09C (0x33FC 0x0020 0x00DFF09C); ADDQ.L #1, $010020 (0x52B9 0x00010020); RTE (0x4E73)
        m.bus().write16(0x010000, 0x33FC); m.bus().write16(0x010002, 0x0020);
        m.bus().write32(0x010004, 0x00DFF09Cu);
        m.bus().write16(0x010008, 0x52B9); m.bus().write32(0x01000A, 0x00010020u);
        m.bus().write16(0x01000E, 0x4E73);
        m.bus().write32(0x010020, 0u);

        m.bus().write16(0x020000, 0x33FC); m.bus().write16(0x020002, 0xC020);
        m.bus().write32(0x020004, 0x00DFF09Au);
        m.bus().write16(0x020008, 0x46FC); m.bus().write16(0x02000A, 0x2000); // MOVE #$2000, SR (IPL=0)
        m.bus().write16(0x02000C, 0xF23C); m.bus().write16(0x02000E, 0x4400);
        m.bus().write32(0x020010, 0x3F800000u); // FMOVE.S #1.0, FP0
        m.bus().write16(0x020014, 0xF200); m.bus().write16(0x020016, 0x008E); // FSIN FP0, FP1
        m.bus().write16(0x020018, 0x2E3C); m.bus().write32(0x02001A, 0xCAFEBABEu); // MOVE.L #$CAFEBABE, D7
        m.bus().write16(0x02001E, 0x60FE); // BRA.S *

        for (int f = 0; f < 5; ++f) {
            m.step_frame();
        }
        EXPECT_EQ(m.cpu().d(7), 0xCAFEBABEu);
        EXPECT_EQ(m.bus().read32(0x010020) >= 4u, true);
        EXPECT_EQ(m.cpu().is_double_fault_halted(), false);
    }
}

void test_a500_full_ocs_suite() {
    // 1. OCS memory config (512 KB Chip + 512 KB Slow), DMA 19-bit pointer mask, and ECS/AGA register gating
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A500);
        m.set_a500_chip_ram_512k(true);
        m.set_a500_slow_ram_enabled(true);
        std::vector<uint8_t> rom(256 * 1024, 0xFF);
        rom[0] = 0x00; rom[1] = 0x04; rom[2] = 0x00; rom[3] = 0x00;
        rom[4] = 0x00; rom[5] = 0xF8; rom[6] = 0x00; rom[7] = 0x08;
        rom[8] = 0x60; rom[9] = 0xFE; // BRA.S *
        m.load_rom(rom.data(), rom.size());
        m.reset();
        m.bus().write8(0xBFE201, 0x01);
        m.bus().write8(0xBFE001, 0x00); // OVL off

        // 512 KB Chip boundary ($080000 unmapped -> $FFFF) + Slow RAM at $C00000
        m.bus().write16(0x012340, 0xBEEFu);
        EXPECT_EQ(m.bus().read16(0x012340), 0xBEEFu);
        EXPECT_EQ(m.bus().read16(0x092340), 0xFFFFu);
        m.bus().write16(0xC00100, 0x1234u);
        EXPECT_EQ(m.bus().read16(0xC00100), 0x1234u);

        // Pure OCS must ignore BLTSIZV/BLTSIZH ($05C/$05E) and must NOT start Blitter
        m.bus().write16(0x020000, 0xCAFEu);
        m.bus().write16(0x021000, 0x0000u);
        m.custom().write16(0x096, 0x8240); // DMAEN + BLTEN
        m.custom().write16(0x040, 0x09F0);
        m.custom().write16(0x042, 0x0000);
        m.custom().write16(0x044, 0xFFFF);
        m.custom().write16(0x046, 0xFFFF);
        m.custom().write16(0x050, 0x0002); m.custom().write16(0x052, 0x0000);
        m.custom().write16(0x054, 0x0002); m.custom().write16(0x056, 0x1000);
        m.custom().write16(0x05C, 0x0001); // BLTSIZV (ECS)
        m.custom().write16(0x05E, 0x0004); // BLTSIZH (ECS) -> ignored on OCS!
        m.step_frame();
        EXPECT_EQ(m.bus().read16(0x021000), 0x0000u);
    }

    // 2. OCS EHB (6 bitplanes halves COLOR01 brightness) + Paula Audio DMA IRQ
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A500);
        std::vector<uint8_t> rom(256 * 1024, 0xFF);
        rom[0] = 0x00; rom[1] = 0x04; rom[2] = 0x00; rom[3] = 0x00;
        rom[4] = 0x00; rom[5] = 0xF8; rom[6] = 0x00; rom[7] = 0x08;
        rom[8] = 0x60; rom[9] = 0xFE;
        m.load_rom(rom.data(), rom.size());
        m.reset();
        m.bus().write8(0xBFE201, 0x01);
        m.bus().write8(0xBFE001, 0x00);

        for (uint32_t i = 0; i < 4000; ++i) {
            m.bus().write16(0x030000 + i * 2u, 0xFFFFu);
        }
        m.custom().write16(0x096, 0x8300); // DMAEN + BPLEN
        m.custom().write16(0x08E, 0x2C81);
        m.custom().write16(0x090, 0xF4C1);
        m.custom().write16(0x092, 0x0038);
        m.custom().write16(0x094, 0x00D0);
        m.custom().write16(0x100, 0x6200); // 6 bitplanes -> EHB active on OCS
        m.custom().write16(0x104, 0x0200); // KILLEHB ignored on OCS!
        m.custom().write16(0x182, 0x0F00); // COLOR01 = Full Red
        for (uint16_t p = 0; p < 6; ++p) {
            const uint16_t hi = (p == 0 || p == 5) ? 0x0003u : 0x0004u;
            m.custom().write16(0x0E0 + p * 4u, hi);
            m.custom().write16(0x0E2 + p * 4u, 0x0000u);
        }

        // Paula Audio ch0: 4 words at $050000, period=124, vol=64
        for (uint32_t i = 0; i < 4; ++i) {
            m.bus().write16(0x050000 + i * 2u, 0x7F81u);
        }
        m.custom().write16(0x0A0, 0x0005); // AUD0LCH
        m.custom().write16(0x0A2, 0x0000); // AUD0LCL
        m.custom().write16(0x0A4, 4);      // AUD0LEN
        m.custom().write16(0x0A6, 124);    // AUD0PER
        m.custom().write16(0x0A8, 64);     // AUD0VOL
        m.custom().write16(0x096, 0x8201); // DMAEN + AUD0EN

        m.step_frame();
        const uint32_t* fb = m.custom().framebuffer();
        const uint32_t px = fb[100u * amiga::CustomChips::FB_WIDTH + 200u];
        EXPECT_EQ(px, 0xFF770000u); // EHB halved red (0xFF -> 0x77)

        std::vector<float> audio(2048);
        const size_t got = m.custom().read_audio(audio.data(), audio.size() / 2);
        bool any_audio = false;
        for (size_t i = 0; i < got * 2; ++i) {
            if (audio[i] != 0.0f) { any_audio = true; break; }
        }
        EXPECT_EQ(any_audio, true);
        EXPECT_EQ((m.custom().read16(0x01E) & (1u << 7)) != 0u, true); // INTREQR AUD0
    }

    // 3. OCS Floppy ADF bootblock DMA read (DF0:)
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A500);
        std::vector<uint8_t> rom(256 * 1024, 0xFF);
        rom[0] = 0x00; rom[1] = 0x04; rom[2] = 0x00; rom[3] = 0x00;
        rom[4] = 0x00; rom[5] = 0xF8; rom[6] = 0x00; rom[7] = 0x08;
        rom[8] = 0x60; rom[9] = 0xFE;
        m.load_rom(rom.data(), rom.size());
        std::vector<uint8_t> adf(amiga::FloppyDrive::ADF_SIZE, 0);
        adf[0] = 'D'; adf[1] = 'O'; adf[2] = 'S'; adf[3] = 0;
        m.floppy().set_enabled(true);
        EXPECT_EQ(m.floppy().insert_adf(adf.data(), adf.size()), true);
        m.reset();
        m.bus().write8(0xBFE201, 0x01);
        m.bus().write8(0xBFE001, 0x00);

        // Select DF0 + motor ON (active-low bits in CIA-B PRB: MTR=0 first, then SEL0 falling edge)
        m.bus().write8(0xBFD300, 0xFF); // DDRB = output
        m.bus().write8(0xBFD100, 0xFF); // All deselected, motor off
        m.step_frame();
        m.bus().write8(0xBFD100, 0x7F); // MTR=0
        m.step_frame();
        m.bus().write8(0xBFD100, 0x77); // SEL0 falling edge with MTR=0
        for (int f = 0; f < 21; ++f) m.step_frame(); // ~420 ms > 400 ms spin-up
        EXPECT_EQ(m.floppy().motor_on(), true);
        EXPECT_EQ(m.floppy().motor_ready(), true);
        EXPECT_EQ(m.floppy().cylinder(), 0u);
    }
}

void test_a600_full_ecs_suite() {
    // 1. ECS Chip IDs (VPOSR=$20, DENISEID=$00FC), no Slow RAM at $C00000, and 1MB vs 2MB Chip RAM
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A600);
        m.set_a600_chip_ram_2mb(true);
        std::vector<uint8_t> rom(256 * 1024, 0xFF);
        rom[0] = 0x00; rom[1] = 0x04; rom[2] = 0x00; rom[3] = 0x00;
        rom[4] = 0x00; rom[5] = 0xF8; rom[6] = 0x00; rom[7] = 0x08;
        rom[8] = 0x60; rom[9] = 0xFE;
        m.load_rom(rom.data(), rom.size());
        m.reset();
        m.bus().write8(0xBFE201, 0x01);
        m.bus().write8(0xBFE001, 0x00);

        EXPECT_EQ((m.custom().read16(0x004) & 0x7F00u), 0x2000u); // Super Agnus 8375 PAL
        EXPECT_EQ(m.custom().read16(0x07C), 0x00FCu);             // Super Denise 8373
        // No Slow RAM at $C00000 on A600 (open-bus read must not return written 0x55AA)
        m.bus().write16(0xC00000, 0x55AAu);
        EXPECT_EQ(m.bus().read16(0xC00000) != 0x55AAu, true);
        // 2 MB continuous Chip RAM at $180000
        m.bus().write16(0x180100, 0x7788u);
        EXPECT_EQ(m.bus().read16(0x180100), 0x7788u);
    }

    // 2. ECS Blitter large-size registers (BLTSIZV $05C / BLTSIZH $05E) + BRDRBLNK with active bitplane
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A600);
        std::vector<uint8_t> rom(256 * 1024, 0xFF);
        rom[0] = 0x00; rom[1] = 0x04; rom[2] = 0x00; rom[3] = 0x00;
        rom[4] = 0x00; rom[5] = 0xF8; rom[6] = 0x00; rom[7] = 0x08;
        rom[8] = 0x60; rom[9] = 0xFE;
        m.load_rom(rom.data(), rom.size());
        m.reset();
        m.bus().write8(0xBFE201, 0x01);
        m.bus().write8(0xBFE001, 0x00);

        m.bus().write16(0x020000, 0xBEEFu);
        m.bus().write16(0x020002, 0xCAFEu);
        m.custom().write16(0x096, 0x8340); // DMAEN + BPLEN + BLTEN
        m.custom().write16(0x040, 0x09F0);
        m.custom().write16(0x042, 0x0000);
        m.custom().write16(0x044, 0xFFFF);
        m.custom().write16(0x046, 0xFFFF);
        m.custom().write16(0x050, 0x0002); m.custom().write16(0x052, 0x0000);
        m.custom().write16(0x054, 0x0002); m.custom().write16(0x056, 0x2000);
        m.custom().write16(0x064, 0x0000);
        m.custom().write16(0x066, 0x0000);
        m.custom().write16(0x05C, 0x0001); // BLTSIZV: 1 line
        m.custom().write16(0x05E, 0x0002); // BLTSIZH: 2 words -> triggers ECS Blitter!

        // 1 bitplane zeroed at $040000 + BRDRBLNK + COLOR00 = Blue
        m.custom().write16(0x08E, 0x2C81);
        m.custom().write16(0x090, 0xF4C1);
        m.custom().write16(0x092, 0x0038);
        m.custom().write16(0x094, 0x00D0);
        m.custom().write16(0x100, 0x1200); // 1 bitplane
        m.custom().write16(0x106, 0x0020); // BRDRBLNK=1
        m.custom().write16(0x180, 0x000F); // COLOR00 = Blue
        m.custom().write16(0x0E0, 0x0004); m.custom().write16(0x0E2, 0x0000);

        m.step_frame();
        EXPECT_EQ(m.bus().read16(0x022000), 0xBEEFu);
        EXPECT_EQ(m.bus().read16(0x022002), 0xCAFEu);
        const uint32_t* fb = m.custom().framebuffer();
        EXPECT_EQ(fb[0], 0xFF000000u); // Border black
        EXPECT_EQ(fb[100u * amiga::CustomChips::FB_WIDTH + 300u], 0xFF0000FFu); // Inner window COLOR00 blue
    }

    // 3. ECS Gayle ID ($DE1000 -> 0xD0) & PCMCIA NE2000 detection ($DA8000)
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A600);
        std::vector<uint8_t> rom(512 * 1024, 0xFF);
        rom[0] = 0x00; rom[1] = 0x04; rom[2] = 0x00; rom[3] = 0x00;
        rom[4] = 0x00; rom[5] = 0xF8; rom[6] = 0x00; rom[7] = 0x08;
        rom[8] = 0x60; rom[9] = 0xFE;
        m.load_rom(rom.data(), rom.size());
        m.set_pcmcia_nic_inserted(true);
        m.reset();

        // Gayle serial ID shift register at $DE1000: 8 reads produce 0xD0
        m.bus().write8(0xDE1000, 0x00);
        uint8_t gayle_id = 0;
        for (int i = 0; i < 8; ++i) {
            gayle_id = static_cast<uint8_t>((gayle_id << 1) | ((m.bus().read8(0xDE1000) & 0x80u) ? 1u : 0u));
        }
        EXPECT_EQ(gayle_id, 0xD0u);
        EXPECT_EQ((m.bus().read8(0xDA8000) & 0x70u), 0x70u); // PCMCIA card present
    }
}

void test_a1200_full_aga_suite() {
    // 1. 68EC020 24-bit address bus & I-Cache (no CPU write bus-snooping)
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A1200);
        std::vector<uint8_t> rom(512 * 1024, 0xFF);
        rom[0] = 0x00; rom[1] = 0x04; rom[2] = 0x00; rom[3] = 0x00; // SSP = $040000
        rom[4] = 0x00; rom[5] = 0xF8; rom[6] = 0x00; rom[7] = 0x10; // PC  = $F80010
        rom[0x10] = 0x4E; rom[0x11] = 0xF9;
        rom[0x12] = 0x00; rom[0x13] = 0x02; rom[0x14] = 0x00; rom[0x15] = 0x00; // JMP $020000
        m.load_rom(rom.data(), rom.size());
        m.reset();
        m.bus().write8(0xBFE201, 0x01);
        m.bus().write8(0xBFE001, 0x00); // OVL off

        // 24-bit bus aliasing: $01010000 wraps to $00010000
        m.bus().write16(0x00010000u, 0x4242u);
        EXPECT_EQ(m.bus().read16(0x01010000u), 0x4242u);

        // Program at $020000:
        //   $020000: MOVEQ #1, D0; MOVEC D0, CACR (enable I-Cache)
        //   $020006: BRA.S loop ($020008)
        //   $020008: MOVEQ #$11, D2
        //   $02000A: MOVE.W #$7422, $020008 (self-modify to MOVEQ #$22, D2)
        //   $020010: MOVEQ #$11, D3 -> patched? No, jump back to $020008 once via DBRA!
        m.bus().write16(0x020000, 0x7001); // MOVEQ #1, D0
        m.bus().write16(0x020002, 0x4E7B); m.bus().write16(0x020004, 0x0002); // MOVEC D0, CACR
        m.bus().write16(0x020006, 0x7201); // MOVEQ #1, D1 (loop counter = 2 iterations)
        m.bus().write16(0x020008, 0x7411); // MOVEQ #$11, D2
        m.bus().write16(0x02000A, 0x33FC); m.bus().write16(0x02000C, 0x7422);
        m.bus().write32(0x02000E, 0x00020008u); // MOVE.W #$7422, $020008
        m.bus().write16(0x020012, 0x51C9); m.bus().write16(0x020014, 0xFFF4); // DBRA D1, $020008
        m.bus().write16(0x020016, 0x60FE); // BRA.S *

        m.step_frame();
        // Without explicit cache flush, 2nd iteration still executes cached MOVEQ #$11, D2
        EXPECT_EQ(m.cpu().d(2), 0x11u);
    }

    // 2. AGA 24-bit LOCT palette, HAM-8 (with BPLAM + lower-2-bit preservation), and PF2OF=0
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A1200);
        std::vector<uint8_t> rom(512 * 1024, 0xFF);
        rom[0] = 0x00; rom[1] = 0x04; rom[2] = 0x00; rom[3] = 0x00;
        rom[4] = 0x00; rom[5] = 0xF8; rom[6] = 0x00; rom[7] = 0x08;
        rom[8] = 0x60; rom[9] = 0xFE;
        m.load_rom(rom.data(), rom.size());
        m.reset();
        m.bus().write8(0xBFE201, 0x01);
        m.bus().write8(0xBFE001, 0x00);

        // 24-bit palette entry 16 (via BPLAM=0x10): upper = $0ABC, lower (LOCT=1) = $0123 -> $A1B2C3
        m.custom().write16(0x106, 0x0000); // LOCT=0
        m.custom().write16(0x180, 0x0000); // COLOR00
        m.custom().write16(0x1A0, 0x0ABC); // COLOR16 upper
        m.custom().write16(0x106, 0x0200); // LOCT=1
        m.custom().write16(0x1A0, 0x0123); // COLOR16 lower -> R=$A1, G=$B2, B=$C3
        m.custom().write16(0x106, 0x0000); // LOCT=0
        m.custom().write16(0x10C, 0x1000); // BPLCON4: BPLAM = $10

        // HAM-8 (bpu=8): pixel 0 = $00 (ctrl=0, val=0 -> colors_aga_[0 ^ $10] = $A1B2C3),
        // pixel 1 = $41 (ctrl=1 modify Blue, val6=1 -> B = (1<<2) | (0xC3 & 3) = $07)
        for (uint32_t i = 0; i < 4000; ++i) {
            // Word = $4000 (pixel 0 = 0, pixel 1 = 1 in plane 0 -> val6=1; plane 6 = 1 for pixel 1)
            m.bus().write16(0x030000 + i * 2u, 0x4000u); // plane 0: bit 14 set (pixel 1)
            m.bus().write16(0x040000 + i * 2u, 0x4000u); // plane 6: bit 14 set (pixel 1 -> ctrl=1)
        }
        m.custom().write16(0x096, 0x8300); // DMAEN + BPLEN
        m.custom().write16(0x08E, 0x2C81);
        m.custom().write16(0x090, 0xF4C1);
        m.custom().write16(0x092, 0x0038);
        m.custom().write16(0x094, 0x00D0);
        m.custom().write16(0x100, 0x0A10); // 8 bitplanes (BPU=0 + BPU3=1) + HAM + COLOR
        for (uint16_t p = 0; p < 8; ++p) {
            const uint16_t hi = (p == 0) ? 0x0003u : ((p == 6) ? 0x0004u : 0x0005u);
            m.custom().write16(0x0E0 + p * 4u, hi);
            m.custom().write16(0x0E2 + p * 4u, 0x0000u);
        }
        m.step_frame();
        const uint32_t* fb = m.custom().framebuffer();
        // Inside display window at y=100, x=32 (pixel 0) is $FFA1B2C3, x=34 (pixel 1) is $FFA1B207
        const uint32_t row = (100u - 28u) * 2u;
        EXPECT_EQ(fb[row * amiga::CustomChips::FB_WIDTH + 32u], 0xFFA1B2C3u);
        EXPECT_EQ(fb[row * amiga::CustomChips::FB_WIDTH + 34u], 0xFFA1B207u);
    }

    // 3. Copper CDANG=1 unlocks registers < $0040 on AGA (e.g. $0034 POTGO)
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A1200);
        std::vector<uint8_t> rom(512 * 1024, 0xFF);
        rom[0] = 0x00; rom[1] = 0x04; rom[2] = 0x00; rom[3] = 0x00;
        rom[4] = 0x00; rom[5] = 0xF8; rom[6] = 0x00; rom[7] = 0x08;
        rom[8] = 0x60; rom[9] = 0xFE;
        m.load_rom(rom.data(), rom.size());
        m.reset();
        m.bus().write8(0xBFE201, 0x01);
        m.bus().write8(0xBFE001, 0x00);

        m.custom().write16(0x02E, 0x0002); // COPCON: CDANG=1
        m.custom().write16(0x034, 0x0000); // POTGO = 0
        m.bus().write16(0x010000, 0x0034); m.bus().write16(0x010002, 0xAA00); // MOVE $0034 (POTGO)
        m.bus().write16(0x010004, 0xFFFF); m.bus().write16(0x010006, 0xFFFE); // CEND
        m.custom().write16(0x080, 0x0001); m.custom().write16(0x082, 0x0000);
        m.custom().write16(0x088, 0x0000);
        m.custom().write16(0x096, 0x8280); // DMAEN + COPEN
        m.step_frame();
        EXPECT_EQ(m.custom().potgo(), 0xAA00u);
    }
}

void test_chipset_video_pot_lof_bplcon4_and_auddat() {
    // 1. POT0DAT / POT1DAT counters reset on POTGO START ($034 bit 0) and respect RMB/Fire2 pull-down
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A500);
        m.reset();
        m.custom().write16(0x034, 0x0001); // POTGO START
        EXPECT_EQ(m.custom().read16(0x012), 0x0000u);
        m.set_mouse_buttons(false, true);  // Hold RMB (pulls POT0Y low)
        m.step_frame();
        const uint16_t p0 = m.custom().read16(0x012);
        EXPECT_EQ((p0 >> 8) > 0x80u, true);  // X counter counted up
        EXPECT_EQ((p0 & 0xFFu), 0x00u);      // Y counter held at 0 by RMB
    }

    // 2. Interlaced LOF alternates 312 / 313 lines per PAL frame
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A500);
        m.reset();
        m.custom().write16(0x100, 0x0204); // BPLCON0: LACE=1 | COLOR=1
        m.custom().write16(0x02A, 0x8000); // VPOSW: LOF=1 -> 313 lines
        m.step_frame();
        const bool lof1 = (m.custom().read16(0x004) & 0x8000u) != 0u;
        m.step_frame();
        const bool lof2 = (m.custom().read16(0x004) & 0x8000u) != 0u;
        EXPECT_EQ(lof1 != lof2, true);
    }

    // 3. Manual AUD0DAT write without DMA triggers AUD0 interrupt (INTREQ bit 7)
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A500);
        m.reset();
        m.custom().write16(0x09C, 0x7FFF); // Clear INTREQ
        m.custom().write16(0x096, 0x0001); // Ensure AUD0 DMA is OFF
        m.custom().write16(0x0AA, 0x1234); // Write AUD0DAT manually
        EXPECT_EQ((m.custom().read16(0x01E) & (1u << 7)) != 0u, true);
    }

    // 4. AGA mid-scanline BPLCON4 ($10C) split via Copper
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A1200);
        std::vector<uint8_t> rom(512 * 1024, 0xFF);
        rom[0] = 0x00; rom[1] = 0x04; rom[2] = 0x00; rom[3] = 0x00;
        rom[4] = 0x00; rom[5] = 0xF8; rom[6] = 0x00; rom[7] = 0x08;
        rom[8] = 0x60; rom[9] = 0xFE;
        m.load_rom(rom.data(), rom.size());
        m.reset();
        m.bus().write8(0xBFE201, 0x01);
        m.bus().write8(0xBFE001, 0x00);

        for (uint32_t i = 0; i < 4000; ++i) {
            m.bus().write16(0x030000 + i * 2u, 0xFFFFu); // plane 0 = 1 -> color_idx = 1
        }
        m.custom().write16(0x182, 0x0F00); // COLOR01 = Red
        m.custom().write16(0x106, 0x2000); // Bank 1
        m.custom().write16(0x182, 0x00F0); // COLOR33 (idx 1 ^ 0x20) = Green
        m.custom().write16(0x106, 0x0000); // Bank 0

        // Copper: set BPLCON4=$0011 (BPLAM=0), WAIT line 100 HP $48, set BPLCON4=$2011 (BPLAM=$20)
        m.bus().write16(0x010000, 0x010C); m.bus().write16(0x010002, 0x0011);
        m.bus().write16(0x010004, 0x6491); m.bus().write16(0x010006, 0xFFFE);
        m.bus().write16(0x010008, 0x010C); m.bus().write16(0x01000A, 0x2011);
        m.bus().write16(0x01000C, 0xFFFF); m.bus().write16(0x01000E, 0xFFFE);

        m.custom().write16(0x08E, 0x2C81);
        m.custom().write16(0x090, 0xF4C1);
        m.custom().write16(0x092, 0x0038);
        m.custom().write16(0x094, 0x00D0);
        m.custom().write16(0x100, 0x1200); // 1 bitplane
        m.custom().write16(0x0E0, 0x0003); m.custom().write16(0x0E2, 0x0000);
        m.custom().write16(0x080, 0x0001); m.custom().write16(0x082, 0x0000);
        m.custom().write16(0x088, 0x0000);
        m.custom().write16(0x096, 0x8380); // DMAEN + BPLEN + COPEN
        m.step_frame();

        const uint32_t row = (100u - 28u) * 2u;
        const uint32_t* fb = m.custom().framebuffer();
        EXPECT_EQ(fb[row * amiga::CustomChips::FB_WIDTH + 300u], 0xFFFF0000u); // Red before HP=$48
        EXPECT_EQ(fb[row * amiga::CustomChips::FB_WIDTH + 500u], 0xFF00FF00u); // Green after HP=$48
    }

    // 5. ECS/AGA BEAMCON0 ($1DC) PAL <-> NTSC switching (262 lines + VPOSR NTSC bit 12)
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A1200);
        m.reset();
        EXPECT_EQ((m.custom().read16(0x004) & 0x7F00u), 0x2300u); // Alice PAL
        m.custom().write16(0x1DC, 0x0000u); // Clear PAL bit -> NTSC
        EXPECT_EQ((m.custom().read16(0x004) & 0x7F00u), 0x3300u); // Alice NTSC
        // Step 262 lines * 454 CPU cycles -> VERTB (bit 5) must fire at 262 lines
        m.custom().write16(0x09C, 0x7FFF);
        bool idx = false;
        for (int l = 0; l < 262; ++l) {
            m.custom().tick_cpu_cycles(amiga::CustomChips::CPU_CYCLES_PER_LINE, false, false, idx);
        }
        EXPECT_EQ((m.custom().read16(0x01E) & (1u << 5)) != 0u, true);
    }

    // 6. Mid-line Copper horizontal sprite multiplexing (SPR0POS + SPR0DATA twice on line 100)
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A500);
        std::vector<uint8_t> rom(256 * 1024, 0xFF);
        rom[0] = 0x00; rom[1] = 0x04; rom[2] = 0x00; rom[3] = 0x00;
        rom[4] = 0x00; rom[5] = 0xF8; rom[6] = 0x00; rom[7] = 0x08;
        rom[8] = 0x60; rom[9] = 0xFE;
        m.load_rom(rom.data(), rom.size());
        m.reset();
        m.bus().write8(0xBFE201, 0x01);
        m.bus().write8(0xBFE001, 0x00);

        m.custom().write16(0x1A2, 0x0F00); // COLOR17 (Sprite 0 color 1) = Red
        // Copper at $010000: on line 100, draw SPR0 at hstart=$90 ($0140=$2C90, $0144=$FFFF)
        // then WAIT HP $58 ($64B1), move SPR0 to hstart=$D0 ($0140=$2CD0, $0144=$FFFF)
        m.bus().write16(0x010000, 0x6401); m.bus().write16(0x010002, 0xFFFE); // WAIT line 100
        m.bus().write16(0x010004, 0x0140); m.bus().write16(0x010006, 0x2C90); // SPR0POS h=$90
        m.bus().write16(0x010008, 0x0146); m.bus().write16(0x01000A, 0x0000); // SPR0DATB=0
        m.bus().write16(0x01000C, 0x0144); m.bus().write16(0x01000E, 0xFFFF); // SPR0DATA=$FFFF
        m.bus().write16(0x010010, 0x64B1); m.bus().write16(0x010012, 0xFFFE); // WAIT HP $58
        m.bus().write16(0x010014, 0x0140); m.bus().write16(0x010016, 0x2CD0); // SPR0POS h=$D0
        m.bus().write16(0x010018, 0x0144); m.bus().write16(0x01001A, 0xFFFF); // SPR0DATA=$FFFF
        m.bus().write16(0x01001C, 0xFFFF); m.bus().write16(0x01001E, 0xFFFE); // CEND

        m.custom().write16(0x08E, 0x2C81);
        m.custom().write16(0x090, 0xF4C1);
        m.custom().write16(0x092, 0x0038);
        m.custom().write16(0x094, 0x00D0);
        m.custom().write16(0x100, 0x1200);
        m.custom().write16(0x0E0, 0x0003); m.custom().write16(0x0E2, 0x0000);
        m.custom().write16(0x080, 0x0001); m.custom().write16(0x082, 0x0000);
        m.custom().write16(0x088, 0x0000);
        m.custom().write16(0x096, 0x8380); // DMAEN + BPLEN + COPEN
        m.step_frame();

        const uint32_t row = (100u - 28u) * 2u;
        const uint32_t* fb = m.custom().framebuffer();
        const uint32_t x1 = (0x90u * 2u - amiga::CustomChips::VISIBLE_HSTART) * 2u;
        const uint32_t x2 = (0xD0u * 2u - amiga::CustomChips::VISIBLE_HSTART) * 2u;
        EXPECT_EQ(fb[row * amiga::CustomChips::FB_WIDTH + x1], 0xFFFF0000u);
        EXPECT_EQ(fb[row * amiga::CustomChips::FB_WIDTH + x2], 0xFFFF0000u);
    }

    // 7. Early DDFSTRT ($0028) steals Sprite 5..7 DMA slots while Sprite 0..4 still render
    {
        amiga::Amiga500 m;
        m.set_model(amiga::AmigaModel::A500);
        std::vector<uint8_t> rom(256 * 1024, 0xFF);
        rom[0] = 0x00; rom[1] = 0x04; rom[2] = 0x00; rom[3] = 0x00;
        rom[4] = 0x00; rom[5] = 0xF8; rom[6] = 0x00; rom[7] = 0x08;
        rom[8] = 0x60; rom[9] = 0xFE;
        m.load_rom(rom.data(), rom.size());
        m.reset();
        m.bus().write8(0xBFE201, 0x01);
        m.bus().write8(0xBFE001, 0x00);

        // Sprite 0 data at $020000 (x=$A0), Sprite 7 data at $020100 (x=$B0)
        m.bus().write16(0x020000, 0x60A0); m.bus().write16(0x020002, 0x7000);
        m.bus().write16(0x020100, 0x60B0); m.bus().write16(0x020102, 0x7000);
        for (uint32_t i = 0; i < 16; ++i) {
            m.bus().write16(0x020004 + i * 4u, 0xFFFF); m.bus().write16(0x020006 + i * 4u, 0x0000);
            m.bus().write16(0x020104 + i * 4u, 0xFFFF); m.bus().write16(0x020106 + i * 4u, 0x0000);
        }
        m.custom().write16(0x1A2, 0x0F00); // COLOR17 (Sprite 0 col 1) = Red
        m.custom().write16(0x1BA, 0x00F0); // COLOR29 (Sprite 7 col 1) = Green

        m.custom().write16(0x08E, 0x2C81);
        m.custom().write16(0x090, 0xF4C1);
        m.custom().write16(0x092, 0x0028); // Early DDFSTRT = $28 -> steals Sprite 5..7 ($28..$33)
        m.custom().write16(0x094, 0x00D0);
        m.custom().write16(0x100, 0x1200); // 1 bitplane at $030000
        m.custom().write16(0x0E0, 0x0003); m.custom().write16(0x0E2, 0x0000);
        m.custom().write16(0x120, 0x0002); m.custom().write16(0x122, 0x0000); // SPR0PT
        m.custom().write16(0x13C, 0x0002); m.custom().write16(0x13E, 0x0100); // SPR7PT
        m.custom().write16(0x096, 0x8320); // DMAEN + BPLEN + SPREN
        m.step_frame();

        const uint32_t row = (100u - 28u) * 2u;
        const uint32_t* fb = m.custom().framebuffer();
        const uint32_t x0 = (0xA0u * 2u - amiga::CustomChips::VISIBLE_HSTART) * 2u;
        const uint32_t x7 = (0xB0u * 2u - amiga::CustomChips::VISIBLE_HSTART) * 2u;
        EXPECT_EQ(fb[row * amiga::CustomChips::FB_WIDTH + x0], 0xFFFF0000u); // Sprite 0 visible
        EXPECT_EQ(fb[row * amiga::CustomChips::FB_WIDTH + x7], 0xFF000000u); // Sprite 7 killed by DDFSTRT=$28
    }
}

void test_cia_sdr_output_and_sp_irq() {
    amiga::Cia8520 cia;
    cia.reset();
    // Enable Timer A + SP interrupts in ICR mask
    cia.write(0x0D, 0x89); // bit 0 (TA) + bit 3 (SP)
    // Timer A period = 4 E-clocks
    cia.write(0x04, 0x04);
    cia.write(0x05, 0x00);
    // CRA: SPMODE=1 (bit 6 = output), START=1 (bit 0), LOAD=1 (bit 4)
    cia.write(0x0E, 0x51);
    cia.write(0x0C, 0xA5); // Write SDR -> starts 16-underflow (64 E-clock) shift

    // After 60 E-clocks (15 Timer A underflows), SP interrupt must NOT be set yet
    cia.tick_e_clocks(60);
    EXPECT_EQ(cia.sp_pending(), false);

    // After 4 more E-clocks (16th underflow = 8 bits shifted), SP interrupt fires
    cia.tick_e_clocks(4);
    EXPECT_EQ(cia.sp_pending(), true);
    EXPECT_EQ(cia.irq_active(), true);
}

void test_cia_pb6_pb7_and_cnt() {
    amiga::Cia8520 cia;
    cia.reset();
    cia.write(0x03, 0xFF); // DDRB = all output
    cia.write(0x01, 0x00); // PRB = 0

    // 1. Timer A PB6 toggle output (CRA: PBON=0x02 | OUTMODE=0x04 | START=0x01 | LOAD=0x10 = 0x17)
    cia.write(0x04, 3);
    cia.write(0x05, 0);
    cia.write(0x0E, 0x17);
    EXPECT_EQ((cia.port_b() & 0x40u) != 0u, true);  // PB6 starts high on START
    cia.tick_e_clocks(3);
    EXPECT_EQ((cia.port_b() & 0x40u) != 0u, false); // PB6 toggles low on 1st underflow
    cia.tick_e_clocks(3);
    EXPECT_EQ((cia.port_b() & 0x40u) != 0u, true);  // PB6 toggles high on 2nd underflow

    // 2. Timer B counting CNT pulses (CRB: INMODE=01 -> 0x20 | PBON=0x02 | OUTMODE=0x04 | START=0x01 | LOAD=0x10 = 0x37)
    cia.write(0x0D, 0x82); // Enable TB IRQ
    cia.write(0x06, 2);
    cia.write(0x07, 0);
    cia.write(0x0F, 0x37);
    cia.pulse_cnt(1);
    EXPECT_EQ((cia.icr_data() & 0x02u), 0u);
    cia.pulse_cnt(1);
    EXPECT_EQ((cia.icr_data() & 0x02u), 0x02u); // Underflow on 2nd CNT pulse
    EXPECT_EQ((cia.port_b() & 0x80u) != 0u, false); // PB7 toggled low
}

void test_floppy_background_rotation_and_settle_noise() {
    amiga::Amiga500 m;
    m.set_model(amiga::AmigaModel::A500);
    std::vector<uint8_t> rom(256 * 1024, 0xFF);
    rom[0] = 0x00; rom[1] = 0x04; rom[2] = 0x00; rom[3] = 0x00;
    rom[4] = 0x00; rom[5] = 0xF8; rom[6] = 0x00; rom[7] = 0x08;
    rom[8] = 0x60; rom[9] = 0xFE;
    m.load_rom(rom.data(), rom.size());
    std::vector<uint8_t> adf(amiga::FloppyDrive::ADF_SIZE, 0);
    adf[0] = 'D'; adf[1] = 'O'; adf[2] = 'S'; adf[3] = 0;
    m.set_floppy_enabled(0, true);
    m.set_floppy_enabled(1, true);
    EXPECT_EQ(m.floppy(0).insert_adf(adf.data(), adf.size()), true);
    EXPECT_EQ(m.floppy(1).insert_adf(adf.data(), adf.size()), true);
    m.reset();

    // Start motor on DF1 first, then deselect DF1 and select DF0 -> DF1 keeps spinning in background!
    m.bus().write8(0xBFD300, 0xFF);
    m.bus().write8(0xBFD100, 0xFF);
    m.step_frame();
    m.bus().write8(0xBFD100, 0x7F); // MTR=0
    m.step_frame();
    m.bus().write8(0xBFD100, 0x6F); // SEL1=0 (DF1 selected, MTR=0 -> motor_on=true)
    m.step_frame();
    m.bus().write8(0xBFD100, 0x77); // SEL1=1, SEL0=0 (DF0 active, DF1 deselected with motor still ON)
    const uint32_t df1_pos_before = m.floppy(1).capture_state().track_pos;
    for (int f = 0; f < 5; ++f) m.step_frame();
    const uint32_t df1_pos_after = m.floppy(1).capture_state().track_pos;
    EXPECT_EQ(df1_pos_after != df1_pos_before, true);
}

void test_adf_write_checksum_and_rtc_gating() {
    // 1. CD32 does NOT have an onboard RTC at $DC0000 (open-bus read)
    {
        amiga::Amiga500 cd32;
        cd32.set_model(amiga::AmigaModel::CD32);
        cd32.reset();
        (void)cd32.bus().read16(0x00DFF006u); // seed open bus from Custom (VHPOSR)
        const uint16_t open_w = cd32.bus().read16(0x00DC003Eu);
        EXPECT_EQ(open_w, cd32.bus().read16(0x00DFF006u));
    }

    // 2. Corrupted MFM checksum must NOT overwrite ADF sector
    {
        amiga::FloppyDrive fd;
        std::vector<uint8_t> adf(amiga::FloppyDrive::ADF_SIZE, 0x11u);
        EXPECT_EQ(fd.insert_adf(adf.data(), adf.size()), true);
        fd.write_mfm_word(0x4489u);
        for (int k = 0; k < 540; ++k) {
            fd.write_mfm_word(0xAAAAu); // Invalid info/checksum
        }
        fd.finish_write_track();
        bool idx = false;
        // Track still readable (not corrupted by invalid write)
        EXPECT_EQ(fd.sync_to_word(0x4489u, 8000u, idx), true);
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
    test_a4000_hdf_mmu_copy_and_ks3x();
    test_cpu_chipset_bus_interleaving_and_dma_wait();
    test_cia_e_clock_sync_and_cascade();
    test_fast_vs_chip_ram_timing_a1200_a4000();
    test_paula_adkcon_clxdat_and_bltpri();
    test_fat_gary_bus_error_and_native_ide();
    test_ipf_format_and_drive_mechanics();
    test_a2065_zorro2_ethernet_and_slirp();
    test_midi_uart_and_toccata_ahi();
    test_atapi_cdrom_and_cdda();
    test_cd32_akiko_c2p_nvram_and_pad();
    test_joystick_and_cd32_controller_regression();
    test_cd32_akiko_subcode_q_and_arf();
    test_cd32_fmv_mpeg_decoder_and_autoconfig();
    test_sd_amiga_format_and_rdb_hd();
    test_a600_ecs_brdrblnk_and_killehb();
    test_demanding_hardware_stress();
    test_a500_full_ocs_suite();
    test_a600_full_ecs_suite();
    test_a1200_full_aga_suite();
    test_chipset_video_pot_lof_bplcon4_and_auddat();
    test_cia_sdr_output_and_sp_irq();
    test_cia_pb6_pb7_and_cnt();
    test_floppy_background_rotation_and_settle_noise();
    test_adf_write_checksum_and_rtc_gating();

    if (g_failures == 0) {
        std::printf("All Amiga boot tests passed.\n");
        return EXIT_SUCCESS;
    }
    std::fprintf(stderr, "%d test failure(s).\n", g_failures);
    return EXIT_FAILURE;
}
