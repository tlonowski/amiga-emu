# Ami the Emu — Lista różnic zgodności sprzętowej (`todo_comp.md`)

Audyt różnic, uproszczeń i braków sprzętowych pomiędzy kodem w `core/` a oryginalnym sprzętem Commodore Amiga (stan na v1.5.2).

---

## 1. Wspólne / Przekrojowe (CPU, Chipset, CIA, Stacje dyskietek, Szyna)

### Chipset & Wideo (`core/src/chipset/custom.cpp`, `core/include/amiga/custom.hpp`)
- [x] **Stały tryb PAL (brak NTSC i zmiennej liczby linii):** dodano przełączanie liczby linii 312/313 dla trybu przeplatanego `LACE` (`lof_`) oraz obsługę trybu NTSC (262/263 linii + bit NTSC w `VPOSR`) przez `BEAMCON0` (`$1DC` bit 5); `FB_HEIGHT` (`568`) pozostaje stałe z wygaszaniem dolnych linii w NTSC.
- [x] **Rendering i Copper na poziomie pełnej linii (454 cykli CPU):** w zakresie praktycznym zrealizowane — w trakcie linii buforowane są `COLOR00..31` (`color_events_`), `BPLCON1` (`bplcon1_events_`), `BPLCON2` (`bplcon2_events_`), `BPLCON4` (`bplcon4_events_`) oraz poziome multipleksowanie sprite'ów (`SPRxPOS`/`SPRxDATA`/`SPRxDATB`). Zmiany mid-line dla `BPLCON0`/`BPLxMOD`/`DIW`/`DDF`/`DMACON` pominięte dla zachowania wydajności.
- [x] **Programowalne tryby wideo ECS/AGA:** `BEAMCON0` (`$1DC` bit 5 PAL/NTSC) działa; tryby VGA `Devs:Monitors` (`HTOTAL`/`VTOTAL` — Productivity, Super72, DblPAL) pominięte jako zbędne przy wbudowanym deinterlacerze i karcie `Picasso II/IV` RTG.
- [x] **Kontencja magistrali i Bitplane DMA:** `cpu_chip_wait_cycles()` modeluje sloty Refresh/Disk/Audio/Sprite/Bitplane/Copper/Blitter (`BLTPRI`), a wczesny `DDFSTRT` (`< $38`) blokuje kolidujące sloty DMA sprite'ów (`$14 + s*4`).
- [x] **Blitter:** tryb linii (`blt_line_mode_`) pracuje ze sprzętowym taktowaniem `8` cykli CPU (`4 CCK`), `BLTPRI` jest modelowane w `cpu_chip_wait_cycles()`, a `flush_blitter()` przy zapisie `$040..$074` chroni gry/dema pomijające `WaitBlit()`.
- [x] **Audio (Paula):** przy wyłączonym Smart Stereo (`!smart_stereo_enabled_`) kanały `0+3` / `1+2` są czysto rozdzielone L/R (bez sztucznego crossfeedu), `AUDxPER` ma sprzętowy limit `124` CCK w OCS (`60` CCK w ECS/AGA), a ręczny zapis do `AUDxDAT` bez DMA generuje przerwanie `AUDx`.
- [x] **Potencjometry (`POT0DAT` `$012`, `POT1DAT` `$014`):** zaimplementowano liczniki X/Y resetowane przez `POTGO` `START` i reagujące na PPM / Fire 2; delta myszy (`mouse_x_`, `mouse_y_`) nadal aplikowana jest raz na ramkę.

