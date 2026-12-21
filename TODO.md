# Ami the Emu — TODO

## Do zrobienia (priorytetowo)
- [x] **Testy wektorowe CPU (*clean box* / *SingleStepTests* 68000):** podpięcie zewnętrznego zestawu testów referencyjnych weryfikującego wszystkie instrukcje, flagi `CCR`/`SR`, pamięć i dokładną liczbę cykli względem sprzętowego krzemu.
- [x] **Wyjątki sprzętowe CPU (`Address Error` wektor 3 i `Bus Error` wektor 2):** obsługa nieparzystych dostępów `Word`/`Long` na 68000 i nieparzystego `PC` (68000–68030), pełne ramki błędów szyny (7-słowna dla 68000 oraz formaty `$A`/`$B` dla 68020/030 w `RTE`), a także rozdzielenie stosów `MSP`/`ISP` (bit `M` w `SR`).
- [x] **Sekwencja cykli szyny CPU i dokładne czasy instrukcji (68000):** rozbicie wykonania instrukcji z atomowego kroku na sekwencję 4-taktowych dostępów szyny oraz precyzyjne taktowanie zależne od danych (`MULU`/`MULS`, `DIVU`/`DIVS`, długie przesunięcia `LSL`/`ASR`, `MOVEM`).
- [x] **Brakujące instrukcje `68020` / `68030`:** implementacja `CHK2` / `CMP2`, `CAS` / `CAS2`, `PACK` / `UNPK`, `BKPT` oraz `CALLM` / `RTM` (68020).
- [x] **Pełna precyzja FPU `68882` (80-bit) i stany `68030 MMU`:** przejście z 64-bitowego `double` na natywny format *80-bit extended precision*, uzupełnienie rejestrów kontrolnych `MOVEC` (`0x003`–`0x007`, `0x805`–`0x807`) oraz generowanie sprzętowego `Bus Error` przy błędach translacji MMU.
- [x] **Karta sieciowa `PCMCIA NE2000` (A600 / A1200) + przełącznik w lewym panelu:** emulacja sprzętowej karty Ethernet PCMCIA (kompatybilnej z `cnet.device` i stosem Roadshow/Miami/AmiTCP) podpiętej pod gniazdo Gayle `$DA8000–$DAB000` / `$600000–$A3FFFF` z mostkowaniem ruchu przez SLIRP (bez roota) na sieć macOS oraz przyciskiem wkładania/wyjmowania karty w lewym panelu (opcjonalnie na później: `A2065` Zorro II dla A4000).
- [x] **Automatyczne profile i konfiguracja per gra (macOS):** ogarnięte przez snapshoty `.arf` (*Action Replay Freeze*), które zapisują i przywracają model, konfigurację RAM oraz zamontowane dyskietki pod konkretną grę.
- [x] **Obsługa paczek WHDLoad (`.lha`):** bezpośrednie uruchamianie gier z archiwów `.lha` bez ręcznego konfigurowania Workbencha i żonglowania dyskietkami, z zachowaniem zapisów stanu/high-score'ów.
- [x] **Płynne przechwytywanie myszy (*Seamless Mouse* / *Mouse Grab*):** obecna obsługa myszy działa w porządku (pominięte jako zbędne).
- [x] **A4000 (`68030`) zapis na `.hdf` (`C:Copy`) i pełna zgodność z `KS 3.X`:** zdiagnozować przerywanie zapisu większych plików przez `C:Copy` na A4000 (podczas gdy na A1200 działa poprawnie) oraz dopracować obsługę systemów opartych o `KS 3.X`.
- [x] **Sprzętowa emulacja karty `Picasso II` / `Picasso IV` (`Cirrus Logic GD5428` / `GD5446`):** emulacja fizycznych rejestrów VGA/Cirrus na magistrali Zorro II/III, akceleracji 2D BitBLT, kursora sprzętowego, przerwania VBlank (`INT2`) oraz 128 KB Flash ROM-u `Picasso IV` (`picasso-iv.rom` w `~/AmigaEmu/Kickstart/`), dzięki czemu AmigaOS/Picasso96 korzysta z fabrycznych sterowników `PicassoII.card` / `PicassoIV.card` (stary wirtualny `UAEgfx` / `AmiRTG` usunięty).

