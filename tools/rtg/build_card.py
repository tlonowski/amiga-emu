#!/usr/bin/env python3
"""
Builds tools/rtg/AmiRTG.card: a native AmigaOS HUNK_CODE Picasso96 .card library
for Ami the Emu's virtual Zorro III/II RTG device (Manufacturer $07DB, Product $60).
"""
import os
import struct
from pathlib import Path


class Asm68k:
    def __init__(self):
        self.buf = bytearray()
        self.labels = {}
        self.fixups = []  # (offset, kind, target_label, addend)
        self.relocs32 = []  # list of offsets in buf needing HUNK_RELOC32

    def pos(self) -> int:
        return len(self.buf)

    def align2(self):
        if len(self.buf) & 1:
            self.buf.append(0)

    def align4(self):
        while len(self.buf) & 3:
            self.buf.append(0)

    def label(self, name: str):
        self.labels[name] = self.pos()

    def w8(self, v: int):
        self.buf.append(v & 0xFF)

    def w16(self, v: int):
        self.buf.extend(struct.pack(">H", v & 0xFFFF))

    def w32(self, v: int):
        self.buf.extend(struct.pack(">I", v & 0xFFFFFFFF))

    def i16(self, v: int):
        self.buf.extend(struct.pack(">h", v))

    def cstr(self, s: str):
        self.buf.extend(s.encode("ascii"))
        self.buf.append(0)

    def ptr_label(self, target: str):
        self.relocs32.append(self.pos())
        self.fixups.append((self.pos(), "abs32", target, 0))
        self.w32(0)

    def lea_pc(self, an: int, target: str):
        # 41FA + 2*an -> LEA d16(PC), An
        self.w16(0x41FA | (an << 9))
        self.fixups.append((self.pos(), "pc16", target, 0))
        self.w16(0)

    def bsr(self, target: str):
        self.w16(0x6100)
        self.fixups.append((self.pos(), "pc16", target, 0))
        self.w16(0)

    def bra(self, target: str):
        self.w16(0x6000)
        self.fixups.append((self.pos(), "pc16", target, 0))
        self.w16(0)

    def beq(self, target: str):
        self.w16(0x6700)
        self.fixups.append((self.pos(), "pc16", target, 0))
        self.w16(0)

    def bne(self, target: str):
        self.w16(0x6600)
        self.fixups.append((self.pos(), "pc16", target, 0))
        self.w16(0)

    def blo(self, target: str):
        self.w16(0x6500)
        self.fixups.append((self.pos(), "pc16", target, 0))
        self.w16(0)

    def bge(self, target: str):
        self.w16(0x6C00)
        self.fixups.append((self.pos(), "pc16", target, 0))
        self.w16(0)

    def resolve(self):
        for off, kind, target, addend in self.fixups:
            t = self.labels[target] + addend
            if kind == "abs32":
                struct.pack_into(">I", self.buf, off, t & 0xFFFFFFFF)
            elif kind == "pc16":
                disp = t - off
                assert -32768 <= disp <= 32767, f"pc16 overflow to {target}: {disp}"
                struct.pack_into(">h", self.buf, off, disp)
            else:
                raise ValueError(kind)

    def to_hunk_exe(self) -> bytes:
        self.align4()
        self.resolve()
        n_longs = len(self.buf) // 4
        out = bytearray()
        # HUNK_HEADER
        out.extend(struct.pack(">IIIIII", 0x03F3, 0, 1, 0, 0, n_longs))
        # HUNK_CODE
        out.extend(struct.pack(">II", 0x03E9, n_longs))
        out.extend(self.buf)
        if self.relocs32:
            out.extend(struct.pack(">III", 0x03EC, len(self.relocs32), 0))
            for r in self.relocs32:
                out.extend(struct.pack(">I", r))
            out.extend(struct.pack(">I", 0))
        # HUNK_END
        out.extend(struct.pack(">I", 0x03F2))
        return bytes(out)


