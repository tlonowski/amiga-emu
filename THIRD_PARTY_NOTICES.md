# Third-Party Software & External Sources

**Ami the Emu** bundles or supports optional Amiga-side helper disk images (`.adf`) containing third-party open-source / freeware Amiga software distributed separately from the emulator core.

## Included in `PCMCIA_Net.adf` (`assets/adf/System/PCMCIA_Net.adf`)

### 1. `cnet.device` (v1.9)
- **Authors:** Bruce Abbott, Harry "Piru" Sintonen, Rolf Anders
- **Description:** SANA-II network driver for NE2000-compatible PCMCIA Ethernet cards on Amiga 600 / Amiga 1200 (includes `cnet.device` for 68020+, `cnet.device.000` for 68000, and `card_info`).
- **Source:** Aminet — `hard/drivr/cnetdevice.lha` (https://aminet.net/package/hard/drivr/cnetdevice)
- **License:** Freeware / Open Source (source code included in the original Aminet distribution).

### 2. `AmiTCP/IP` (v3.0b2)
- **Authors:** AmiTCP/IP Group (Helsinki University of Technology / NCSA)
- **Description:** TCP/IP protocol stack for AmigaOS (`AmiTCP`, `bsdsocket.library`, `ifconfig`, `route`, `arp`, `ping`, `telnet`, `ncftp`, and supporting libraries/config files).
- **Source:** Aminet — `comm/tcp/AmiTCP-bin-30b2.lha` (https://aminet.net/package/comm/tcp/AmiTCP-bin-30b2)
- **License:** GNU General Public License v2 (GPLv2).

### 3. `LhA` (68k Amiga archiver)
- **Authors:** Stefan Boberg, Sven Ottemann
- **Description:** Command-line `.lha` / `.lzh` archiver (`C:lha`) for extracting Aminet packages directly on AmigaOS.
- **Source:** Aminet — `util/arc/lha_68k.lha` (https://aminet.net/package/util/arc/lha_68k)
- **License:** Freeware.

## Core Emulator Hardware Reference & Adapted Components

### 4. Cirrus Logic CL-GD54xx SVGA / BitBLT Core (`core/src/chipset/picasso.cpp`)
- **Authors:** Fabrice Bellard & QEMU contributors
- **Description:** SVGA CRTC/Sequencer/DAC register model and 2D BitBLT engine adapted from QEMU `hw/display/cirrus_vga.c`.
- **Source:** QEMU (https://github.com/qemu/qemu/blob/master/hw/display/cirrus_vga.c)
- **License:** MIT License.

### 5. Village Tronic Picasso II / Picasso IV Zorro II/III Bridge (`core/src/chipset/picasso.cpp`)
- **Authors:** Toni Wilen, Amiberry & WinUAE contributors
- **Description:** Zorro II/III Autoconfig, Picasso II monitor relay switch / register mapping, and Picasso IV PCI bridge / FlickerFixer / VRAM aperture layout adapted from Amiberry/WinUAE `src/gfxboard.cpp`.
- **Source:** Amiberry (https://github.com/BlitterStudio/amiberry/blob/master/src/gfxboard.cpp)
- **License:** GNU General Public License v2 or later (GPLv2+).

### 6. `pl_mpeg` MPEG-1 Video & MP2 Audio Decoder (`core/include/third_party/pl_mpeg.h`)
- **Author:** Dominic Szablewski (PhobosLab)
- **Description:** Single-header dependency-free MPEG-1 Video and MPEG-1 Layer II Audio decoder used by the CD32 FMV (`CL450` + `L64111`) subsystem.
- **Source:** https://github.com/phoboslab/pl_mpeg
- **License:** MIT License.

### 7. `a2065.device` (v2.16a, included in `A2065_Net.adf`)
- **Authors:** Commodore Business Machines, modified by Steve Lemieux (1998)
- **Description:** SANA-II Ethernet driver for the Commodore A2065 Zorro II card on Amiga 4000.
- **Source:** Aminet — `driver/net/a2065v216a.lha` (https://aminet.net/package/driver/net/a2065v216a)
- **License:** Freeware / Open Source.