## Zwiększenie zgodności A500–A4000 (kolejność prac)
- [x] **1. A4000 (`68030`) zapis na `.hdf` (`C:Copy`) i pełna zgodność z `KS 3.X`:** diagnoza przerywania zapisu większych plików na A4000 (`DD2000` IDE/PIO, `MMU`/`D-Cache`, DMA/przerwania) oraz dopracowanie obsługi systemów opartych o `KS 3.X`.
- [x] **2. Przeplatanie cykli szyny CPU ↔ Chipset (`on_bus_access` + `take_wait_cycles()` + DMA stealing):** podpięcie `AmigaBus::on_bus_access()` i `take_wait_cycles()`, żeby każdy dostęp do szyny w trakcie instrukcji posuwał zegar Custom/Copper/Blitter i doliczał realne opóźnienia DMA (A500/A600/A1200).
- [x] **3. Zewnętrzne testy wektorowe `68000` (*SingleStepTests*):** weryfikacja wszystkich opcodów, flag `X/N/Z/V/C`, przypadków brzegowych (`BCD`, `CHK`, `DIVU/DIVS`) i dokładnych cykli wykonania względem sprzętowego krzemu.
- [x] **4. Synchronizacja CIA `8520` z zegarem `E-clock`:** wyrównywanie dostępów CPU do `$BFE001`/`$BFD000` pod fazę `E-clock` (wait-states 6–10 cykli) oraz precyzyjna obsługa nakładania się timerów `TA/TB` z `ICR`.
- [x] **5. Rozdzielenie taktowania `Chip RAM` vs `Fast RAM` (A1200 / A4000):** zastąpienie stałego dzielnika w `machine.cpp` realistycznym spowolnieniem dostępów w Chip RAM-ie (kolizje z Alice/DMA) i pełną szybkością 32-bitowego Fast RAM-u (z trybem burst).
- [x] **6. Obsługa obrazów dyskietek `.ipf` (CAPS) i wierniejsza mechanika stacji:** dekodowanie oryginalnych zabezpieczonych wydań gier i dem w formacie `.ipf` oraz realistyczne czasy `STEP`/`MOTOR`, `DSKCHANGE` i `INDEX`.
- [x] **7. Karta sieciowa `A2065` (Zorro II Ethernet) dla A4000:** natywna emulacja karty Zorro II (mostkowanej przez SLIRP jak PCMCIA `NE2000`), aby A4000 miał pełną obsługę sieci.
- [x] **8. Przenoszenie zegara RTC z hosta (macOS) do emulowanych maszyn Amigi:** automatyczna synchronizacja aktualnej daty i godziny systemowej do zegara RTC (`$DC0000`) w maszynach wirtualnych (A500–A4000).
- [x] **9. Precyzja `Paula` (Audio DMA / `ADKCON`), `Denise`/`Lisa` (`CLXDAT`, overscan) i `BLTPRI`:** dokładne przeładowanie `AUDxPER`/`AUDxLC` na krawędziach DMA, modulacja AM/FM, kolizje piksel-w-piksel oraz priorytet Blittera nad CPU.
- [x] **10. `Fat Gary` Bus Error (`TOENB`) na A4000 i opcjonalne bootowanie `.hdf` przez natywny `IDE`:** sprzętowe błędy szyny dla nieistniejących adresów (dla `Enforcer`/`MuForce`) oraz przełącznik podpinania `.hdf` pod sprzętowy kontroler `GayleIde` (`$DA2000` / `$DD2000`).