def build_amirtg_card() -> bytes:
    a = Asm68k()

    # Safety entry if executed directly: MOVEQ #-1,D0 ; RTS
    a.w16(0x70FF)
    a.w16(0x4E75)

    # struct Resident
    a.label("resident")
    a.w16(0x4AFC)                  # rt_MatchWord
    a.ptr_label("resident")        # rt_MatchTag
    a.ptr_label("end_tag")         # rt_EndSkip
    a.w8(0x80)                     # rt_Flags = RTF_AUTOINIT
    a.w8(1)                        # rt_Version
    a.w8(9)                        # rt_Type = NT_LIBRARY
    a.w8(0)                        # rt_Pri
    a.ptr_label("lib_name")        # rt_Name
    a.ptr_label("id_str")          # rt_IdString
    a.ptr_label("auto_init")       # rt_Init

    a.label("lib_name")
    a.cstr("AmiRTG.card")
    a.label("card_name")
    a.cstr("AmiRTG")
    a.label("id_str")
    a.cstr("AmiRTG.card 1.0 (13.12.2026)")
    a.label("ver_str")
    a.cstr("$VER: AmiRTG.card 1.0 (13.12.2026)")
    a.label("exp_name")
    a.cstr("expansion.library")
    a.align2()

    # AutoInit table
    a.label("auto_init")
    a.w32(48)                      # LibBase size (34 + extras)
    a.ptr_label("func_table")
    a.ptr_label("data_table")
    a.ptr_label("init_func")

    a.label("func_table")
    a.ptr_label("lib_open")        # -6
    a.ptr_label("lib_close")       # -12
    a.ptr_label("lib_expunge")     # -18
    a.ptr_label("lib_ext")         # -24
    a.ptr_label("find_card")       # -30
    a.ptr_label("init_card")       # -36
    a.w32(0xFFFFFFFF)

    a.label("data_table")
    # InitStruct: ln_Type=9 (NT_LIBRARY), ln_Name, lib_Flags=0x06, lib_Version=1, lib_Revision=0, lib_IdString
    a.w16(0xA008); a.w16(0x0900)
    a.w16(0x800A); a.ptr_label("lib_name")
    a.w16(0xA00E); a.w16(0x0600)
    a.w16(0x9014); a.w16(0x0001)
    a.w16(0x9016); a.w16(0x0000)
    a.w16(0x8018); a.ptr_label("id_str")
    a.w16(0x0000)
    a.align2()

    # init_func(D0=LibBase, A0=SegList, A6=SysBase) -> D0=LibBase
    a.label("init_func")
    a.w16(0x2040)                  # MOVEA.L D0, A0
    a.w16(0x2148); a.i16(36)       # MOVE.L A0, 36(A0) (dummy) -> actually store SegList at 36(A0)?
    a.w16(0x214E); a.i16(36)       # MOVE.L A6, 36(A0) (save SysBase)
    a.w16(0x4E75)                  # RTS (D0 is already LibBase)

    # lib_open(A6=LibBase) -> D0=LibBase
    a.label("lib_open")
    a.w16(0x526E); a.i16(32)       # ADDQ.W #1, lib_OpenCnt(A6)
    a.w16(0x08AE); a.w16(3); a.i16(14)  # BCLR #3, lib_Flags(A6)
    a.w16(0x200E)                  # MOVE.L A6, D0
    a.w16(0x4E75)                  # RTS

    # lib_close(A6=LibBase) -> D0=0
    a.label("lib_close")
    a.w16(0x536E); a.i16(32)       # SUBQ.W #1, lib_OpenCnt(A6)
    a.label("lib_expunge")
    a.label("lib_ext")
    a.w16(0x7000)                  # MOVEQ #0, D0
    a.w16(0x4E75)                  # RTS

    # ------------------------------------------------------------------
    # FindCard(A0 = struct BoardInfo *bi, A6 = LibBase) -> D0 = BOOL
    # ------------------------------------------------------------------
    a.label("find_card")
    a.w16(0x48E7); a.w16(0x3032)   # MOVEM.L D2-D3/A2-A3/A6, -(A7)
    a.w16(0x2448)                  # MOVEA.L A0, A2 (bi)
    a.w16(0x2C78); a.w16(0x0004)   # MOVEA.L $4.W, A6 (SysBase)
    a.lea_pc(1, "exp_name")        # LEA exp_name(PC), A1
    a.w16(0x7000)                  # MOVEQ #0, D0
    a.w16(0x4EAE); a.i16(-552)     # JSR OpenLibrary(A6)
    a.w16(0x4A80)                  # TST.L D0
    a.beq("fc_fail")
    a.w16(0x2640)                  # MOVEA.L D0, A3 (ExpBase)
    a.w16(0x2C40)                  # MOVEA.L D0, A6
    a.w16(0x91C8)                  # SUBA.L A0, A0 (oldConfigDev = NULL)
    a.w16(0x203C); a.w32(0x000007DB)  # MOVE.L #$07DB, D0
    a.w16(0x7260)                  # MOVEQ #$60, D1
    a.w16(0x4EAE); a.i16(-72)      # JSR FindConfigDev(A6)
    a.w16(0x2400)                  # MOVE.L D0, D2 (cd)
    # CloseLibrary(ExpBase)
    a.w16(0x224B)                  # MOVEA.L A3, A1
    a.w16(0x2C78); a.w16(0x0004)   # MOVEA.L $4.W, A6
    a.w16(0x4EAE); a.i16(-414)     # JSR CloseLibrary(A6)
    a.w16(0x4A82)                  # TST.L D2
    a.beq("fc_fail")

    a.w16(0x2042)                  # MOVEA.L D2, A0 (ConfigDev*)
    a.w16(0x2028); a.i16(0x20)     # MOVE.L cd_BoardAddr(A0), D0
    a.w16(0x2228); a.i16(0x24)     # MOVE.L cd_BoardSize(A0), D1
    a.w16(0x2540); a.i16(0x04)     # MOVE.L D0, bi_MemoryBase(A2)
    # If cd_BoardSize >= $01000000 -> Zorro III (MMIO at +$800000, VRAM 8MB)
    a.w16(0x0C81); a.w32(0x01000000)
    a.blo("fc_z2")
    a.w16(0x0680); a.w32(0x00800000)  # ADDI.L #$800000, D0
    a.w16(0x2540); a.i16(0x00)        # MOVE.L D0, bi_RegisterBase(A2)
    a.w16(0x257C); a.w32(0x00800000); a.i16(0x0C)  # bi_MemorySize = 8MB
    a.bra("fc_check_magic")
    a.label("fc_z2")
    a.w16(0x0680); a.w32(0x001F0000)  # ADDI.L #$1F0000, D0
    a.w16(0x2540); a.i16(0x00)        # MOVE.L D0, bi_RegisterBase(A2)
    a.w16(0x257C); a.w32(0x00180000); a.i16(0x0C)  # bi_MemorySize = 1.5MB

    a.label("fc_check_magic")
    a.w16(0x206A); a.i16(0x00)     # MOVEA.L bi_RegisterBase(A2), A0
    a.w16(0x2010)                  # MOVE.L (A0), D0
    a.w16(0x0C80); a.w32(0x41525447)  # CMPI.L #'ARTG', D0
    a.bne("fc_fail")
    a.w16(0x70FF)                  # MOVEQ #-1, D0 (TRUE)
    a.w16(0x4CDF); a.w16(0x4C0C)   # MOVEM.L (A7)+, D2-D3/A2-A3/A6
    a.w16(0x4E75)

    a.label("fc_fail")
    a.w16(0x7000)                  # MOVEQ #0, D0
    a.w16(0x4CDF); a.w16(0x4C0C)
    a.w16(0x4E75)

    # ------------------------------------------------------------------
    # InitCard(A0 = struct BoardInfo *bi) -> D0 = BOOL
    # ------------------------------------------------------------------
    a.label("init_card")
    a.w16(0x48E7); a.w16(0x0024)   # MOVEM.L A2/A5, -(A7)
    a.w16(0x2448)                  # MOVEA.L A0, A2 (bi)

    a.lea_pc(1, "card_name")
    a.w16(0x2549); a.i16(0x10)     # bi->BoardName = "AmiRTG"
    a.w16(0x257C); a.w32(1); a.i16(0xAA)       # bi->BoardType = 1
    a.w16(0x257C); a.w32(0); a.i16(0xAE)       # bi->PaletteChipType = 0
    a.w16(0x257C); a.w32(0); a.i16(0xB2)       # bi->GraphicsControllerType = 0
    a.w16(0x257C); a.w32(0x0E46); a.i16(0xB6)  # bi->RGBFormats = CLUT|R8G8B8|A8R8G8B8|B8G8R8A8|R5G6B5|R5G5B5
    a.w16(0x257C); a.w32(0x8002); a.i16(0xBA)  # bi->Flags = BIF_INDISPLAYCHAIN | ...
    a.w16(0x357C); a.w16(0x0E46); a.i16(0xC8)  # bi->SoftSpriteFlags (UWORD at 0xC8)

    # MaxHorValue[0..4], MaxVerValue[0..4] (0x00CA..0x00DC) and
    # MaxHorResolution[0..4], MaxVerResolution[0..4] (0x00DE..0x00F0) = 0xFFFF
    a.w16(0x303C); a.w16(0xFFFF)
    for off in range(0xCA, 0xF2, 2):
        a.w16(0x3540); a.i16(off)

    # PixelClockCount[0..4] = 1 (0x00FE..0x010E)
    a.w16(0x7001)
    for off in range(0xFE, 0x110, 4):
        a.w16(0x2540); a.i16(off)

    # Wire BoardInfo callbacks
    callbacks = [
        (0x11A, "fn_set_switch"),
        (0x11E, "fn_set_color_array"),
        (0x122, "fn_set_dac"),
        (0x126, "fn_set_gc"),
        (0x12A, "fn_set_panning"),
        (0x12E, "fn_calc_bpr"),
        (0x132, "fn_calc_mem"),
        (0x136, "fn_get_compat_fmts"),
        (0x13A, "fn_set_display"),
        (0x13E, "fn_resolve_pclk"),
        (0x142, "fn_get_pclk"),
        (0x146, "fn_set_clock"),
        (0x14A, "fn_set_clock"),
        (0x14E, "fn_set_mem_mode"),
        (0x152, "fn_set_write_mask"),
        (0x156, "fn_set_clear_mask"),
        (0x15A, "fn_set_read_plane"),
        (0x162, "fn_wait_vsync"),
        (0x176, "fn_blit_rect"),
        (0x186, "fn_blit_pattern"),
        (0x196, "fn_blit_template"),
        (0x19E, "fn_draw_line"),
        (0x1A6, "fn_wait_blitter"),
        (0x1AE, "fn_invert_rect"),
        (0x1B6, "fn_fill_rect"),
    ]
    for off, lbl in callbacks:
        a.lea_pc(1, lbl)
        a.w16(0x2549); a.i16(off)

    a.w16(0x70FF)                  # MOVEQ #-1, D0
    a.w16(0x4CDF); a.w16(0x2400)   # MOVEM.L (A7)+, A2/A5
    a.w16(0x4E75)

    # Helper: convert D7 (Picasso96 RGBFT) -> D0 (RtgDevice format 0..5) and D1 (bpp 1..4)
    # RGBFT: 1=CLUT->0/1, 2=R8G8B8->5/3, 4=R5G6B5PC->1/2, 5=R5G5B5PC->2/2, 6=A8R8G8B8->3/4, 7=A8B8G8R8->4/4, 9=B8G8R8A8->4/4, 10=R5G6B5->1/2, 11=R5G5B5->2/2
    a.label("map_rgbft")
    a.w16(0x0C87); a.w32(1); a.beq("mf_clut")
    a.w16(0x0C87); a.w32(4); a.beq("mf_565")
    a.w16(0x0C87); a.w32(10); a.beq("mf_565")
    a.w16(0x0C87); a.w32(5); a.beq("mf_555")
    a.w16(0x0C87); a.w32(11); a.beq("mf_555")
    a.w16(0x0C87); a.w32(6); a.beq("mf_argb")
    a.w16(0x0C87); a.w32(7); a.beq("mf_bgra")
    a.w16(0x0C87); a.w32(9); a.beq("mf_bgra")
    a.w16(0x0C87); a.w32(2); a.beq("mf_rgb24")
    a.label("mf_clut");  a.w16(0x7000); a.w16(0x7201); a.w16(0x4E75)
    a.label("mf_565");   a.w16(0x7001); a.w16(0x7202); a.w16(0x4E75)
    a.label("mf_555");   a.w16(0x7002); a.w16(0x7202); a.w16(0x4E75)
    a.label("mf_argb");  a.w16(0x7003); a.w16(0x7204); a.w16(0x4E75)
    a.label("mf_bgra");  a.w16(0x7004); a.w16(0x7204); a.w16(0x4E75)
    a.label("mf_rgb24"); a.w16(0x7005); a.w16(0x7203); a.w16(0x4E75)

    # SetSwitch(A0=bi, D0=state) -> D0=old_state
    a.label("fn_set_switch")
    a.w16(0x2268); a.i16(0x00)     # MOVEA.L bi_RegisterBase(A0), A1
    a.w16(0x2229); a.i16(0x0C)     # MOVE.L RTG_ENABLE(A1), D1
    a.w16(0x2340); a.i16(0x0C)     # MOVE.L D0, RTG_ENABLE(A1)
    a.w16(0x2001)                  # MOVE.L D1, D0
    a.w16(0x4E75)

    # SetDisplay(A0=bi, D0=state) -> D0=state
    a.label("fn_set_display")
    a.w16(0x2268); a.i16(0x00)
    a.w16(0x2340); a.i16(0x0C)     # RTG_ENABLE(A1) = D0
    a.w16(0x4E75)

    # SetColorArray(A0=bi, D0=start, D1=count)
    # bi->CLUT at 0x01C0? Standard Picasso96 bi->CLUT is at 0x01FC (256 * 3 bytes R,G,B)
    # Let's read from bi + 0x01FC (3 bytes per entry) -> write to MMIO + 0x0400 + idx*4
    a.label("fn_set_color_array")
    a.w16(0x48E7); a.w16(0x3020)   # MOVEM.L D2-D3/A2, -(A7)
    a.w16(0x2268); a.i16(0x00)     # A1 = RegisterBase
    a.w16(0xD3FC); a.w32(0x0400)   # A1 += 0x400 (CLUT MMIO)
    a.w16(0x0280); a.w32(0xFF)     # start &= 0xFF
    a.w16(0x2400); a.w16(0xE582)   # D2 = start * 4
    a.w16(0xD3C2)                  # ADDA.L D2, A1
    a.w16(0x2448); a.w16(0xD5FC); a.w32(0x01FC)  # A2 = bi + 0x1FC
    a.w16(0x2400); a.w16(0xD480); a.w16(0xD480)  # D2 = start * 3
    a.w16(0xD5C2)                  # ADDA.L D2, A2
    a.w16(0x4A41); a.beq("sca_done")
    a.w16(0x5341)                  # SUBQ.W #1, D1 (DBRA)
    a.label("sca_loop")
    a.w16(0x7400)                  # MOVEQ #0, D2
    a.w16(0x141A); a.w16(0xE18A)   # MOVE.B (A2)+, D2 ; LSL.L #8, D2
    a.w16(0x141A); a.w16(0xE18A)   # MOVE.B (A2)+, D2 ; LSL.L #8, D2
    a.w16(0x141A)                  # MOVE.B (A2)+, D2
    a.w16(0x22C2)                  # MOVE.L D2, (A1)+
    a.w16(0x51C9); a.i16(a.labels["sca_loop"] - a.pos())
    a.label("sca_done")
    a.w16(0x4CDF); a.w16(0x040C)
    a.w16(0x4E75)

    # SetGC(A0=bi, A1=ModeInfo*, D0=border)
    # ModeInfo: +0x12=Width(UWORD), +0x14=Height(UWORD)
    a.label("fn_set_gc")
    a.w16(0x2068); a.i16(0x00)     # A0 = RegisterBase
    a.w16(0x7000); a.w16(0x3029); a.i16(0x12)  # MOVE.W 0x12(A1), D0 (Width)
    a.beq("sgc_done")
    a.w16(0x2140); a.i16(0x10)     # RTG_WIDTH = D0
    a.w16(0x7000); a.w16(0x3029); a.i16(0x14)  # MOVE.W 0x14(A1), D0 (Height)
    a.w16(0x2140); a.i16(0x14)     # RTG_HEIGHT = D0
    a.w16(0x217C); a.w32(1); a.i16(0x0C)  # RTG_ENABLE = 1
    a.label("sgc_done")
    a.w16(0x4E75)

    # SetPanning(A0=bi, A1=mem, D0=width, D1=xoff, D2=yoff, D7=RGBFT)
    a.label("fn_set_panning")
    a.w16(0x48E7); a.w16(0x3820)   # MOVEM.L D2-D4/A2, -(A7)
    a.w16(0x2448)                  # A2 = bi
    a.w16(0x2809)                  # D4 = mem
    a.w16(0x98AA); a.i16(0x04)     # SUB.L bi_MemoryBase(A2), D4 -> VRAM offset
    a.w16(0x2600)                  # D3 = width (pixels)
    a.bsr("map_rgbft")             # D0 = format, D1 = bpp
    a.w16(0x206A); a.i16(0x00)     # A0 = RegisterBase
    a.w16(0x2140); a.i16(0x1C)     # RTG_FORMAT = D0
    a.w16(0xC6C1)                  # MULU.W D1, D3 -> pitch = width * bpp
    a.w16(0x2143); a.i16(0x18)     # RTG_PITCH = pitch
    a.w16(0x2144); a.i16(0x20)     # RTG_FB_OFFSET = offset
    a.w16(0x217C); a.w32(1); a.i16(0x0C)  # RTG_ENABLE = 1
    a.w16(0x4CDF); a.w16(0x041C)
    a.w16(0x4E75)

    # CalculateBytesPerRow(A0=bi, D0=width, D7=RGBFT) -> D0 = width * bpp
    a.label("fn_calc_bpr")
    a.w16(0x2F02)                  # MOVE.L D2, -(A7)
    a.w16(0x2400); a.w16(0x0282); a.w32(0xFFFF)  # D2 = width
    a.bsr("map_rgbft")             # D1 = bpp
    a.w16(0xC4C1)                  # MULU.W D1, D2
    a.w16(0x2002)                  # MOVE.L D2, D0
    a.w16(0x241F)                  # MOVE.L (A7)+, D2
    a.w16(0x4E75)

    # CalculateMemory(A0=bi, A1=mem, D7=RGBFT) -> D0 = mem
    a.label("fn_calc_mem")
    a.w16(0x2009)                  # MOVE.L A1, D0
    a.w16(0x4E75)

    # GetCompatibleFormats(A0=bi, D7=RGBFT) -> D0 = 0x0E46
    a.label("fn_get_compat_fmts")
    a.w16(0x203C); a.w32(0x00000E46)
    a.w16(0x4E75)

    # ResolvePixelClock(A0=bi, A1=ModeInfo*, D0=clock, D7=RGBFT) -> D0 = clockIndex (0)
    # Writes ModeInfo->PixelClock (0x2C), Numerator=98 (0x2A), Denominator=14 (0x2B)
    a.label("fn_resolve_pclk")
    a.w16(0x2340); a.i16(0x2C)     # MOVE.L D0, 0x2C(A1)
    a.w16(0x137C); a.w16(0x0062); a.i16(0x2A)  # MOVE.B #$62, 0x2A(A1)
    a.w16(0x137C); a.w16(0x000E); a.i16(0x2B)  # MOVE.B #$0E, 0x2B(A1)
    a.w16(0x7000)                  # MOVEQ #0, D0 (clock index 0)
    a.w16(0x4E75)

    # GetPixelClock(A0=bi, A1=ModeInfo*, D0=idx, D7=RGBFT) -> D0 = 100227260 Hz
    a.label("fn_get_pclk")
    a.w16(0x203C); a.w32(100227260)
    a.w16(0x4E75)

    # No-ops
    a.label("fn_set_dac")
    a.label("fn_set_clock")
    a.label("fn_set_mem_mode")
    a.label("fn_set_write_mask")
    a.label("fn_set_clear_mask")
    a.label("fn_set_read_plane")
    a.label("fn_wait_vsync")
    a.label("fn_wait_blitter")
    a.w16(0x7000)
    a.w16(0x4E75)

    # ------------------------------------------------------------------
    # 2D Hardware Acceleration Callbacks (using RtgDevice MMIO Blitter!)
    # RenderInfo: +0x00=Memory(APTR), +0x04=BytesPerRow(UWORD), +0x08=RGBFormat(ULONG)
    # ------------------------------------------------------------------
    # FillRect(A0=bi, A1=ri, D0=x, D1=y, D2=w, D3=h, D4=pen, D5=mask, D7=RGBFT)
    a.label("fn_fill_rect")
    a.w16(0x48E7); a.w16(0x3F20)   # MOVEM.L D2-D7/A2, -(A7)
    a.w16(0x2468); a.i16(0x00)     # A2 = RegisterBase
    a.w16(0x2629); a.i16(0x00)     # D3_tmp? Wait: use D6 = ri->Memory - bi->MemoryBase
    a.w16(0x2C11)                  # MOVE.L (A1), D6 (ri->Memory)
    a.w16(0x9C68); a.i16(0x04)     # SUB.L bi_MemoryBase(A0), D6
    a.w16(0x2546); a.i16(0x104)    # BLT_DST_ADDR = D6
    a.w16(0x7C00); a.w16(0x3C29); a.i16(0x04)  # MOVE.W 4(A1), D6 (BytesPerRow)
    a.w16(0x2546); a.i16(0x10C)    # BLT_DST_PITCH = D6
    a.w16(0x2540); a.i16(0x118)    # BLT_DST_X = D0
    a.w16(0x2541); a.i16(0x11C)    # BLT_DST_Y = D1
    a.w16(0x2542); a.i16(0x120)    # BLT_WIDTH = D2
    a.w16(0x2543); a.i16(0x124)    # BLT_HEIGHT = D3
    a.w16(0x2544); a.i16(0x128)    # BLT_FG_COLOR = D4
    a.w16(0x2545); a.i16(0x130)    # BLT_MASK = D5
    a.bsr("map_rgbft")             # D1 = bpp
    a.w16(0x2541); a.i16(0x134)    # BLT_BPP = D1
    a.w16(0x257C); a.w32(0xCC); a.i16(0x13C)  # BLT_ROP = SRCCOPY
    a.w16(0x257C); a.w32(1); a.i16(0x138)     # BLT_CMD = FillRect
    a.w16(0x4CDF); a.w16(0x04FC)
    a.w16(0x4E75)

    # InvertRect(A0=bi, A1=ri, D0=x, D1=y, D2=w, D3=h, D5=mask, D7=RGBFT)
    a.label("fn_invert_rect")
    a.w16(0x48E7); a.w16(0x3F20)
    a.w16(0x2468); a.i16(0x00)
    a.w16(0x2C11); a.w16(0x9C68); a.i16(0x04)
    a.w16(0x2546); a.i16(0x104)
    a.w16(0x7C00); a.w16(0x3C29); a.i16(0x04)
    a.w16(0x2546); a.i16(0x10C)
    a.w16(0x2540); a.i16(0x118)
    a.w16(0x2541); a.i16(0x11C)
    a.w16(0x2542); a.i16(0x120)
    a.w16(0x2543); a.i16(0x124)
    a.w16(0x2545); a.i16(0x130)
    a.bsr("map_rgbft")
    a.w16(0x2541); a.i16(0x134)
    a.w16(0x257C); a.w32(3); a.i16(0x138)     # BLT_CMD = InvertRect
    a.w16(0x4CDF); a.w16(0x04FC)
    a.w16(0x4E75)

    # BlitRect(A0=bi, A1=ri, D0=sx, D1=sy, D2=dx, D3=dy, D4=w, D5=h, D6=mask, D7=RGBFT)
    a.label("fn_blit_rect")
    a.w16(0x48E7); a.w16(0x3F20)
    a.w16(0x2468); a.i16(0x00)     # A2 = RegisterBase
    a.w16(0x2540); a.i16(0x110)    # SRC_X
    a.w16(0x2541); a.i16(0x114)    # SRC_Y
    a.w16(0x2542); a.i16(0x118)    # DST_X
    a.w16(0x2543); a.i16(0x11C)    # DST_Y
    a.w16(0x2544); a.i16(0x120)    # WIDTH
    a.w16(0x2545); a.i16(0x124)    # HEIGHT
    a.w16(0x2546); a.i16(0x130)    # MASK
    a.w16(0x2011); a.w16(0x90A8); a.i16(0x04)  # D0 = ri->Memory - bi->MemoryBase
    a.w16(0x2540); a.i16(0x100)    # SRC_ADDR
    a.w16(0x2540); a.i16(0x104)    # DST_ADDR
    a.w16(0x7000); a.w16(0x3029); a.i16(0x04)
    a.w16(0x2540); a.i16(0x108)    # SRC_PITCH
    a.w16(0x2540); a.i16(0x10C)    # DST_PITCH
    a.bsr("map_rgbft")
    a.w16(0x2541); a.i16(0x134)    # BPP
    a.w16(0x257C); a.w32(0xCC); a.i16(0x13C)
    a.w16(0x257C); a.w32(2); a.i16(0x138)     # BLT_CMD = BlitRect
    a.w16(0x4CDF); a.w16(0x04FC)
    a.w16(0x4E75)

    # BlitRectNoMaskComplete(A0=bi, A1=srcRI, A2=dstRI, D0=sx, D1=sy, D2=dx, D3=dy, D4=w, D5=h, D6=opcode, D7=RGBFT)
    a.label("fn_blit_rect_nomask")
    a.w16(0x48E7); a.w16(0x3F30)   # MOVEM.L D2-D7/A2-A3, -(A7)
    a.w16(0x2668); a.i16(0x00)     # A3 = RegisterBase
    a.w16(0x2740); a.i16(0x110)    # SRC_X
    a.w16(0x2741); a.i16(0x114)    # SRC_Y
    a.w16(0x2742); a.i16(0x118)    # DST_X
    a.w16(0x2743); a.i16(0x11C)    # DST_Y
    a.w16(0x2744); a.i16(0x120)    # WIDTH
    a.w16(0x2745); a.i16(0x124)    # HEIGHT
    a.w16(0x277C); a.w32(0xFFFFFFFF); a.i16(0x130)  # MASK = -1
    a.w16(0x277C); a.w32(0xCC); a.i16(0x13C)        # ROP = SRCCOPY
    a.w16(0x2011); a.w16(0x90A8); a.i16(0x04)
    a.w16(0x2740); a.i16(0x100)    # SRC_ADDR
    a.w16(0x2012); a.w16(0x90A8); a.i16(0x04)
    a.w16(0x2740); a.i16(0x104)    # DST_ADDR
    a.w16(0x7000); a.w16(0x3029); a.i16(0x04)
    a.w16(0x2740); a.i16(0x108)    # SRC_PITCH
    a.w16(0x7000); a.w16(0x302A); a.i16(0x04)
    a.w16(0x2740); a.i16(0x10C)    # DST_PITCH
    a.bsr("map_rgbft")
    a.w16(0x2741); a.i16(0x134)    # BPP
    a.w16(0x277C); a.w32(2); a.i16(0x138)     # BLT_CMD = BlitRect
    a.w16(0x4CDF); a.w16(0x0CFC)
    a.w16(0x4E75)

    # BlitTemplate(A0=bi, A1=ri, A2=Template, D0=x, D1=y, D2=w, D3=h, D4=mask, D7=RGBFT)
    # Template: +0x00=Memory, +0x04=BytesPerRow(W), +0x06=XOffset(B), +0x07=DrawMode(B), +0x08=FgPen(L), +0x0C=BgPen(L)
    a.label("fn_blit_template")
    a.w16(0x48E7); a.w16(0x3F30)
    a.w16(0x2668); a.i16(0x00)     # A3 = RegisterBase
    a.w16(0x2740); a.i16(0x118)    # DST_X
    a.w16(0x2741); a.i16(0x11C)    # DST_Y
    a.w16(0x2742); a.i16(0x120)    # WIDTH
    a.w16(0x2743); a.i16(0x124)    # HEIGHT
    a.w16(0x2744); a.i16(0x130)    # MASK
    a.w16(0x2011); a.w16(0x90A8); a.i16(0x04)
    a.w16(0x2740); a.i16(0x104)    # DST_ADDR
    a.w16(0x7000); a.w16(0x3029); a.i16(0x04)
    a.w16(0x2740); a.i16(0x10C)    # DST_PITCH
    a.w16(0x276A); a.i16(0x00); a.i16(0x100)  # SRC_ADDR = Template->Memory (bus addr)
    a.w16(0x7000); a.w16(0x302A); a.i16(0x04)
    a.w16(0x2740); a.i16(0x108)    # SRC_PITCH = Template->BytesPerRow
    a.w16(0x7000); a.w16(0x102A); a.i16(0x06)
    a.w16(0x2740); a.i16(0x110)    # SRC_X = XOffset
    a.w16(0x277C); a.w32(0); a.i16(0x114)     # SRC_Y = 0
    a.w16(0x276A); a.i16(0x08); a.i16(0x128)  # FG_COLOR
    a.w16(0x276A); a.i16(0x0C); a.i16(0x12C)  # BG_COLOR
    # DrawMode: JAM1 (0) -> transparent (rop=1), JAM2 (1) -> opaque (rop=0)
    a.w16(0x102A); a.i16(0x07)
    a.w16(0x0200); a.w16(0x01)
    a.w16(0x4600); a.w16(0x0200); a.w16(0x01)  # NOT.B D0 ; ANDI.B #1, D0
    a.w16(0x0280); a.w32(0x01)
    a.w16(0x2740); a.i16(0x13C)    # ROP
    a.bsr("map_rgbft")
    a.w16(0x2741); a.i16(0x134)    # BPP
    a.w16(0x277C); a.w32(4); a.i16(0x138)     # BLT_CMD = BlitTemplate
    a.w16(0x4CDF); a.w16(0x0CFC)
    a.w16(0x4E75)

    # BlitPattern(A0=bi, A1=ri, A2=Pattern, D0=x, D1=y, D2=w, D3=h, D4=mask, D7=RGBFT)
    a.label("fn_blit_pattern")
    a.w16(0x48E7); a.w16(0x3F30)
    a.w16(0x2668); a.i16(0x00)
    a.w16(0x2740); a.i16(0x118)
    a.w16(0x2741); a.i16(0x11C)
    a.w16(0x2742); a.i16(0x120)
    a.w16(0x2743); a.i16(0x124)
    a.w16(0x2744); a.i16(0x130)
    a.w16(0x2011); a.w16(0x90A8); a.i16(0x04)
    a.w16(0x2740); a.i16(0x104)
    a.w16(0x7000); a.w16(0x3029); a.i16(0x04)
    a.w16(0x2740); a.i16(0x10C)
    a.w16(0x276A); a.i16(0x00); a.i16(0x100)  # Pattern->Memory
    a.w16(0x276A); a.i16(0x08); a.i16(0x128)  # FG
    a.w16(0x276A); a.i16(0x0C); a.i16(0x12C)  # BG
    a.w16(0x277C); a.w32(1); a.i16(0x13C)
    a.bsr("map_rgbft")
    a.w16(0x2741); a.i16(0x134)
    a.w16(0x277C); a.w32(5); a.i16(0x138)     # BLT_CMD = BlitPattern
    a.w16(0x4CDF); a.w16(0x0CFC)
    a.w16(0x4E75)

    # DrawLine(A0=bi, A1=ri, A2=Line, D0=mask, D7=RGBFT)
    # Line: +0x00=X(W), +0x02=Y(W), +0x04=Length(W), +0x06=dX(W), +0x08=dY(W), ...
    # Actually P96 struct Line: +0x00=X(W), +0x02=Y(W), +0x04=Length(W), +0x06=dX(W), +0x08=dY(W) -> end = (X+dX, Y+dY)?
    # Better: +0x00=X, +0x02=Y, +0x06=dX, +0x08=dY, +0x0E=FgPen(L), +0x16=LinePtrn(W)
    a.label("fn_draw_line")
    a.w16(0x48E7); a.w16(0x3F30)
    a.w16(0x2668); a.i16(0x00)
    a.w16(0x2011); a.w16(0x90A8); a.i16(0x04)
    a.w16(0x2740); a.i16(0x104)    # DST_ADDR
    a.w16(0x7000); a.w16(0x3029); a.i16(0x04)
    a.w16(0x2740); a.i16(0x10C)    # DST_PITCH
    a.w16(0x302A); a.i16(0x00); a.w16(0x48C0)  # X -> EXT.L D0
    a.w16(0x2740); a.i16(0x110)    # SRC_X = X
    a.w16(0x322A); a.i16(0x06); a.w16(0x48C1)  # dX -> EXT.L D1
    a.w16(0xD081); a.w16(0x2740); a.i16(0x118) # DST_X = X + dX
    a.w16(0x302A); a.i16(0x02); a.w16(0x48C0)  # Y -> EXT.L D0
    a.w16(0x2740); a.i16(0x114)    # SRC_Y = Y
    a.w16(0x322A); a.i16(0x08); a.w16(0x48C1)  # dY -> EXT.L D1
    a.w16(0xD081); a.w16(0x2740); a.i16(0x11C) # DST_Y = Y + dY
    a.w16(0x276A); a.i16(0x0E); a.i16(0x128)   # FG_COLOR
    a.w16(0x7000); a.w16(0x302A); a.i16(0x16)
    a.w16(0x2740); a.i16(0x130)    # LinePtrn -> MASK
    a.w16(0x277C); a.w32(0xCC); a.i16(0x13C)
    a.bsr("map_rgbft")
    a.w16(0x2741); a.i16(0x134)
    a.w16(0x277C); a.w32(6); a.i16(0x138)     # BLT_CMD = DrawLine
    a.w16(0x4CDF); a.w16(0x0CFC)
    a.w16(0x4E75)

    a.label("end_tag")
    return a.to_hunk_exe()


if __name__ == "__main__":
    out_path = Path(__file__).resolve().parent / "AmiRTG.card"
    data = build_amirtg_card()
    out_path.write_bytes(data)
    print(f"Generated {out_path} ({len(data)} bytes)")