### Układy CIA 8520 (`core/src/chipset/cia.cpp`)
- [x] **Szeregowy rejestr przesuwny (`SDR`, `reg 0xC`):** w trybie wyjściowym (`CRA` bit 6 = 1) zapis do `SDR` taktuje wyjście 16 przepełnieniami Timera A (8 bitów) z buforowaniem kolejnego bajtu i generuje przerwanie `SP` (`ICR` bit 3); wejście klawiatury działa przez `send_serial_byte()`.
- [x] **Timery A/B (`CRA`/`CRB`):** zaimplementowano wyjścia timerów na piny `PB6`/`PB7` (`PBON` + tryb impulsu/przełączania `OUTMODE`), zliczanie impulsów z pinu `CNT` (`pulse_cnt()` dla `CRA` bit 5 i `CRB` bity 6:5) oraz 1-cyklowe opóźnienie potokowe przy przeładowaniu działającego timera (`FORCE LOAD`).
- [x] **Port równoległy (`/ACK`):** celowe zachowanie wirtualnej drukarki Centronics dla funkcji drukowania na macOS (`Ctrl+P`) — `CIA-A` odpowiada impulsem `FLAG` (`/ACK`) po 4 cyklach E-clock, aby `parallel.device` nie wisiało.

### Stacje dyskietek i formaty (`core/src/chipset/floppy.cpp`, `core/src/chipset/floppy_formats.cpp`)
- [x] **Współdzielony obrót tylko dla `active_floppy()`:** wszystkie włączone napędy (`DF0:`–`DF3:`) z uruchomionym silnikiem obracają teraz swoje ścieżki MFM niezależnie w tle (`advance_background_rotation()`).
- [x] **Timing napędu:** `MOTOR_SPINUP_CYCLES` ustawiono na realistyczne ~400 ms (`2837516` cykli), a w trakcie ruchu głowicy (`is_step_settling()`) odczyt MFM zwraca zakłócone dane.
- [x] **Zapis na dyskietki:** `finish_write_track()` weryfikuje sprzętowe sumy kontrolne nagłówka i danych MFM AmigaDOS przed zapisem sektora `.adf` (archiwalne `.scp` pozostają tylko do odczytu).
- [x] **Dekoder `.ipf` (`decode_ipf`):** weak/fuzzy bits (`ctype == 5u`) generują pseudo-losowy wzorzec (xorshift32) zamiast stałego wzorca `0101`; gęstość bitowa (`byte_cycles`) jest nadal uśredniona na całą ścieżkę zamiast lokalnych zmian między blokami.

### Szyna pamięci i RTC (`core/src/memory/amiga_bus.cpp`)
- [x] **Brak open bus:** `AmigaBus::read8()`/`read16()` dla niezmapowanych adresów zwraca teraz ostatnią wartość z magistrali danych (`last_bus_data_`) zamiast stałego `0xFF`.
- [x] **RTC OKI MSM6242B (`read_rtc8`/`write_rtc8`):** zegar `$DC0000` zsynchronizowany z czasem hosta dla `A500–A4000` (trapdoor/płyta, zgodnie z `TODO.md`), a wyłączony dla `CD32` (`0xFF`).
- [x] **Obszar `$F00000-$F7FFFF`:** zwraca stub `RTS` (`0x4E75`) wyłącznie przy aktywnym `expansion_diag_supported()`.

---

## 2. Amiga 500 (OCS — 68000)