## Oczekiwania użytkowników macOS + Amiga (kolejne funkcje)
- [x] **Prawdziwy napęd CD-ROM (`.iso` / `.cue`+`.bin` z muzyką CDDA, płyty z napędu CD na USB) i profil `Amiga CD32`:** sprzętowa emulacja napędu ATAPI CD-ROM na kontrolerze IDE (`Gayle` / A4000, Unit 1 Slave) z odczytem obrazów `.iso` oraz `.cue`+`.bin`, natywnym wykrywaniem i podłączaniem fizycznego napędu CD/DVD na USB z poziomu UI (`/dev/rdisk*`), odtwarzaniem ścieżek Audio CD (CDDA), dedykowany profil `Amiga CD32` (1 MB ROM + układ `Akiko` C2P/CD/NVRAM + subkanał Q `0x06` + 7-przyciskowy pad CD32 z legendą w panelu + zapis `.arf` v2), a także pełna emulacja modułu **CD32 FMV** (`CL450` + `L64111` MPEG-1/MP2 + genlock).
- [ ] **Natywna obsługa fizycznej stacji dyskietek USB:** wykrywanie podłączonej do Maca stacji dyskietek na USB i bezpośrednie podpinanie jej jako napędu Amigi (`DF0:`–`DF3:`).
- [ ] **Obsługa kart SD jako nośnika Amigi (bootowanie + formatowanie):** wykrywanie podłączonej karty SD, możliwość sformatowania jej jako dysku Amigi (RDB / `OFS` / `FFS`) i bootowania z niej; dla mniejszych kart wybór w UI między trybem **dyskietki** a **dysku twardego (HD)**.
- [-] **Szybki tryb CPU dla A1200 / A4000 (`68040` / przyspieszenie CPU / JIT dla Apple Silicon):** opcjonalny procesor `68040` lub dynamiczny tryb szybkiego CPU bez spowalniania układów Chipsetu dla ciężkiego Workbencha 3.9, aplikacji 3D (*LightWave*, *Imagine*) i portów 3D (*Quake 68k*, *Doom*, *Genetic Species*).
- [x] **Drag & Drop na okno + nagrywanie `.mp4` i zrzuty `.png` jednym kliknięciem:** przeciąganie `.adf`/`.ipf`/`.dms`/`.lha`/`.arf` z Findera prosto na ekran emulatora oraz bezpośredni eksport wideo `.mp4` (obraz + dźwięk Paula) i zrzutów `.png`.
- [x] **Wirtualny port MIDI (`CoreMIDI` macOS) i 16-bitowe audio `AHI`:** wyjście/wejście MIDI z portu szeregowego Amigi na syntezatory i `CoreMIDI` w macOS (dla *OctaMED*, *Bars&Pipes*, gier Sierry) oraz sterownik 16-bitowego dźwięku `AHI`.

## Zgodność sprzętowa A500 / OCS
- [x] **Emulacja *cycle-exact* magistrali i DMA:** podział wykonania instrukcji na cykle szyny oraz spowalnianie 68000 przez kradzież cykli DMA (bitplany, Copper, Blitter, Audio, Disk) — kluczowe dla wymagających dem scenowych i trików z wiązką w połowie linii.
- [x] **Cyklotaktowany Blitter:** rozłożenie pracy Blittera na kolejne cykle DMA zamiast natychmiastowego wykonywania w momencie zapisu `BLTSIZE`.
- [x] **Zegar RTC (A501 / A4000):** emulacja zegara czasu rzeczywistego pod `$DC0000` (Ricoh RP5C01 / MSM6242B).
- [x] **Port szeregowy i równoległy:** podstawowa obsługa `SERDAT`/`SERPER`/`SERDATR` oraz portu równoległego Centronics (`CIA-A PRB` + handshake `BUSY`/`POUT`/`SEL`/`/ACK` na `CIA-B PRA` i `CIA-A FLAG`).
- [x] **Wydruk z Amigi na drukarkę macOS (wszystkie modele: A500 / A600 / A1200 / A4000):** przechwytywanie strumienia z portu równoległego i szeregowego (`PRT:` / `PAR:` / `SER:`), interpretacja tekstu oraz kodów sterujących drukarek Amigi (`ESC/P` / `ISO`) i przekierowanie wydruku do natywnego okna drukowania macOS (`NSPrintOperation` / drukarka systemowa / AirPrint / PDF).
- [x] **Opcja 512 KB Chip RAM dla A500 (rev 5 / 6a):** przełącznik między klasycznym `512 KB Chip + 512 KB Slow` a `1 MB Chip + 512 KB Slow`.

