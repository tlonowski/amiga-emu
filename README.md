# Ami the Emu

[![CI](https://github.com/tlonowski/amiga-emu/actions/workflows/ci.yml/badge.svg)](https://github.com/tlonowski/amiga-emu/actions/workflows/ci.yml)

**Version:** `1.5.5`

Native Amiga emulator for **macOS** (Apple Silicon & Intel) and **iOS** (via the companion `amiga-emu-ios` frontend) written in **C++20** (`AmigaCore`) and **Swift / AppKit / Metal** (`AmigaEmuApp`), licensed under the **GNU General Public License v3.0 (GPL-3.0)**.

## Download & Quick Start

**[⬇ Download the latest macOS release (DMG)](https://github.com/tlonowski/amiga-emu/releases/latest)** · [All releases](https://github.com/tlonowski/amiga-emu/releases) · [Report an issue](https://github.com/tlonowski/amiga-emu/issues/new)

**Requirements:** macOS 13.0 (Ventura) or later; Apple Silicon or Intel. The published macOS package is a Universal Binary. The iOS companion is a separate frontend; the DMG is for Mac only.

1. Download the DMG from Releases, open it and copy **AmigaEmu.app** to Applications.
2. Launch the emulator once to create `~/AmigaEmu/`. Supply your own legally obtained Kickstart ROMs in `~/AmigaEmu/Kickstart/`.
3. Choose an Amiga model and insert a compatible floppy image (`.adf`) or other supported media. See the [User Guide](#user-guide) for details.
4. If the application does not open or a game/demo behaves unexpectedly, include the macOS version, Mac architecture, emulator version and exact reproduction steps in a GitHub issue.

**Project family:** [MCX for macOS](https://github.com/tlonowski/mcx) (dual-panel file manager) · [MCX Amiga](https://github.com/tlonowski/mcx-amiga) ([download the standalone ADF](https://github.com/tlonowski/mcx-amiga/releases/latest/download/mcx_amiga.adf)).

---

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

---

## Supported Machines

| Machine | Chipset | CPU / FPU / MMU | Memory | Special Hardware |
| :--- | :--- | :--- | :--- | :--- |
| **Amiga 500** | OCS | Motorola 68000 (7.09 MHz) | 512 KB / 1 MB Chip + 512 KB Slow + 0–8 MB Z2 Fast | RTC (`$DC0000`), Action Replay Mk III |
| **Amiga 600** | ECS | Motorola 68000 (7.09 MHz) | 1 MB / 2 MB Chip (A601) + 0–8 MB Z2 Fast | Gayle IDE (`$DA2000`), PCMCIA NE2000 Ethernet |
| **Amiga 1200** | AGA | Motorola 68EC020 (14.18 MHz, 256 B I-Cache) | 2 MB Chip + 0–8 MB Z2 / 16–64 MB Z3 Fast | Gayle IDE, PCMCIA NE2000, Picasso II RTG |
| **Amiga 4000** | AGA | Motorola 68030 (25 MHz, I/D-Cache, MMU) + 68882 FPU | 2 MB Chip + 16 MB MB Fast + 0–128 MB Z3 Fast | Native IDE (`$DD2000`), A2065 Z2 Ethernet, Toccata 16-bit AHI, Picasso II / IV RTG |
| **Amiga CD32** | AGA | Motorola 68EC020 (14.18 MHz) | 2 MB Chip + 1 KB I2C NVRAM | **Akiko** (C2P, CD-ROM DMA, Audio CD + Q-subcode), 7-button CD32 pad, optional **CD32 FMV** (`CL450` + `L64111` MPEG-1/MP2 + genlock) |

---

## Features

- **Cycle-Interleaved CPU, Memory & Chipset**
  - Motorola **68000**, **68EC020**, and **68030 + 68882 FPU** (verified against SingleStepTests 68000 vectors)
  - 68020/030 **256 B Instruction Cache**, 68030 **256 B Data Cache** + Burst + hardware `/CIIN`, and **68030 MMU** (`TC`, `CRP`, `SRP`, `TT0`, `TT1`, `MMUSR`, `PMOVE`, `PTEST`, `PFLUSH`)
  - **MC68882 FPU** with `FSAVE`/`FRESTORE`, trig/exponential ops, and packed-decimal BCD
  - **Custom chips (Agnus / Denise / Lisa / Paula)**: Copper, cycle-stepped Blitter, DMA slot contention, hardware sprites (16/32/64-bit, attached 16-color, 35 ns `SH1:SH0`), Lores/Hires/SHRES, Interlace, Dual Playfield, `HAM-6` & `HAM-8`, `EHB`, `BRDRBLNK`, and mid-scanline Copper/CPU palette changes
  - **Audio**: 4-channel Paula DMA audio streamed via `AVFoundation` with Smart Stereo, optional synthesized floppy drive sound (panned right for A500/600/1200), **CDDA Audio CD**, **Toccata 16-bit AHI** (`AD1848`), and **CD32 FMV MP2** (`L64111`)

- **Amiga CD32 & Full Motion Video (FMV)**
  - **Akiko** (`$B80000`): Chip ID `$C0CACAFE`, Chunky-to-Planar (`C2P`), 1 KB I2C 24C08 NVRAM, CD-ROM DMA/ring buffer, Audio CD playback & live **Q-channel subcode (`0x06`)** for `CD_QCODEMSF`/`CD_QCODELSN`
  - **CD32 FMV Cartridge** (`amiga-crt-310-cd32-fmv.rom`, auto-loaded from `~/AmigaEmu/Kickstart/`): Zorro II AutoConfig (`0xD5` / `0x6A`), 512 KB local DRAM, **C-Cube CL450** MPEG-1 Video + **LSI L64111** MP2 Audio decoded via `pl_mpeg` with hardware **genlock** overlay onto AGA
  - **7-Button CD32 Pad**: Serial shift protocol over `POTGO`/`POTGOR`/`CIA-A` with keyboard, USB/Bluetooth gamepad (`GCController` / `IOHIDManager`), and visual **CD32 Pad legend** in the left sidebar

- **Expansions, Networking, MIDI & Printing**
  - **RTG Graphics (`Picasso II` & `Picasso IV`)**: Cirrus Logic `CL-GD5428` / `CL-GD5446` with 2D BitBLT acceleration, hardware cursor, VBlank `INT2`, and auto-loaded Picasso IV Flash ROM
  - **Networking (SLIRP NAT, no root required)**:
    - **PCMCIA NE2000** for A600/A1200 (helper floppy `PCMCIA_Net.adf` with `cnet.device` + AmiTCP)
    - **Commodore A2065 Zorro II Ethernet** for A4000 (helper floppy `A2065_Net.adf` with `a2065.device` + AmiTCP)
  - **CD-ROM & Optical Media**: ATAPI/MMC-2 CD-ROM (`.iso`, `.cue`+`.bin` with CDDA) and direct physical USB CD/DVD drive pass-through (`/dev/rdisk*`)
  - **SD Cards (macOS)**: External physical SD card detection, Amiga formatting (`RDB + FFS` bootable HD or `880 KB OFS/FFS` floppy), and direct booting (`/dev/rdisk*`)
  - **WHDLoad & Shared Folders**: Direct `.lha` WHDLoad game booting and live macOS folder mounting (`MAC0:`, `WHD0:`, `CD0:`)
  - **MIDI (`CoreMIDI`)**: Amiga serial UART (`31,250 bps`) bridged to macOS CoreMIDI virtual ports
  - **Amiga-to-macOS Printing (`Ctrl+P`)**: Captures `PRT:` / `PAR:` / `SER:` with ANSI & Epson `ESC/P` formatting to the native macOS Print dialog / PDF / AirPrint

- **Action Replay Mk III Freezer, SLOMO & Media Capture**
  - **`.arf` Snapshots (`Ctrl+S` / Snowflake button)**: Freezes full machine state (CPU, RAM, CIA, Custom, Floppies, and CD32/Akiko v2 state) into `~/AmigaEmu/Floppies/Saves/`
  - **Action Replay `SLOMO` (`Ctrl+G`)**: Smooth 10%–85% PAL speed potentiometer & toggle switch
  - **Memory Trainer (`Ctrl+E` / `MEM`)**: Live `680x0` registers, Hex/ASCII viewer/editor (`POKE`), and `TS`/`T` value scanner
  - **Drag & Drop + Capture**: Drag `.adf`/`.ipf`/`.dms`/`.scp`/`.lha`/`.arf`/`.iso`/`.cue` straight onto the emulator window; one-click **PNG screenshots** and **MP4 video recording** (video + Paula audio)

---

## User Guide

### 1. First Launch & Folder Structure
On first launch, Ami the Emu creates `~/AmigaEmu/` in your home directory:

| Folder | Purpose |
| :--- | :--- |
| `~/AmigaEmu/Kickstart/` | Kickstart ROMs (`1.2`–`3.1`, `3.X`), CD32 Extended ROM (`amiga-os-310-cd32-ext.rom`), `amiga-crt-310-cd32-fmv.rom`, `picasso-iv.rom`, and `rom.key` (for Amiga Forever encrypted ROMs) |
| `~/AmigaEmu/Floppies/` | Floppy images (`.adf`, `.adz`, `.dms`, `.ipf`, `.scp`), WHDLoad `.lha` archives (`WHDLoad/`), optical images (`CD/`), and `.arf` snapshots (`Saves/`) |
| `~/AmigaEmu/Hard Drives/` | `.hdf` hard disk images and `InstalledOS/` |
| `~/AmigaEmu/Shared/` | Shared macOS folder mounted inside AmigaOS as `MAC0:` |
| `~/AmigaEmu/Captures/` | Saved `.png` screenshots and `.mp4` recordings |

> **Tip:** Kickstart ROMs can have any filename — the built-in `KickstartScanner` detects the Amiga model and revision automatically by content (including `AMIROMTYPE1` encrypted ROMs when `rom.key` is in the same folder).

### 2. Left Sidebar (Machines & Tools)
- **Machine Selector:** Switch between **Amiga 500**, **Amiga 600**, **Amiga 1200**, **Amiga 4000**, and **Amiga CD32**.
- **Tool Bar (from left to right):**
  1. **Reset** (`Ctrl+R`) — cold/warm Amiga reset
  2. **Freeze** (`Ctrl+S`) — save `.arf` snapshot to `Saves/`
  3. **Warp 12x** (`Ctrl+T`) — fast-forward loading
  4. **Joystick Mode** (`Ctrl+J` or tap `Control`) — toggle keyboard joystick/gamepad mode (`[JOY]`)
  5. **Smart Stereo** — musical stereo separation + SFX processor
  6. **Floppy Drive Sound** (`Ctrl+Shift+D`) — synthesized drive step/motor audio
  7. **Network Card** — attach/detach PCMCIA NE2000 (A600/A1200) or A2065 (A4000)
  8. **Print** (`Ctrl+P`) — print captured `PRT:`/`PAR:`/`SER:` output
  9. **Fullscreen** (`Ctrl+F`) — borderless fullscreen
- **Action Replay SLOMO & MEM:** Toggle `SLOMO` (`Ctrl+G`), adjust speed with the rotary dial, or open the Memory Trainer (`MEM` / `Ctrl+E`).
- **CD32 Pad Legend:** When **Amiga CD32** is active, a visual diagram of the 7-button CD32 controller appears directly below the tool bar with keyboard hints.

### 3. Right Browser (Floppies, WHDLoad, CD & Saves)
- **Double-click** any `.adf`/`.adz`/`.dms`/`.ipf`/`.scp` to insert into `DF0:` (or click **Bootuj** to insert and reset).
- **Multi-disk folders:** Select a folder containing 1–4 disk images and click **Włóż** to mount them across `DF0:`–`DF3:` at once.
- **WHDLoad `.lha`:** Double-click any `.lha` archive in `WHDLoad/` to launch automatically.
- **CD-ROM / CD32 (`.iso` / `.cue` / USB):** Use the CD controls at the bottom-right to mount `.iso`/`.cue` images or physical USB CD/DVD drives (`/dev/rdisk*`), and watch the dedicated **CD LED** on the top toolbar.
- **`.arf` Snapshots:** Double-click any `.arf` in `Saves/` to restore the exact machine model, RAM, and mounted disks/CD.

### 4. Keyboard, Mouse & Gamepad Controls

#### General & Window Shortcuts
| Shortcut | Action |
| :--- | :--- |
| `Control` (tap) | Toggle `[JOY]` Keyboard Joystick / CD32 Pad mode |
| `Ctrl+R` | Reset Amiga |
| `Ctrl+S` | Freeze & save `.arf` snapshot |
| `Ctrl+T` | Toggle Warp 12x |
| `Ctrl+G` | Toggle Action Replay SLOMO |
| `Ctrl+E` | Open Action Replay Freeze Monitor & Trainer |
| `Ctrl+F` | Toggle Fullscreen |
| `Ctrl+Shift+F` | Toggle 4:3 Aspect vs Widescreen Stretch |
| `Ctrl+Shift+C` | Toggle CRT Scanlines |
| `Ctrl+Shift+D` | Toggle Floppy Drive Sound |
| `Ctrl+P` | Print `PRT:` / `PAR:` / `SER:` buffer |
| `Command` (Left/Right) | Amiga Left `A` / Right `A` keys |

#### Touchpad / Mouse Right-Click
- **Physical right-click / two-finger tap** on trackpad, or **Option+Click** / **Middle-Click** maps to the Amiga Right Mouse Button (`RMB`).

#### Keyboard Joystick (`[JOY]` Active)
- **Arrow Keys:** Up / Down / Left / Right
- **Space** or **Left/Right Shift:** Fire 1
- **Left/Right Option:** Fire 2

#### Amiga CD32 7-Button Pad (`[JOY]` Active on CD32)
| Keyboard Key | CD32 Pad Button |
| :--- | :--- |
| **Arrow Keys** | D-Pad (Up / Down / Left / Right) |
| **S** | **Green** |
| **Z** | **Yellow** |
| **X** (or **Space** / **Shift**) | **Red** (Fire 1) |
| **C** (or **Option**) | **Blue** (Fire 2) |
| **A** | **L1 (Rewind)** |
| **D** | **R1 (Forward)** |
| **Return / Enter** | **Play / Pause** |

*(Physical USB/Bluetooth controllers — Xbox, PlayStation DualShock/DualSense, Switch Pro, MFi — are also mapped automatically to Port 1/Port 2 and all 7 CD32 pad buttons.)*

### 5. Networking Setup (A600 / A1200 / A4000)
1. Enable the **Network Card** icon (globe) in the left sidebar.
2. **A600 / A1200 (PCMCIA NE2000):** Insert `Floppies/System/PCMCIA_Net.adf` into `DF0:` and run `PCMCIA_Net:StartNet` (or `PCMCIA_Net:Install_HD` to install `cnet.device` + AmiTCP to `SYS:`).
3. **A4000 (Commodore A2065 Zorro II):** Insert `Floppies/System/A2065_Net.adf` into `DF0:` and run `A2065_Net:StartNet` (or `A2065_Net:Install_HD` to install `a2065.device` + AmiTCP to `SYS:`).
4. Both configurations connect via built-in **SLIRP NAT** (`10.0.2.15`, gateway `10.0.2.2`) directly to your macOS network without requiring root privileges.

---

## Building & Testing

### Requirements
- macOS 13.0+
- Xcode Command Line Tools (`clang++`, `swift`)

### Run C++ & Swift Tests
```sh
make -j8 test
swift test
```

### Build `.app` Bundle
```sh
make app
open build/AmigaEmu.app
```

---

## Project Structure

- `core/` — C++20 emulation core (`m68k`, `custom`, `cia`, `floppy`, `atapi_cdrom`, `akiko`, `cd32_fmv`, `hard_drive`, `picasso`, `a2065`, `pcmcia_ne2000`, `slirp_net`, `toccata`, `amiga_bus`, `rom_loader`) and C API (`amiga_c_api.h`)
- `macos/Sources/` & `macos/Input/` — Native macOS AppKit & Metal frontend (`MetalView`, `Shaders.metal`, `Cd32PadLegendView`, `JoystickInputMapper`, `MediaRecorder`, `MidiBridge`, `MonokaiTheme`, `L10n`)
- `tests/` — C++ CPU/chipset tests (`test_m68k`, `test_amiga_boot`) and Swift input/integration tests (`tests/swift/`)
- `tools/` — `build_app.sh` app bundler and `kickstart_probe` diagnostic tool

---

## Versioning

Version numbers follow the `1.<machines>.<fixes>` convention (stored in [`VERSION`](VERSION)):
- **`1`** — major release line
- **`<machines>`** — number of supported Amiga machine profiles (**5**: Amiga 500, Amiga 600, Amiga 1200, Amiga 4000, Amiga CD32)
- **`<fixes>`** — feature refinements, compatibility improvements, and bugfix releases

---

## Author & License

Created by **Tomasz Lonowski**.

This program is free software: you can redistribute it and/or modify it under the terms of the **GNU General Public License** as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version. See [LICENSE](LICENSE) for details.

## Acknowledgements & Third-Party Software

- **Picasso II / Picasso IV Zorro II/III Bridge** (`core/src/chipset/picasso.cpp`): adapted from [Amiberry / WinUAE `src/gfxboard.cpp`](https://github.com/BlitterStudio/amiberry/blob/master/src/gfxboard.cpp) (GPLv2+).
- **Cirrus Logic CL-GD5428 / CL-GD5446 SVGA & 2D BitBLT** (`core/src/chipset/picasso.cpp`): adapted from [QEMU `hw/display/cirrus_vga.c`](https://github.com/qemu/qemu/blob/master/hw/display/cirrus_vga.c) (MIT License).
- **MPEG-1 Video & MP2 Audio Decoder** (`core/include/third_party/pl_mpeg.h`): [pl_mpeg](https://github.com/phoboslab/pl_mpeg) by Dominic Szablewski (MIT License).
- Optional helper floppy images (`PCMCIA_Net.adf` & `A2065_Net.adf`) include `cnet.device` 1.9, `a2065.device` 2.16a, `AmiTCP/IP` 3.0b2 (GPLv2), and `LhA` 68k.

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for full details and source links.