- [x] **Domyślna konfiguracja RAM (`core/src/memory/amiga_bus.cpp`, `core/src/machine.cpp`):** domyślnie A500 rev 6a + A501 (`1 MB Chip + 512 KB Slow`) z przełącznikiem na `512 KB Chip (bez Slow)` w lewym panelu UI.
- [x] **Lustra w przestrzeni `$C00000-$DFFFFF` (`core/src/memory/amiga_bus.cpp`):** lustra Custom Chips w `$C80000-$DEFFFF` są celowo utrzymane dla zgodności z detekcją pamięci w Kickstarcie 1.2.
- [x] **Zapisy bajtowe do Custom Chips (`core/src/memory/amiga_bus.cpp`):** `AmigaBus::write8()` w `$DF0000-$DFFFFF` (poza `POTGO`) duplikuje bajt `(val << 8) | val` zgodnie z zachowaniem 16-bitowej szyny 68000.
- [x] **Rejestry i maski ECS/AGA w trybie OCS (`core/src/chipset/custom.cpp`):** `write16()` ignoruje już zapisy do rejestrów ECS/AGA (`BLTCON0L`, `BLTSIZV`, `BLTSIZH`, `BPLCON3/4`, `CLXCON2`, `BEAMCON0`, `DIWHIGH`, `FMODE`) przy `!ecs_enabled_ && !aga_enabled_`, a wskaźniki DMA maskują bity przez `0x07u` przy 512 KB Chip RAM.
- [x] **HAM6 poza oknem DIW (`core/src/chipset/custom.cpp`):** w `render_scanline` piksele HAM6 między początkiem linii/DDF a `clip_x0` aktualizują rejestr `hold12` przed wejściem w okno wyświetlania.
- [x] **Szczegóły 68000 (`core/src/cpu/m68k.cpp`, `core/src/machine.cpp`):**
  - `MOVE from SR <mem>` (`0x40C0`) wykonuje *dummy read* przed zapisem; `STOP` (`0x4E72`) ma rozdzieloną flagę `stopped_` od `halted_`.
  - `raise_hardware_fault` ustawia bit `I/N` (`0x0008`) podczas obsługi wyjątku (`processing_exception_`), a `raise_exception()` sprawdza nieparzysty wektor `PC` na 68000.
  - Uwaga: pełny mikro-cyklowy prefetch dla `fetch32()`/`DIV`/`MUL`/`TAS` i 124-cyklowy impuls `RESET` pominięte dla zachowania obecnej wydajności (wszystkie wektory *SingleStepTests* 68000 przechodzą).

---

## 3. Amiga 600 (ECS — 68000 + Gayle)