## Zgodność sprzętowa A600 / ECS (68000 + Gayle)
- [x] **Identyfikacja układów ECS (`Super Agnus 8375` i `Super Denise 8373`):** zwracanie identyfikatora `$20` (2 MB PAL Super Agnus) w `VPOSR` (`$DFF004`) oraz `$00FC` (Super Denise 8373) w `DENISEID` (`$DFF07C`), wymagane przez `graphics.library`, sterowniki monitorów ECS i programy diagnostyczne (`SysInfo`, `WhichAmiga`, `ShowConfig`).
- [x] **Autentyczna mapa pamięci A600 (`1 MB / 2 MB Chip RAM`, brak `Slow RAM` pod `$C00000`):** usunięcie nieistniejącego w A600 bloku `$C00000` oraz dodanie przełącznika rozszerzenia `A601` (`1 MB Chip RAM` vs `2 MB Chip RAM` w ciągłym obszarze `$000000–$1FFFFF`).
- [x] **Tryby wideo ECS (`Super Denise 8373`):** obsługa rozdzielczości `SuperHires` (1280×256/512, 2 bitplany z paletą 64 kolorów ECS) oraz wygaszania ramki `BRDRBLNK` (`BPLCON3` bit 5) na A600.
- [x] **Rejestry kontrolera PCMCIA Gayle (`$DA8000–$DAB000` i okno `$600000–$A3FFFF`):** poprawna sygnalizacja stanu gniazda PCMCIA (`/CC_DET`, `BVD1/2`, `WR`, `BSY`) dla `card.resource` w Kickstarcie 2.05 / 3.1.

## Zgodność sprzętowa A1200 / AGA (68EC020)
- [x] **Instruction Cache (`68EC020` 256 B I-Cache):** faktyczne buforowanie instrukcji z `CACR` (wpływ na szybkość pętli w Chip RAM-ie i obsługę samomodyfikującego się kodu).
- [x] **32-bitowy Chip RAM i arbitraż *AGA DMA contention*:** modelowanie mniejszego obciążenia szyny przez 32/64-bitowe pobrania `Lisa`/`Alice` (`FMODE`) oraz spowolnień CPU bez Fast RAM-u.
- [x] **Sprzętowy kontroler IDE Gayle (`$DA0000`):** opcjonalna obsługa `.hdf` przez wewnętrzny port IDE A600/A1200 obok obecnego kontrolera Autoconfig HD.
- [x] **Precyzja wideo AGA (`Lisa`) — część 1:** pozycjonowanie sprite'ów `SH1`/`SH0` (`SPRxCTL` bity 4:3), poprawna szerokość pikseli sprite'ów dla `SPRES` (lores/hires/SuperHires), bit `PFxH0` (35 ns) w scrollu `BPLCON1` w trybie SHRES oraz zmiany palety przez Copper w środku linii.
- [x] **Precyzja wideo AGA (`Lisa`) — część 2:** renderowanie sprite'ów z rozdzielczością 35 ns (`SH0` i `SPRES=3` z supersamplingiem 2×), pełne zmiany palety i tła `COLOR00` w połowie linii również przy zapisach przez CPU (nie tylko Copper).

## Zgodność sprzętowa A4000 / AGA (68030 + 68882)
- [x] **Natywny kontroler IDE płyty głównej A4000 (`$DD2000–$DD3FFF`):** podłączenie silnika `GayleIde` pod adresy kontrolera ATA/IDE Amigi 4000 (`$00DD2020` + status przerwań `$00DD203A`), używanego przez `scsi.device` z Kickstartu A4000.
- [x] **Data Cache (`68030` 256 B D-Cache) i tryb Burst (`CACR`):** emulacja 256-bajtowej pamięci podręcznej danych procesora 68030 (`DE`, `FD`, `CED`, `CD`, `WA`, `DBE` w `CACR` oraz bitów `Page Mode`/`Burst` w kontrolerze `Ramsey` `$DE0003`).
- [x] **Jednostka MMU `68030` (`TC`, `CRP`, `SRP`, `TT0`, `TT1`, `MMUSR`):** pełna obsługa instrukcji `PMOVE`, `PTEST`, `PFLUSH` oraz rejestrów *Transparent Translation* wymaganych przez `68030.library`, `SetPatch`, `CPU FASTROM` i narzędzia diagnostyczne (`SysInfo`, `AIBB`, `WhichAmiga`).
- [x] **Pełny zestaw instrukcji koprocesora FPU `68882`:** funkcje trygonometryczne i wykładnicze (`FSIN`, `FCOS`, `FSINCOS`, `FTAN`, `FATAN`, `FETOX`, `FLOGN`, `FLOG10`, `FTWOTOX`, `FGETEXP`, `FGETMAN`) oraz ramki stanów `FSAVE`/`FRESTORE` dla `68882` (wymagane przez programy 3D jak LightWave / Imagine / VistaPro i benchmarki FPU).
- [x] **Rejestry płyty głównej A4000 (`Super Buster` rev 11, `Gary`, `Ramsey` rev 7):** pełny odczyt/zapis rejestrów konfiguracyjnych `$DE0000–$DE1000` dla poprawnego rozpoznawania rewizji układów A4000 przez programy diagnostyczne.

