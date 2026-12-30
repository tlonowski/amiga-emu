import Foundation

enum AppLanguage: String, CaseIterable {
    case auto
    case pl
    case en
    case de
}

enum L10n {
    private static let defaultsKey = "AmigaEmu.language"

    static var setting: AppLanguage {
        get {
            if let raw = UserDefaults.standard.string(forKey: defaultsKey),
               let lang = AppLanguage(rawValue: raw) {
                return lang
            }
            return .auto
        }
        set {
            UserDefaults.standard.set(newValue.rawValue, forKey: defaultsKey)
        }
    }

    static var resolved: AppLanguage {
        switch setting {
        case .pl: return .pl
        case .en: return .en
        case .de: return .de
        case .auto:
            let preferred = Locale.preferredLanguages.first?.lowercased() ?? ""
            if preferred.hasPrefix("pl") { return .pl }
            if preferred.hasPrefix("de") { return .de }
            return .en
        }
    }

    static var isPolish: Bool {
        return resolved == .pl
    }

    static func t(_ pl: String, _ en: String) -> String {
        switch resolved {
        case .pl: return pl
        case .en, .auto: return en
        case .de: return german(en)
        }
    }

    private static func german(_ en: String) -> String {
        if let exact = deTable[en] {
            return exact
        }
        if let dynamic = germanDynamic(en) {
            return dynamic
        }
        return en
    }