- [x] **Błąd `BRDRBLNK` (`BPLCON3` bit 5) w trybie ECS/OCS (`core/src/chipset/custom.cpp`):** przy aktywnym `BRDRBLNK` w gałęzi `!aga_enabled_ && !shres` wnętrze okna `clip_x0..clip_x1` jest już wypełniane kolorem `COLOR00` (`colors_[0]`), a sama ramka pozostaje czarna (`0xFF000000`).
- [x] **ID Agnusa (`VPOSR` `$004`, `core/src/chipset/custom.cpp`):** przy `ecs_enabled_` zwraca `0x2000` (PAL) / `0x3000` (NTSC) — zgodne sprzętowo zarówno dla 1 MB 8372A/8375, jak i 2 MB 8375 ECS Super Agnus (rozmiar Chip RAM wykrywany jest przez `chip_ram_mask_` / aliasing).
- [x] **ECS Super Denise (`core/src/chipset/custom.cpp`):** dodano obsługę `BRDSPRT` (`BPLCON3` bit 1 — sprite'y w ramce przy wyłączonym `BRDRBLNK`, wraz z kolizjami), `KILLEHB` (`BPLCON2` bit 9), 4-kolorowego mapowania ECS SHRES oraz kontencji DMA dla SHRES; niepodłączone w A600 rejestry UHRES oraz genlock-only bity (`EXTBLKEN`, `ZDCLKEN`, `BRDNTRAN`) pominięto celowo.
- [x] **Szyna, Zorro II i PCMCIA (`core/src/memory/amiga_bus.cpp`):**
  - `zorro_slots_supported()` blokuje fizyczne karty Zorro II (`picasso_`, `toccata_`, `a2065_`) na A600 (oraz CD32), pozostawiając wirtualne napędy/foldery emulatora przez `expansion_diag_supported()`.
  - Fast RAM do 8 MB (odpowiednik kart CPU typu Furia/ACA620 lub PCMCIA SRAM do 4 MB; powyżej 4 MB celowo koliduje z PCMCIA `$600000–$9FFFFF`, jak na prawdziwej A600).
  - W PCMCIA działa karta sieciowa `PcmciaNe2000`; `gayle_cfg_` (`$DAB000`) przechowuje konfigurację bez blokowania inicjalizacji `card.resource` (brak emulacji kart pamięci SRAM/Flash pozostawiono jako niepotrzebny przy obecności Fast RAM i HDF).
- [x] **Gayle IDE (`core/src/chipset/gayle_ide.cpp`):** zaimplementowano pełny `SET MULTIPLE MODE` (`0xC6` dla 0–16 sektorów, słowa `47`/`59` w `IDENTIFY` oraz przerwania co blok w `READ/WRITE MULTIPLE`); synchroniczne PIO bez sztucznego opóźnienia `ATA_SR_BSY` oraz wirtualny CD-ROM ATAPI jako Slave zachowano celowo dla kompatybilności z `scsi.device` i wygody emulatora.

---

## 4. Amiga 1200 (AGA — 68EC020 + Alice/Lisa)

- [x] **Spójność I-Cache w `68EC020` (`core/src/cpu/m68k.cpp`):** usunięto niefabryczny bus snooping w `M68k::dcache_write` — zapisy CPU nie unieważniają już automatycznie `icache_`.
- [x] **Taktowanie `68EC020` i `on_bus_access` (`core/src/cpu/m68k.cpp`, `core/src/machine.cpp`, `core/src/memory/amiga_bus.cpp`):**
  - `scale_cpu_cycles` dzieli cykle przez `2` (dokładne 14.19 MHz vs 7.09 MHz dla A1200); `icache_read16` wywołuje `bus_.on_bus_access()` przy miss I-Cache i w trybie Freeze (`cacr_ & 0x0002u`).
  - `account_chip_wait` dla 32-bitowego dostępu na A1200 dodaje synchronizację z szyną 7 MHz (`+2` cykle dla Chip RAM, `+4` cykle dla 16-bitowych rejestrów Custom), a `cpu_chip_wait_cycles` skaluje kontencję DMA przez `fmode_div` (`1/2/4`). (Pełny pipeline 68020 w `M68k::step()` pominięto dla wydajności).
- [x] **Błąd `BPLCON4` (`$10C`) dla sprite'ów (`core/src/chipset/custom.cpp`):** w `spr_color_px` usunięto błędny offset `+ (s / 2u) * 4u` oraz dodano obsługę zdarzeń mid-line `bplcon4_events_` (`bplcon4_at(px_x)`) zarówno dla sprite'ów, jak i w trybie `SHRES`.
- [x] **Błędy w `HAM-8` i `PF2OF` (`core/src/chipset/custom.cpp`):**
  - W `HAM-8` przy `ctrl == 0` kolor `colors_aga_[val6 ^ bplam]` jest XOR-owany z `bplam` (`BPLCON4` bity 15:8).
  - Modyfikacja kanału w `HAM-8` zachowuje 2 najniższe bity poprzedniego piksela; dodano obsługę `HAM` dla `bpu == 7`.
  - W Dual Playfield przy `pf2of_bits == 0` używany jest offset `0`.
- [x] **Braki AGA (`core/src/chipset/custom.cpp`):**
  - `FMODE` (`$1FC`): wskaźniki `bplpt_` / `sprites_[s].pt` oraz modulo `bpl1mod_`/`bpl2mod_` są maskowane do granicy 4/8 bajtów (`bpl_align_mask` / `spr_align_mask`).
  - `SHRES` (35 ns): dodano obsługę `HAM` (HAM6/HAM8) i `DPF` w trybie `SHRES` (z zachowaniem stałego bufora wyjściowego `FB_WIDTH` 70 ns).
  - `CDANG` (`COPCON` `$02E`): na ECS/AGA odblokowuje pełny zakres rejestrów aż do `$0000`.
- [x] **Gayle & PCMCIA (`core/src/memory/amiga_bus.cpp`, `core/src/chipset/pcmcia_ne2000.cpp`):** dodano routing przerwań PCMCIA na `INT6` (`gayle_int6_active()` gdy bit 1 `gayle_intena_` ustawiony); w `PcmciaNe2000` dodano wykrywanie przepełnienia pierścienia `OVW` (`curr_` vs `bnry_`), filtrowanie `rcr_`/`mar_` (unicast/broadcast/multicast CRC32/promiscuous) oraz Page 3 i liczniki `CNTR0..CNTR2` (kolejność bajtów `read_io16`/`write_io16` celowo zachowana dla fizycznego okablowania PCMCIA Amigi).
- [ ] **Opcjonalny szybki tryb CPU (`68040` / JIT):** otwarte z `TODO.md` dla ciężkiego WB 3.9 i portów 3D.

---

## 5. Amiga 4000 (68030 + 68882 FPU + MMU + AGA + Zorro III)

- [x] **Przerwania IDE na A4000 (`core/src/memory/amiga_bus.cpp`):** `AmigaBus::gayle_irq_active()` obsługuje już `AmigaModel::A4000` (`gayle_ide_->attached() && gayle_ide_->irq_pending()`), generując sprzętowe `INT2`.
- [x] **Zegar CPU i szyna 32-bitowa (`core/src/machine.cpp`, `core/src/memory/amiga_bus.cpp`):**
  - `scale_cpu_cycles` skaluje cykle 68030 stosunkiem `100 / 352` (`25.0 MHz` względem `7.09379 MHz`).
  - `read32`/`write32` dla A4000 wykonują bezpośrednie transfery 32-bitowe dla `chip_ram_`, `mb_fast_ram_`, `fast_ram_` i `rom_`.
  - `mb_fast_ram_` (`$07000000`) przydziela pełne 16 MB płyty głównej.
- [x] **Rejestry płyty głównej (`core/src/memory/amiga_bus.cpp`):**
  - `Fat Gary` (`$DE0000-$DE1FFF`): ID zwraca `0x00`, a `maybe_trigger_gary_bus_error` ustawia bit timeoutu `0x80` w `gary_timeout_` (`$DE0002`) przed zgłoszeniem Bus Error.
  - `Ramsey` (`$DE0003`) i `Super Buster` (`$DE0006`, `$DE0018`, rev 11) przechowują stan rejestrów bez symulacji odświeżania DRAM/arbitrażu; `Zorro III AutoConfig` obsługuje `16/32/64/128 MB` w oknie `$40000000+` oraz `Picasso IV`.
- [x] **68030 Cache, CIIN i MMU (`core/src/cpu/m68k.cpp`, `core/src/memory/amiga_bus.cpp`):**
  - `icache_read16` respektuje sprzętowy sygnał `/CIIN` (`bus_.is_data_cacheable(addr)`), `dcache_read` wywołuje `bus_.on_bus_access()` przy missach (również w trybie Freeze i `DBE`), a `AmigaBus::is_data_cacheable()` wyłącza cache także dla `a2065_`, `toccata_`, `cd32_fmv_` oraz zakresu IDE/Gary `$DD0000-$DE1FFF`.
  - Uproszczenia zachowane świadomie dla wydajności/prostoty: organizacja cache 64×4B, brak ATC/TLB (bezpośredni walk MMU), uproszczona ramka Format `$A` i brak `PFLUSH`/`PLOAD`/`LIMIT`/deskryptorów pośrednich.
- [x] **FPU `68882` (`core/include/amiga/fpu80.hpp`, `core/src/cpu/m68k.cpp`):**
  - `Float80` rozróżnia `is_snan()` vs `is_qnan()`, `exec_fpu` aktualizuje `FPIAR` (`instr_pc_`) przy operacjach FPU oraz ustawia `SNAN`/`OPERR` w `EXC`/`AEXC` rejestru `FPSR`.
  - Zachowane uproszczenia: brak pułapek wektorów 48–54, `FATAN`/`FASIN`/`FACOS` i Packed-Decimal przez `double`, oraz standardowa ramka Idle `$1F380000` w `FSAVE`/`FRESTORE`.
- [x] **Karty rozszerzeń (`a2065.cpp`, `picasso.cpp`, `toccata.cpp`):**
  - `Toccata`: dodano tłumienie głośności DAC i mute z `ad_regs_[6]/[7]` (`-1.5 dB`/krok) oraz dekodowanie kompresji `u-law` / `A-law` (`fmt & 0x20`).
  - `A2065` i `Picasso II/IV` pozostawiono z natychmiastowym BitBLT / bez ADC i fizycznego CRC jako wystarczające dla sieci RTG i dźwięku.

---

## 6. Amiga CD32 (AGA + Akiko + CD-ROM + FMV + 7-przyciskowy Pad)

- [x] **Stacje dyskietek i urządzenia Zorro II (`core/src/machine.cpp`, `core/src/memory/amiga_bus.cpp`):** `Amiga500::set_model(AmigaModel::CD32)` wyłącza teraz stacje dyskietek `floppies_[0..3]`, a `zorro_slots_supported()` blokuje karty Zorro II (`picasso_`, `toccata_`, `a2065_`) na CD32.
- [x] **Zatrzask OVL i obsługa `-ext` ROM (`core/src/memory/amiga_bus.cpp`, `core/src/memory/rom_loader.cpp`):** zatrzask `cd32_ovl_` działa zgodnie ze sprzętowym zatrzaskiem Akiko (wyłączenie przy pierwszym zapisie bitu 0 `CIA-A PRA` aż do resetu); `identify_kickstart_file` celowo odrzuca pliki `-ext` jako główny Kickstart, aby auto-skaner ładował główny ROM i parował `-ext` osobno.
- [x] **Układ Akiko (`core/src/chipset/akiko.cpp`):**
  - `subcode_base_` (`$B8000C`) podłączony w `read32`/`write32`; `Akiko::tick()` uwzględnia prędkość 1x/2x z `config_` (`0x04000000`).
  - Wysokopoziomowe komendy napędu (`0x03`, `0x05`–`0x08`, `0x0A`) oraz I2C NVRAM (`$B80030`) zachowane w postaci wystarczającej dla kompatybilności `cd.device` i zapisów NVRAM gier CD32.
- [x] **Napęd CD-ROM (`core/src/chipset/atapi_cdrom.cpp`) i miksowanie CD-DA (`core/src/amiga_c_api.cpp`):**
  - `parse_cue` obsługuje teraz `INDEX 00` (pregap) i `INDEX 01` oraz jawnie formaty `AUDIO`, `MODE1/2352`, `MODE2/2352`, `MODE1/2048` i `MODE2/2048`.
  - Muzyka CD-DA jest miksowana bezpośrednio w `amiga_c_api.cpp` przez `AtapiCdrom::mix_cdda_audio(out_stereo, n, 48000)`.
- [x] **Moduł CD32 FMV (`core/src/chipset/cd32_fmv.cpp`, `core/src/chipset/custom.cpp`):**
  - `composite_scanline` przycina i skaluje obraz MPEG do okna `(win_x_, win_y_, win_w_, win_h_)` gdy aktywne.
  - Wysokopoziomowe dekodowanie `pl_mpeg` (zamiast pełnego mikrokodu `CL450`/`L64111`) zachowane celowo dla wydajności i niezawodności odtwarzania wstawek MPEG.
- [x] **Pad 7-przyciskowy CD32 (`core/src/memory/amiga_bus.cpp`, `core/src/chipset/custom.cpp`):** taktowanie rejestru przesuwnego `POTGOR` (`clock_cd32_pad`) działa z `AmigaBus::write8` dla `CIA-A` (zweryfikowane testami integracyjnymi C++ i Swift).