## Kontrolery i urządzenia zewnętrzne
- [x] **Portowanie joysticków z JoyPort do USB / Bluetooth:** obsługa fizycznych kontrolerów USB / Bluetooth (`GCController` / `IOHIDManager`) mapowanych na porty joysticka Amigi.

## Nośniki i zabezpieczenia dyskietek
- [x] **Pełna obsługa zabezpieczeń zmiennej gęstości bitowej w obrazach `.scp` (*SuperCard Pro* / *Rob Northen Copylock*):** dokładne odwzorowanie pomiaru prędkości kątowej sektorów (`$8911` / `$8912` / `$8914`) przez rejestr `DSKBYTR` (`$DFF01A`) na drugiej dyskietce *Cannon Fodder 1* (`Cannon Fodder 1 B.scp`).

## Kartridże rozszerzeń i narzędzia (Action Replay / Freezer)
- [x] **Zrzuty stanu maszyny i pamięci (`.arf` — *Action Replay Freeze*) w katalogu `Saves`:** zapisywanie pełnego stanu procesora, pamięci RAM (Chip/Slow/Fast), układów CIA i Custom (Agnus/Denise/Lisa/Paula) oraz zamontowanych dyskietek `DF0:`–`DF3:` do pliku `.arf` (przycisk *Freeze* z ikoną śnieżynki / `Ctrl+S`), a także błyskawiczne wznawianie maszyny wraz z podłączeniem dyskietek po dwukliku na plik `.arf` w prawym panelu.
- [x] **Monitor i trainer pamięci *Action Replay Mk III* (`MEM` / `Ctrl+E`):** zamrażanie maszyny w locie, podgląd rejestrów `680x0`, przeglądarka i edycja komórek pamięci RAM (`Chip RAM`, `Slow RAM`, `Fast RAM`) w Hex/ASCII oraz wyszukiwarka *Trainer* (`TS` / `T`) do znajdowania i modyfikacji liczby żyć, amunicji lub energii w grach.

## Interfejs użytkownika (macOS)
- [x] **Wyraźne podświetlenie ikon narzędzi w lewym panelu w momencie działania funkcji:** mocny kontrast, kolor i podświetlenie aktywnych przycisków (`Warp 12x`, `Joystick`, `Pełen ekran`, `Drukuj`, `Reset`) względem stanu spoczynku.

## Opcjonalnie: pełna kolekcja historycznych modeli Commodore Amiga
- [ ] **Amiga 1000 (1985):** 8 KB Boot ROM (ekran wczytania Kickstartu z dyskietki) + 256 KB pamięci **WOM** (*Write-Once Memory* pod `$F80000` z blokadą zapisu po załadowaniu) + 256/512 KB Chip RAM.
- [ ] **Amiga 2000 (1987) / A500+ (1991):** profil dużej obudowy Zorro II (`68000` + `OCS`/`ECS`, RTC `$DC0000`, wielokartowe sloty Zorro II) oraz wariant `A500+` (`ECS` + 1 MB Chip RAM + KS 2.04).
- [ ] **Commodore CDTV (1991):** baza A500 (`68000` + `OCS`) + kontroler CD **DMAC / Matsushita** + układ **6525 Triport** (pilot IR i panel przedni) + `CDTV Extended ROM`.
- [ ] **Amiga 3000 (1990):** `68030` + `68882` + chipset **ECS** (`Super Agnus` / `Super Denise`) + pamięć `Ramsey` / `Super Buster` + wbudowany kontroler **SCSI (`WD33C93` + `SuperDMAC`)** pod `$DD0000`.