    private static func germanDynamic(_ en: String) -> String? {
        if en.hasPrefix("+ Add Drive DF") {
            let num = en.dropFirst("+ Add Drive DF".count)
            return "+ Laufwerk DF\(num) hinzufügen"
        }
        if en.hasPrefix("Disk error: ") {
            return "Diskettenfehler: " + en.dropFirst("Disk error: ".count)
        }
        if en.hasPrefix("Failed to extract .lha archive: ") {
            return "Entpacken des .lha-Archivs fehlgeschlagen: " + en.dropFirst("Failed to extract .lha archive: ".count)
        }
        if en.hasPrefix("Failed to format ") && en.hasSuffix(" (check disk permissions).") {
            let dev = en.dropFirst("Failed to format ".count).dropLast(" (check disk permissions).".count)
            return "Formatieren von \(dev) fehlgeschlagen (Berechtigungen prüfen)."
        }
        if en.hasPrefix("File ") && en.hasSuffix(" is invalid or unreadable.") {
            let file = en.dropFirst("File ".count).dropLast(" is invalid or unreadable.".count)
            return "Datei \(file) ist ungültig oder nicht lesbar."
        }
        if en.hasPrefix("Format ") && en.hasSuffix("?") {
            let dev = en.dropFirst("Format ".count).dropLast(1)
            return "\(dev) formatieren?"
        }
        if en.hasPrefix("Formatted successfully as \"") && en.hasSuffix("\".") {
            let vol = en.dropFirst("Formatted successfully as \"".count).dropLast(2)
            return "Erfolgreich als „\(vol)“ formatiert."
        }
        if en.hasPrefix("Found addresses: ") && en.hasSuffix(" (change state in game & click Filter T)") {
            let cnt = en.dropFirst("Found addresses: ".count).dropLast(" (change state in game & click Filter T)".count)
            return "Gefundene Adressen: \(cnt) (Wert im Spiel ändern & Filter T klicken)"
        }
        if en.hasPrefix("Found media: ") {
            return "Gefundene Medien: " + en.dropFirst("Found media: ".count)
        }
        if en.hasPrefix("Found: ") && en.hasSuffix(" (resume game, change value & tap Filter T)") {
            let cnt = en.dropFirst("Found: ".count).dropLast(" (resume game, change value & tap Filter T)".count)
            return "Gefunden: \(cnt) (Spiel fortsetzen, Wert ändern & Filter T tippen)"
        }
        if en.hasPrefix("Remaining addresses: ") && en.hasSuffix(" (click address to edit)") {
            let cnt = en.dropFirst("Remaining addresses: ".count).dropLast(" (click address to edit)".count)
            return "Verbleibende Adressen: \(cnt) (Adresse zum Bearbeiten anklicken)"
        }
        if en.hasPrefix("Saved screenshot: ") {
            return "Bildschirmfoto gespeichert: " + en.dropFirst("Saved screenshot: ".count)
        }
        if en.hasPrefix("Saved video: ") {
            return "Video gespeichert: " + en.dropFirst("Saved video: ".count)
        }
        if en.hasPrefix("Saved: ") {
            return "Gespeichert: " + en.dropFirst("Saved: ".count)
        }
        if en.hasPrefix("T: remaining ") {
            return "T: verbleibend " + en.dropFirst("T: remaining ".count)
        }
        if en.hasPrefix("TS: found ") {
            return "TS: gefunden " + en.dropFirst("TS: found ".count)
        }
        if en.hasPrefix("Controls opacity: ") {
            return "Deckkraft der Steuerung: " + en.dropFirst("Controls opacity: ".count)
        }
        if en.hasPrefix("Missing or invalid Kickstart ROM for ") {
            return "Fehlendes oder ungültiges Kickstart-ROM für " + en.dropFirst("Missing or invalid Kickstart ROM for ".count)
        }
        if en.hasPrefix("Unmounting & formatting ") {
            return "Aushängen & Formatieren von " + en.dropFirst("Unmounting & formatting ".count)
        }
        if en.hasPrefix("Unmounting ") && en.hasSuffix(" in macOS…") {
            let dev = en.dropFirst("Unmounting ".count).dropLast(" in macOS…".count)
            return "\(dev) wird unter macOS ausgeworfen…"
        }
        if en.hasPrefix("Cannot access device ") {
            let rest = en.dropFirst("Cannot access device ".count)
            if let dotIdx = rest.firstIndex(of: ".") {
                let dev = rest[..<dotIdx]
                return "Kein Zugriff auf Gerät \(dev). Bei einer Daten-CD kann sie im Finder gemountet und über das Menü „Laufwerke“ gewählt werden."
            }
        }
        if en.hasPrefix("Medium: ") && en.contains("\nMode: ") {
            let body = en.replacingOccurrences(of: "Medium: ", with: "Medium: ")
                .replacingOccurrences(of: "\nMode: ", with: "\nModus: ")
                .replacingOccurrences(of: "\n\nAll existing data on this card will be permanently erased.",
                                     with: "\n\nAlle vorhandenen Daten auf diesem Datenträger werden unwiderruflich gelöscht.")
            return body
        }
        if en.hasPrefix("No matching Kickstart ROM found for ") {
            return en.replacingOccurrences(of: "No matching Kickstart ROM found for ", with: "Kein passendes Kickstart-ROM gefunden für ")
                .replacingOccurrences(of: "\n\nPlace a Kickstart ROM (any filename — auto-detected by content; encrypted Amiga Forever ROMs with rom.key are also supported) in:\n",
                                      with: "\n\nLege ein Kickstart-ROM (beliebiger Dateiname — Erkennung über Inhalt; verschlüsselte Amiga-Forever-ROMs mit rom.key werden unterstützt) in:\n")
        }
        if en.hasPrefix("To auto-boot WHDLoad packages, place WHDLoad_usr_small.lha (or WHDLoad_usr.lha) in:\n") {
            return "Für den Autostart von WHDLoad-Paketen lege WHDLoad_usr_small.lha (oder WHDLoad_usr.lha) in:\n" +
                en.dropFirst("To auto-boot WHDLoad packages, place WHDLoad_usr_small.lha (or WHDLoad_usr.lha) in:\n".count)
        }
        if en.hasPrefix("No files in ") && en.contains(".\nTap + to import or use the iOS Files app.") {
            let folder = en.dropFirst("No files in ".count).dropLast(".\nTap + to import or use the iOS Files app.".count)
            return "Keine Dateien in \(folder).\nTippe auf +, um zu importieren, oder nutze die iOS-Dateien-App."
        }
        if let r = en.range(of: ": mounted ") , en.hasSuffix(")") && en.contains(" disks (DF0:–DF") {
            let folder = en[..<r.lowerBound]
            let tail = en[r.upperBound...]
            return "\(folder): " + tail.replacingOccurrences(of: " disks ", with: " Disketten eingelegt ")
        }
        if en.contains("\n\nPlace a matching Kickstart ROM (any filename — detected by content) in:\n") {
            return en.replacingOccurrences(of: "\n\nPlace a matching Kickstart ROM (any filename — detected by content) in:\n",
                                         with: "\n\nLege ein passendes Kickstart-ROM (beliebiger Dateiname — Erkennung über Inhalt) in:\n")
        }
        return nil
    }

