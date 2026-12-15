# Ami the Emu

[![CI](https://github.com/tlonowski/amiga-emu/actions/workflows/ci.yml/badge.svg)](https://github.com/tlonowski/amiga-emu/actions/workflows/ci.yml)

**Version:** `1.4.42`

Native Amiga emulator for macOS (Apple Silicon & Intel) written in **C++20** (`AmigaCore`) and **Swift / AppKit / Metal** (`AmigaEmuApp`), licensed under the **GNU General Public License v3.0 (GPL-3.0)**.

## Screenshots

| **Ami the Emu — macOS UI (Amiga 1200 / *Alfred Chicken*)** | **Ami the Emu — macOS UI (Amiga 500 / *Lotus III*)** |
| :---: | :---: |
| ![Ami the Emu UI - Alfred Chicken](docs/screenshots/ami-the-emu-ui-alfred.png) | ![Ami the Emu UI - Lotus III](docs/screenshots/ami-the-emu-ui-lotus3.png) |

### OCS / ECS, AGA & `.scp` Flux Showcase

| **Spaceballs — *State of the Art* (OCS, 1992)** | **Spaceballs — *State of the Art* (Blitter Polygon)** | **Phenomena — *Enigma* (OCS, 1991)** |
| :---: | :---: | :---: |
| ![State of the Art 1](docs/screenshots/demo-state-of-the-art-1.png) | ![State of the Art 2](docs/screenshots/demo-state-of-the-art-2.png) | ![Phenomena Enigma](docs/screenshots/demo-phenomena-enigma.png) |
| ***Lotus III* (OCS Gameplay)** | ***Lotus III* (Next Race)** | ***Alfred Chicken* (ECS / OCS)** |
| ![Lotus III Race](docs/screenshots/game-lotus-3-race.png) | ![Lotus III](docs/screenshots/game-lotus-3.png) | ![Alfred Chicken](docs/screenshots/game-alfred-chicken.png) |
| ***Cannon Fodder* (`.scp` Copylock)** | ***SysInfo v4.4* (Amiga 500 — OCS)** | ***SysInfo v4.4* (Amiga 1200 — AGA)** |
| ![Cannon Fodder SCP Title](docs/screenshots/game-cannon-fodder-title-scp.png) | ![SysInfo OCS](docs/screenshots/tool-sysinfo-44.png) | ![SysInfo AGA](docs/screenshots/aga-sysinfo-a1200.png) |

## Features

- **CPU & Memory**
  - Motorola **68000** (Amiga 500 / 600), **68EC020** (Amiga 1200), and **68030 + 68882 FPU** (Amiga 4000)
  - **68020/68030 Instruction Cache** (256 B I-Cache + IBE burst), **68030 Data Cache** (256 B D-Cache + DBE burst + hardware `/CIIN`), and **68030 MMU** (`TC`, `CRP`, `SRP`, `TT0`, `TT1`, `MMUSR`, `PMOVE`, `PTEST`, `PFLUSH`)
  - **MC68882 FPU** with `FSAVE`/`FRESTORE` state frames, trig/exponential ops, and packed-decimal BCD
  - Configurable Chip RAM: **512 KB / 1 MB** (A500 rev 5/6a), **1 MB / 2 MB** (A600 / A601), **2 MB** (A1200 / A4000), Slow RAM (A500), 24-bit AutoConfig Fast RAM (0 / 2 / 4 / 8 MB), and **32-bit Zorro III Fast RAM** (0 / 16 / 64 / 128 MB)
  - Kickstart ROM loader (1.2, 1.3, 2.04, 2.05, 3.0, 3.1, 3.X) with automatic OVL boot mapping and `*-ext.rom` Extended ROM support (`$E00000`)
  - **RTG Graphics (`Picasso II` & `Picasso IV`)**: hardware-level Village Tronic **Picasso II** (`CL-GD5428`, 2 MB Zorro II for A1200/A4000) and **Picasso IV** (`CL-GD5446`, 4 MB Zorro III 32 MB board for A4000) with Cirrus 2D BitBLT acceleration, hardware cursor, VBlank `INT2`, and automatic **Picasso IV Flash ROM** loading (`picasso-iv.rom`, `picasso_iv_flash.rom`, or `villagetronic-picasso-iv-*.rom` in `~/AmigaEmu/Kickstart/`)

- **Chipset (OCS / ECS / AGA)**
  - **Custom chips (Agnus / Denise / Lisa / Paula)**: Copper, **cycle-stepped Blitter** (desc, fill, line mode), full DMA slot contention, hardware sprites (16/32/64-bit, attached 16-color, `BPLCON2` priority, `BPLCON4` sprite banks, 35 ns `SH1:SH0` positioning)
  - **ECS & AGA identification**: `Super Agnus 8375` / `Super Denise 8373` (A600) and `Alice` / `Lisa` (A1200 / A4000), plus A4000 motherboard registers (`Fat Gary`, `Ramsey rev 7`, `Super Buster rev 11`)
  - **Video modes**: Lores, Hires, Super-Hires (`SHRES` with 35 ns `PFxH0` scroll and 2× sprite supersampling), Interlace (`LACE`), Dual Playfield (OCS/ECS/AGA), `HAM-6` & `HAM-8`, `EHB`, `BRDRBLNK`, 64-bit AGA bitplane fetch (`FMODE`), and mid-scanline Copper & CPU palette/background updates
  - **Audio**: 4-channel Paula DMA audio streamed via `AVFoundation` with optional synthesized floppy drive step/motor sound
  - **Storage, RTC & I/O**: `DF0:`–`DF3:` hot-detectable floppy drives (`.adf`, `.adz`, `.dms`, and SuperCard Pro `.scp` flux images), RDB/OFS/FFS/SFS & Dynamic VHD hard drives (`.hdf`) via AutoConfig HD and native **Gayle / A4000 IDE** (`$DA2000` / `$DD2000`), **macOS Shared Folder** mounted in AmigaDOS as `MAC0:`, RTC (`$DC0000` MSM6242B / RP5C01), parallel Centronics & serial UART ports, CIA-A/CIA-B timers, mouse, full Amiga keyboard capture (`Command` = Left/Right `"A"` Amiga keys, `Option` = Left/Right `"Alt"`), and dual-port USB/Bluetooth `GCController` / `IOHIDManager` joysticks & gamepads (Port 1 + Port 2 with 2nd Fire button)

- **Action Replay Mk III Freezer, SLOMO & Memory Trainer (A500 / A600 / A1200 / A4000)**
  - **`.arf` (*Action Replay Freeze*) snapshots (`Ctrl+S` / snowflake button)**: one-click full machine & memory state freeze saved directly to `~/AmigaEmu/adf/Saves/`; double-clicking any `.arf` file in the right browser automatically restores the Amiga model, RAM configuration, CPU/CIA/Custom registers, and re-mounts all `DF0:`–`DF3:` floppies
  - **Action Replay Mk III `SLOMO` panel (`Ctrl+G`)**: rotary potentiometer knob (`−`/`+`, 10%–85% PAL speed), chrome toggle switch (`ON`), and red `ACTIVE` LED below the left-panel tool buttons
  - **Action Replay Mk III Freeze Monitor & Memory Trainer (`Ctrl+E` / `MEM`)**: live machine freeze, `680x0` register inspection, Hex/ASCII memory viewer & `POKE` editor (`Chip RAM`, `Slow RAM`, `Fast RAM`, `A4000 MB Fast RAM`), and `TS`/`T` value trainer for finding lives/ammo/energy in games

- **Native macOS UI**
  - **Metal** hardware-accelerated rendering with Sharp Bilinear filtering, optional **CRT scanlines** filter (`Ctrl+Shift+C`), 4:3 aspect-ratio preservation, borderless fullscreen (`Ctrl+F`), and optional widescreen stretch (`Ctrl+Shift+F`)
  - Built-in machine profiles: **Amiga 500**, **Amiga 600**, **Amiga 1200**, and **Amiga 4000**
  - Authentic A1200-style `POWER` / `F. DISK` / `H. DISK` LED bar and per-drive activity indicators
  - Folder-tree `.adf` / `.adz` / `.dms` / `.scp` / `.arf` browser with automatic multi-disk mounting (`DF0:`–`DF3:` for folders with 1–4 floppy images)
  - **Amiga-to-macOS printing** (`Ctrl+P` or auto-print from `PRT:` / `PAR:` / `SER:` with ANSI & Epson `ESC/P` formatting to native macOS Print dialog / PDF / AirPrint)
  - Monokai dark theme and **English / Polish** UI localization

## Building & Running

### Requirements
- macOS 13.0+
- Xcode Command Line Tools (`clang++`, `swift`)

### Run unit tests
```sh
make test
```

### Build `.app` bundle
```sh
make app
open build/AmigaEmu.app
```

On first launch, AmigaEmu automatically creates the directory structure in your home folder (`~/AmigaEmu/Kickstart`, `~/AmigaEmu/adf`, and `~/AmigaEmu/Hard Drives`), or you can select ROMs, `.adf`, and `.hdf` files directly in the UI. For **Picasso IV** on Amiga 4000, place the 128 KB Flash ROM (`picasso-iv.rom` or `picasso_iv_flash.rom`) in `~/AmigaEmu/Kickstart/` (it is loaded automatically when `Picasso IV` is selected).

> **Compatibility Tip:** Early OCS floppy games (1987–1991, such as *Arkanoid II*) often rely on Kickstart 1.3 internals and may show a *Software Failure* alert on Amiga 1200 (KS 3.1). Switch the machine profile to **Amiga 500 (Kickstart 1.3)** for those titles.

## Project Structure

- `core/` — C++20 emulation core (`m68k`, `custom`, `cia`, `floppy`, `hard_drive`, `picasso`, `amiga_bus`, `rom_loader`) and C API (`amiga_c_api.h`)
- `macos/Sources/` — Native macOS AppKit & Metal frontend (`MetalView`, `Shaders.metal`, `AppIcon`, `MonokaiTheme`, `L10n`, sidebar & disk browser)
- `tests/` — CPU (`test_m68k`) and Amiga boot/chipset (`test_amiga_boot`) tests
- `tools/` — `build_app.sh` app bundler and `kickstart_probe` diagnostic tool

## Versioning

Version numbers follow the `1.<machines>.<fixes>` convention (stored in [`VERSION`](VERSION)):
- **`1`** — major release line

## Acknowledgements & References

- **Picasso II / Picasso IV Zorro II/III Bridge & Memory Map** (`core/src/chipset/picasso.cpp`): adapted from [Amiberry / WinUAE `src/gfxboard.cpp`](https://github.com/BlitterStudio/amiberry/blob/master/src/gfxboard.cpp) (GPLv2+).
- **Cirrus Logic CL-GD5428 / CL-GD5446 SVGA & 2D BitBLT Engine** (`core/src/chipset/picasso.cpp`): adapted from [QEMU `hw/display/cirrus_vga.c`](https://github.com/qemu/qemu/blob/master/hw/display/cirrus_vga.c) (MIT License).
- Full third-party notices and licenses are listed in [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
- **`<machines>`** — number of supported Amiga machine profiles (currently **4**: Amiga 500, Amiga 600, Amiga 1200, Amiga 4000)
- **`<fixes>`** — code fixes, compatibility improvements, and bugfix releases

## Author & License

Created by **Tomasz Lonowski**.

This program is free software: you can redistribute it and/or modify it under the terms of the **GNU General Public License** as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version. See [LICENSE](LICENSE) for details.

## External / Third-Party Software

Optional helper floppy images in `assets/adf/` (bundled into `AmigaEmu.app` and the macOS `.dmg`) include third-party open-source / freeware Amiga software:
- **cnet.device 1.9** (Bruce Abbott, Harry "Piru" Sintonen, Rolf Anders) — Aminet `hard/drivr/cnetdevice.lha`
- **AmiTCP/IP 3.0b2** (AmiTCP/IP Group) — Aminet `comm/tcp/AmiTCP-bin-30b2.lha` (GNU GPL v2)
- **LhA (68k)** (Stefan Boberg, Sven Ottemann) — Aminet `util/arc/lha_68k.lha`

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for full details and source links.