    private static let deTable: [String: String] = [
        " (different model!)": " (anderes Modell!)",
        "(empty)": "(leer)",
        "(no USB drives / volumes)": "(keine USB-Laufwerke / Volumes)",
        "+ .iso/.cue": "+ .iso/.cue",
        "+ Add (.hdf)": "+ Hinzufügen (.hdf)",
        "+ Blank": "+ Leer",
        "+ Blank (.hdf)": "+ Leer (.hdf)",
        "16-bit (0..65535)": "16-Bit (0..65535)",
        "2 MB Chip RAM (A601)": "2 MB Chip-RAM (A601)",
        "32-bit": "32-Bit",
        "512 KB Chip RAM (rev 5)": "512 KB Chip-RAM (Rev 5)",
        "512 KB Slow RAM ($C00000)": "512 KB Slow-RAM ($C00000)",
        "8-bit (0..255)": "8-Bit (0..255)",
        "880 KB Floppy (FFS)": "880 KB Diskette (FFS)",
        "880 KB Floppy (OFS)": "880 KB Diskette (OFS)",
        "A2065 Network Card (Zorro II)": "A2065 Netzwerkkarte (Zorro II)",
        "AMIGA MACHINES": "AMIGA-MODELLE",
        "About": "Über",
        "Action Replay Mk III Freeze Monitor — inspect, search (Trainer) & edit RAM (Ctrl+E)": "Action Replay Mk III Freeze Monitor — RAM prüfen, durchsuchen (Trainer) & bearbeiten (Ctrl+E)",
        "Action Replay Mk III — Freeze Monitor & Memory Editor": "Action Replay Mk III — Freeze Monitor & Speichereditor",
        "Action Replay SLOMO (Slow Motion)": "Action Replay SLOMO (Zeitlupe)",
        "Action Replay SLOMO ON/OFF toggle switch (Ctrl+G)": "Action Replay SLOMO EIN/AUS-Schalter (Ctrl+G)",
        "Action Replay SLOMO knob: adjust slowdown level (drag or scroll mouse wheel)": "Action Replay SLOMO-Regler: Verlangsamung anpassen (ziehen oder Mausrad)",
        "Action Replay — Freeze Monitor & Memory Editor...": "Action Replay — Freeze Monitor & Speichereditor...",
        "Active ROM": "Aktives ROM",
        "Address": "Adresse",
        "Address (Hex):": "Adresse (Hex):",
        "AirPlay / TV active — Controller Mode": "AirPlay / TV aktiv — Controller-Modus",
        "Amiga Files": "Amiga-Dateien",
        "Amiga Hard Drive (RDB + FFS, bootable)": "Amiga-Festplatte (RDB + FFS, bootfähig)",
        "Amiga LEDs": "Amiga-LEDs",
        "Amiga Model": "Amiga-Modell",
        "Amiga Printer Buffer Is Empty": "Amiga-Druckerpuffer ist leer",
        "Arrow keys + Shift Joystick (Ctrl+J)": "Pfeiltasten + Shift als Joystick (Ctrl+J)",
        "Attach & Boot": "Einbinden & Booten",
        "Audio Processor: Musical Stereo + SFX": "Audioprozessor: Musik-Stereo + SFX",
        "Auto-Print from Amiga to macOS": "Automatischer Druck von Amiga nach macOS",
        "Auto-hide HUD while playing": "HUD beim Spielen automatisch ausblenden",
        "Auto-hide touch on BT controller": "Touch bei BT-Controller automatisch ausblenden",
        "Blank": "Leer",
        "Bluetooth Controller": "Bluetooth-Controller",
        "Bluetooth Controller Active": "Bluetooth-Controller aktiv",
        "Boot": "Booten",
        "Browse Kickstart…": "Kickstart wählen…",
        "Byte (8-bit)": "Byte (8-Bit)",
        "CD-ROM: (empty)": "CD-ROM: (leer)",
        "CD32 PAD ([JOY] mode • Control)": "CD32 PAD ([JOY]-Modus • Control)",
        "CRT / Scanlines": "CRT / Scanlines",
        "CRT / Scanlines Filter (1084S)": "CRT- / Scanlines-Filter (1084S)",
        "Cancel": "Abbrechen",
        "Cannot Launch WHDLoad Package": "WHDLoad-Paket kann nicht gestartet werden",
        "Cannot open CD-ROM medium": "CD-ROM-Medium kann nicht geöffnet werden",
        "Capture Mouse": "Maus einfangen",
        "Change": "Ändern",
        "Choose Kickstart / ADF": "Kickstart / ADF wählen",
        "Choose ROM...": "ROM wählen...",
        "Choose the size of the new disk image:": "Größe des neuen Festplatten-Images wählen:",
        "Clear Amiga Printer Buffer": "Amiga-Druckerpuffer leeren",
        "Close": "Schließen",
        "Controls": "Steuerung",
        "Copy from Amiga to macOS": "Von Amiga nach macOS kopieren",
        "Create Blank Hard Drive (.hdf)": "Leere Festplatte erstellen (.hdf)",
        "Create a new blank .adf disk (880 KB OFS)": "Neue leere .adf-Diskette erstellen (880 KB OFS)",
        "Current Value": "Aktueller Wert",
        "DISK IMAGES": "DISKETTEN-IMAGES",
        "Delete save": "Spielstand löschen",
        "Delete this save (.arf)": "Diesen Spielstand (.arf) löschen",
        "Delete disk image?": "Disketten-Image löschen?",
        "Move disk image to Trash": "Disketten-Image in den Papierkorb legen",
        "Move to Trash": "In den Papierkorb",
        "Move to Trash…": "In den Papierkorb…",
        "Reveal in Finder": "Im Finder zeigen",
        "Check for Updates…": "Nach Updates suchen…",
        "You're up to date": "Du bist auf dem neuesten Stand",
        "Could not check for updates": "Updates konnten nicht geprüft werden",
        "Open GitHub": "GitHub öffnen",
        "Download DMG": "DMG herunterladen",
        "Release Page": "Release-Seite",
        "Skip This Version": "Diese Version überspringen",
        "Disk Images": "Disketten-Images",
        "Done": "Fertig",
        "Drag to move • Tap = LMB": "Ziehen zum Bewegen • Tippen = LMT",
        "Drag to move • Tap left / right side": "Ziehen zum Bewegen • Links / rechts tippen",
        "Drives": "Laufwerke",
        "Drop ROM into ~/AmigaEmu/Kickstart": "ROM in ~/AmigaEmu/Kickstart ablegen",
        "EDIT MEMORY (POKE):": "SPEICHER BEARBEITEN (POKE):",
        "Eject": "Auswerfen",
        "Empty": "Leer",
        "Enter value (e.g. lives count) and click Start (TS)": "Wert eingeben (z. B. Leben) und Start (TS) klicken",
        "Enter value (e.g. lives count) and tap Start (TS)": "Wert eingeben (z. B. Leben) und Start (TS) tippen",
        "Expansions (RTG / Network / IDE)": "Erweiterungen (RTG / Netzwerk / IDE)",
        "Failed to load .arf": "Laden von .arf fehlgeschlagen",
        "Failed to load Kickstart": "Kickstart konnte nicht geladen werden",
        "Failed to save .arf": "Speichern von .arf fehlgeschlagen",
        "Filesystem:": "Dateisystem:",
        "Filter (T)": "Filtern (T)",
        "Filter previous candidates to new value (e.g. after losing a life)": "Vorherige Treffer auf neuen Wert filtern (z. B. nach Verlust eines Lebens)",
        "Floppies": "Disketten",
        "Floppy (DF0: 880 KB)": "Diskette (DF0: 880 KB)",
        "Floppy Drive Haptics": "Diskettenlaufwerk-Haptik",
        "Floppy Drive Sound": "Diskettenlaufwerk-Geräusch",
        "Floppy Drive Sound (Ctrl+Shift+D)": "Diskettenlaufwerk-Geräusch (Ctrl+Shift+D)",
        "Floppy Drives": "Diskettenlaufwerke",
        "Format": "Formatieren",
        "Format as Amiga…": "Als Amiga formatieren…",
        "Freeze & Save State (.arf)": "Einfrieren & Zustand speichern (.arf)",
        "Freeze & Save machine state (.arf) to Saves (Ctrl+S)": "Maschinenzustand (.arf) in Saves sichern (Ctrl+S)",
        "Freeze Snapshot (.arf)": "Freeze-Snapshot (.arf)",
        "Full Screen (Ctrl+F)": "Vollbild (Ctrl+F)",
        "Game profile saved": "Spielprofil gespeichert",
        "Go (M)": "Los (M)",
        "HARDWARE CONFIGURATION": "HARDWARE-KONFIGURATION",
        "Haptic Feedback": "Haptisches Feedback",
        "Hard Drive (HD / RDB)": "Festplatte (HD / RDB)",
        "Hard Drives": "Festplatten",
        "Hard Drives (.hdf)": "Festplatten (.hdf)",
        "Hex byte sequence": "Hex-Bytefolge",
        "Import your legal .rom file (e.g. from Amiga Forever) into the Kickstart folder in Files or tap below.": "Importiere deine legale .rom-Datei (z. B. von Amiga Forever) in den Kickstart-Ordner unter „Dateien“ oder tippe unten.",
        "Insert": "Einlegen",
        "Insert Floppy (.adf/.ipf/.dms)...": "Diskette einlegen (.adf/.ipf/.dms)...",
        "Insert selected image into DF0: and reset Amiga": "Ausgewähltes Image in DF0: einlegen und Amiga neu starten",
        "Insert...": "Einlegen...",
        "LEFT (LMB)": "LINKS (LMT)",
        "LEFT (tap)": "LINKS (tippen)",
        "Language": "Sprache",
        "Later": "Später",
        "Left = LMB, Right = RMB": "Links = LMT, Rechts = RMT",
        "License": "Lizenz",
        "Load State (.arf)...": "Zustand laden (.arf)...",
        "Loading App Store products…": "App-Store-Produkte werden geladen…",
        "Long (32-bit)": "Long (32-Bit)",
        "Machines": "Modelle",
        "Media mode:": "Medienmodus:",
        "Memory": "Speicher",
        "Memory (Hex)": "Speicher (Hex)",
        "Missing WHDLoad Runtime": "WHDLoad-Runtime fehlt",
        "Mount Shared Folder (MAC0:)...": "Freigegebenen Ordner einhängen (MAC0:)...",
        "Mount as MAC0:": "Als MAC0: einhängen",
        "Mounted / Active": "Eingehängt / Aktiv",
        "Mouse Tap": "Maus-Tippen",
        "Native IDE Controller (.hdf)": "Nativer IDE-Controller (.hdf)",
        "Network Card (PCMCIA NE2000: A600/A1200 | A2065 Zorro II: A4000)": "Netzwerkkarte (PCMCIA NE2000: A600/A1200 | A2065 Zorro II: A4000)",
        "New value search across all RAM (Trainer Start)": "Neue Wertsuche im gesamten RAM (Trainer Start)",
        "Next...": "Weiter...",
        "No .adf/.scp images in folder": "Keine .adf/.scp-Images im Ordner",
        "No .rom files in Kickstart folder": "Keine .rom-Dateien im Kickstart-Ordner",
        "No .rom files — open Files": "Keine .rom-Dateien — Dateien öffnen",
        "No Kickstart ROM loaded": "Kein Kickstart-ROM geladen",
        "No ROM file": "Keine ROM-Datei",
        "No external SD cards / USB media detected.": "Keine externen SD-Karten / USB-Medien erkannt.",
        "No hard drives attached": "Keine Festplatten verbunden",
        "No matches — try Start (TS) again": "Keine Treffer — Start (TS) erneut versuchen",
        "None": "Keine",
        "Open Kickstart Folder": "Kickstart-Ordner öffnen",
        "Open Kickstart ROM...": "Kickstart-ROM öffnen...",
        "PCMCIA NE2000 Network Card": "PCMCIA NE2000 Netzwerkkarte",
        "PWR (power) • DF (floppy + track) • HD (hard drive)": "PWR (Strom) • DF (Diskette + Spur) • HD (Festplatte)",
        "Paste from macOS to Amiga": "Von macOS in den Amiga einfügen",
        "Payment is pending approval.": "Zahlung wartet auf Freigabe.",
        "Print Amiga output (Ctrl+P)": "Amiga-Ausgabe drucken (Ctrl+P)",
        "Print from Amiga (PRT: / PAR: / SER:)...": "Vom Amiga drucken (PRT: / PAR: / SER:)...",
        "Purchase failed.": "Kauf fehlgeschlagen.",
        "Quit Ami the Emu": "Ami the Emu beenden",
        "REC • Recording MP4...": "REC • MP4-Aufnahme läuft...",
        "RIGHT (RMB)": "RECHTS (RMT)",
        "RIGHT (tap)": "RECHTS (tippen)",
        "RTG Graphics Card": "RTG-Grafikkarte",
        "Read-only (RO) — click to enable write (RW)": "Schreibgeschützt (RO) — klicken für Schreibzugriff (RW)",
        "Read/Write (RW) — click to enable write-protect (RO)": "Lesen/Schreiben (RW) — klicken für Schreibschutz (RO)",
        "Record .mp4 video (with audio) to Desktop (Ctrl+Shift+R)": ".mp4-Video (mit Ton) auf Schreibtisch aufnehmen (Ctrl+Shift+R)",
        "Record MP4": "MP4 aufnehmen",
        "Record Video (.mp4)...": "Video aufnehmen (.mp4)...",
        "Refresh": "Aktualisieren",
        "Refresh USB CD drives and volumes": "USB-CD-Laufwerke und Volumes aktualisieren",
        "Region": "Region",
        "Remove": "Entfernen",
        "Requires iCloud container capability in Xcode (Signing & Capabilities -> iCloud).": "Erfordert iCloud-Container-Capability in Xcode (Signing & Capabilities -> iCloud).",
        "Reset Amiga": "Amiga neu starten",
        "Reset Amiga (Ctrl+R)": "Amiga neu starten (Ctrl+R)",
        "Restart Machine": "Maschine neu starten",
        "Resume (X)": "Fortsetzen (X)",
        "Resume Game (X)": "Spiel fortsetzen (X)",
        "Retry": "Wiederholen",
        "Right = LMB, Left = RMB": "Rechts = LMT, Links = RMT",
        "SD Cards / USB Amiga Media": "SD-Karten / USB-Amiga-Medien",
        "SD Card…": "SD-Karte…",
        "Save .png screenshot to Desktop (Ctrl+Shift+P)": ".png-Bildschirmfoto auf Schreibtisch sichern (Ctrl+Shift+P)",
        "Save Snapshot (.arf)": "Snapshot speichern (.arf)",
        "Save profile for current game": "Profil für aktuelles Spiel speichern",
        "Scanning external SD / USB media…": "Suche nach externen SD- / USB-Medien…",
        "Screenshot": "Bildschirmfoto",
        "Screenshot (.png) to Desktop": "Bildschirmfoto (.png) auf Schreibtisch",
        "Search disk image...": "Disk-Image suchen...",
        "Select an external SD card, format it as an Amiga volume (RDB+FFS or 880 KB floppy), and attach it for booting. Smaller cards can also run in Floppy mode.": "Wähle eine externe SD-Karte, formatiere sie als Amiga-Medium (RDB+FFS oder 880-KB-Diskette) und binde sie zum Booten ein. Kleinere Karten laufen auch im Disketten-Modus.",
        "Selected $%06X": "Ausgewählt $%06X",
        "Send a printout from AmigaOS to the parallel (PRT: or PAR:) or serial (SER:) port, e.g. in Shell:\nEcho \"Amiga print test\" >PAR:": "Sende einen Ausdruck aus AmigaOS an den Parallel- (PRT: oder PAR:) oder Seriell-Port (SER:), z. B. in der Shell:\nEcho \"Amiga print test\" >PAR:",
        "Settings": "Einstellungen",
        "Show/hide Amiga machines panel (Ctrl+1)": "Amiga-Modell-Leiste ein-/ausblenden (Ctrl+1)",
        "Show/hide disk images panel (Ctrl+2)": "Disketten-Images-Leiste ein-/ausblenden (Ctrl+2)",
        "Snapshot loaded": "Snapshot geladen",
        "Snapshot saved (.arf)": "Snapshot gespeichert (.arf)",
        "Snapshots": "Snapshots",
        "Start (TS)": "Start (TS)",
        "Stretch Widescreen": "Breitbild strecken",
        "Support the Project (Tip Jar)": "Projekt unterstützen (Trinkgeld)",
        "Swap Disk (DF0:)": "Diskette wechseln (DF0:)",
        "Swipe left on a folder to mount all disks (DF0:–DF3:)": "Auf einem Ordner nach links wischen, um alle Disketten einzulegen (DF0:–DF3:)",
        "Sync folders with iCloud": "Ordner mit iCloud synchronisieren",
        "TRAINER (TS / T — FIND LIVES / AMMO)": "TRAINER (TS / T — LEBEN / MUNITION FINDEN)",
        "Target drive:": "Ziellaufwerk:",
        "Thank you for your support!": "Vielen Dank für deine Unterstützung!",
        "The selected file does not look like a valid Kickstart ROM.": "Die ausgewählte Datei scheint kein gültiges Kickstart-ROM zu sein.",
        "This emulator is completely free. If you enjoy it, you can leave a tip via the App Store.": "Dieser Emulator ist komplett kostenlos. Wenn er dir gefällt, kannst du über den App Store ein kleines Trinkgeld dalassen.",
        "Tip products will appear once configured in App Store Connect.": "Trinkgeld-Artikel erscheinen nach Einrichtung in App Store Connect.",
        "Toggle Disks Panel": "Disketten-Leiste umschalten",
        "Toggle Full Screen": "Vollbild umschalten",
        "Toggle Joystick Mode (Arrows + Shift)": "Joystick-Modus umschalten (Pfeile + Shift)",
        "Toggle Machines Panel": "Modell-Leiste umschalten",
        "Toggle Warp Speed": "Warp-Geschwindigkeit umschalten",
        "Trainer (TS / T)": "Trainer (TS / T)",
        "Unmount Shared Folder (MAC0:)": "Freigegebenen Ordner aushängen (MAC0:)",
        "Unrecognized Kickstart ROM": "Unbekanntes Kickstart-ROM",
        "Unrecognized ROM file": "Unbekannte ROM-Datei",
        "Use D-Pad instead of Stick": "Steuerkreuz statt Analog-Stick verwenden",
        "Value (e.g. 3 lives or $03)": "Wert (z. B. 3 Leben oder $03)",
        "Value (e.g. 3 or $03)": "Wert (z. B. 3 oder $03)",
        "Value (e.g. 99 or $63)": "Wert (z. B. 99 oder $63)",
        "Video on AirPlay / TV — iPhone in Controller Mode": "Video auf AirPlay / TV — iPhone im Controller-Modus",
        "Video, Audio & Speed": "Video, Audio & Tempo",
        "Volume name:": "Datenträgername:",
        "Warp 12x mode (Ctrl+T)": "Warp-12x-Modus (Ctrl+T)",
        "Whole pad = LMB": "Ganzes Pad = LMT",
        "Widescreen in Full Screen": "Breitbild im Vollbildmodus",
        "Word (16-bit)": "Word (16-Bit)",
        "Write RAM": "RAM schreiben",
        "Write to RAM": "Ins RAM schreiben",
        "ejected": "ausgeworfen"
    ]
}
