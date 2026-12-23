import AppKit
import AmigaCore

struct SdCardDeviceInfo {
    let bsdName: String      // e.g. "disk4"
    let rawPath: String      // e.g. "/dev/rdisk4"
    let displayName: String
    let sizeBytes: UInt64
    let isWritable: Bool

    var formattedSize: String {
        ByteCountFormatter.string(fromByteCount: Int64(bitPattern: sizeBytes), countStyle: .file)
    }

    var isSmallCard: Bool {
        sizeBytes <= 256 * 1024 * 1024
    }
}

final class SdCardSheetController: NSViewController, NSTableViewDataSource, NSTableViewDelegate {
    var onAttachAsHardDrive: ((String) -> Void)?
    var onAttachAsFloppy: ((String) -> Void)?

    private var devices: [SdCardDeviceInfo] = []
    private let tableView = NSTableView()
    private let modeSegment = NSSegmentedControl()
    private let floppyFsPopup = NSPopUpButton()
    private let volumeField = NSTextField()
    private let statusLabel = NSTextField(labelWithString: "")
    private let formatBtn = NSButton()
    private let mountBtn = NSButton()
    private let refreshBtn = NSButton()
    private let closeBtn = NSButton()

    override func loadView() {
        let root = NSView(frame: NSRect(x: 0, y: 0, width: 520, height: 390))
        self.view = root

        let title = NSTextField(labelWithString: L10n.t("Karty SD / Nośniki USB Amigi", "SD Cards / USB Amiga Media"))
        title.font = .systemFont(ofSize: 15, weight: .semibold)
        title.translatesAutoresizingMaskIntoConstraints = false

        let sub = NSTextField(wrappingLabelWithString: L10n.t(
            "Wybierz zewnętrzną kartę SD, sformatuj ją jako dysk Amigi (RDB+FFS lub dyskietka 880 KB) i podłącz do bootowania. Dla mniejszych kart możesz wybrać tryb dyskietki.",
            "Select an external SD card, format it as an Amiga volume (RDB+FFS or 880 KB floppy), and attach it for booting. Smaller cards can also run in Floppy mode."
        ))
        sub.font = .systemFont(ofSize: 11.5)
        sub.textColor = .secondaryLabelColor
        sub.translatesAutoresizingMaskIntoConstraints = false

        let col = NSTableColumn(identifier: NSUserInterfaceItemIdentifier("sd"))
        col.width = 470
        tableView.addTableColumn(col)
        tableView.headerView = nil
        tableView.rowHeight = 36
        tableView.dataSource = self
        tableView.delegate = self

        let scroll = NSScrollView()
        scroll.hasVerticalScroller = true
        scroll.borderType = .bezelBorder
        scroll.documentView = tableView
        scroll.translatesAutoresizingMaskIntoConstraints = false

        let modeLbl = NSTextField(labelWithString: L10n.t("Tryb nośnika:", "Media mode:"))
        modeLbl.font = .systemFont(ofSize: 12, weight: .medium)
        modeLbl.translatesAutoresizingMaskIntoConstraints = false

        modeSegment.segmentCount = 2
        modeSegment.setLabel(L10n.t("Dysk twardy (HD / RDB)", "Hard Drive (HD / RDB)"), forSegment: 0)
        modeSegment.setLabel(L10n.t("Dyskietka (DF0: 880 KB)", "Floppy (DF0: 880 KB)"), forSegment: 1)
        modeSegment.selectedSegment = 0
        modeSegment.target = self
        modeSegment.action = #selector(onModeChanged)
        modeSegment.translatesAutoresizingMaskIntoConstraints = false

        let fsLbl = NSTextField(labelWithString: L10n.t("System plików:", "Filesystem:"))
        fsLbl.font = .systemFont(ofSize: 12, weight: .medium)
        fsLbl.translatesAutoresizingMaskIntoConstraints = false

        floppyFsPopup.addItems(withTitles: ["FFS (DOS\\1)", "OFS (DOS\\0)"])
        floppyFsPopup.translatesAutoresizingMaskIntoConstraints = false

        let volLbl = NSTextField(labelWithString: L10n.t("Nazwa woluminu:", "Volume name:"))
        volLbl.font = .systemFont(ofSize: 12, weight: .medium)
        volLbl.translatesAutoresizingMaskIntoConstraints = false

        volumeField.stringValue = "AmigaSD"
        volumeField.placeholderString = "AmigaSD"
        volumeField.translatesAutoresizingMaskIntoConstraints = false

        statusLabel.font = .systemFont(ofSize: 11)
        statusLabel.textColor = .secondaryLabelColor
        statusLabel.lineBreakMode = .byTruncatingMiddle
        statusLabel.translatesAutoresizingMaskIntoConstraints = false

        refreshBtn.title = L10n.t("Odśwież", "Refresh")
        refreshBtn.bezelStyle = .rounded
        refreshBtn.target = self
        refreshBtn.action = #selector(onRefresh)
        refreshBtn.translatesAutoresizingMaskIntoConstraints = false

        formatBtn.title = L10n.t("Formatuj jako Amiga…", "Format as Amiga…")
        formatBtn.bezelStyle = .rounded
        formatBtn.target = self
        formatBtn.action = #selector(onFormatClicked)
        formatBtn.translatesAutoresizingMaskIntoConstraints = false

        mountBtn.title = L10n.t("Podłącz i bootuj", "Attach & Boot")
        mountBtn.bezelStyle = .rounded
        mountBtn.keyEquivalent = "\r"
        mountBtn.target = self
        mountBtn.action = #selector(onMountClicked)
        mountBtn.translatesAutoresizingMaskIntoConstraints = false

        closeBtn.title = L10n.t("Zamknij", "Close")
        closeBtn.bezelStyle = .rounded
        closeBtn.keyEquivalent = "\u{1b}"
        closeBtn.target = self
        closeBtn.action = #selector(onClose)
        closeBtn.translatesAutoresizingMaskIntoConstraints = false

        for v in [title, sub, scroll, modeLbl, modeSegment, fsLbl, floppyFsPopup, volLbl, volumeField, statusLabel, refreshBtn, formatBtn, mountBtn, closeBtn] {
            root.addSubview(v)
        }

        NSLayoutConstraint.activate([
            title.topAnchor.constraint(equalTo: root.topAnchor, constant: 16),
            title.leadingAnchor.constraint(equalTo: root.leadingAnchor, constant: 18),
            title.trailingAnchor.constraint(equalTo: root.trailingAnchor, constant: -18),

            sub.topAnchor.constraint(equalTo: title.bottomAnchor, constant: 6),
            sub.leadingAnchor.constraint(equalTo: root.leadingAnchor, constant: 18),
            sub.trailingAnchor.constraint(equalTo: root.trailingAnchor, constant: -18),

            scroll.topAnchor.constraint(equalTo: sub.bottomAnchor, constant: 12),
            scroll.leadingAnchor.constraint(equalTo: root.leadingAnchor, constant: 18),
            scroll.trailingAnchor.constraint(equalTo: root.trailingAnchor, constant: -18),
            scroll.heightAnchor.constraint(equalToConstant: 130),

            modeLbl.topAnchor.constraint(equalTo: scroll.bottomAnchor, constant: 14),
            modeLbl.leadingAnchor.constraint(equalTo: root.leadingAnchor, constant: 18),
            modeSegment.centerYAnchor.constraint(equalTo: modeLbl.centerYAnchor),
            modeSegment.leadingAnchor.constraint(equalTo: modeLbl.trailingAnchor, constant: 10),

            fsLbl.topAnchor.constraint(equalTo: modeLbl.bottomAnchor, constant: 12),
            fsLbl.leadingAnchor.constraint(equalTo: root.leadingAnchor, constant: 18),
            floppyFsPopup.centerYAnchor.constraint(equalTo: fsLbl.centerYAnchor),
            floppyFsPopup.leadingAnchor.constraint(equalTo: modeSegment.leadingAnchor),
            floppyFsPopup.widthAnchor.constraint(equalToConstant: 130),

            volLbl.centerYAnchor.constraint(equalTo: fsLbl.centerYAnchor),
            volLbl.leadingAnchor.constraint(equalTo: floppyFsPopup.trailingAnchor, constant: 14),
            volumeField.centerYAnchor.constraint(equalTo: fsLbl.centerYAnchor),
            volumeField.leadingAnchor.constraint(equalTo: volLbl.trailingAnchor, constant: 8),
            volumeField.trailingAnchor.constraint(equalTo: root.trailingAnchor, constant: -18),

            statusLabel.topAnchor.constraint(equalTo: fsLbl.bottomAnchor, constant: 12),
            statusLabel.leadingAnchor.constraint(equalTo: root.leadingAnchor, constant: 18),
            statusLabel.trailingAnchor.constraint(equalTo: root.trailingAnchor, constant: -18),

            refreshBtn.bottomAnchor.constraint(equalTo: root.bottomAnchor, constant: -16),
            refreshBtn.leadingAnchor.constraint(equalTo: root.leadingAnchor, constant: 18),

            closeBtn.bottomAnchor.constraint(equalTo: root.bottomAnchor, constant: -16),
            closeBtn.trailingAnchor.constraint(equalTo: root.trailingAnchor, constant: -18),

            mountBtn.bottomAnchor.constraint(equalTo: root.bottomAnchor, constant: -16),
            mountBtn.trailingAnchor.constraint(equalTo: closeBtn.leadingAnchor, constant: -8),

            formatBtn.bottomAnchor.constraint(equalTo: root.bottomAnchor, constant: -16),
            formatBtn.trailingAnchor.constraint(equalTo: mountBtn.leadingAnchor, constant: -8)
        ])

        refreshDevices()
    }

    @objc private func onRefresh() {
        refreshDevices()
    }

    @objc private func onModeChanged() {
        updateControls()
    }

    @objc private func onClose() {
        dismiss(nil)
    }

    private func selectedDevice() -> SdCardDeviceInfo? {
        let row = tableView.selectedRow
        guard row >= 0 && row < devices.count else { return nil }
        return devices[row]
    }

    private func updateControls() {
        let dev = selectedDevice()
        let hasSel = (dev != nil)
        formatBtn.isEnabled = hasSel && (dev?.isWritable ?? false)
        mountBtn.isEnabled = hasSel
        let isFloppy = (modeSegment.selectedSegment == 1)
        floppyFsPopup.isEnabled = isFloppy
        if !isFloppy {
            floppyFsPopup.selectItem(at: 0)
        }
    }

    private func refreshDevices() {
        statusLabel.stringValue = L10n.t("Skanowanie zewnętrznych kart SD / USB…", "Scanning external SD / USB media…")
        DispatchQueue.global(qos: .userInitiated).async {
            let found = Self.scanExternalPhysicalDisks()
            DispatchQueue.main.async {
                self.devices = found
                self.tableView.reloadData()
                if !found.isEmpty {
                    self.tableView.selectRowIndexes(IndexSet(integer: 0), byExtendingSelection: false)
                    if found[0].isSmallCard {
                        self.modeSegment.selectedSegment = 1
                    } else {
                        self.modeSegment.selectedSegment = 0
                    }
                    self.statusLabel.stringValue = L10n.t("Znaleziono nośniki: \(found.count)", "Found media: \(found.count)")
                } else {
                    self.statusLabel.stringValue = L10n.t("Brak podłączonych zewnętrznych kart SD / nośników USB.", "No external SD cards / USB media detected.")
                }
                self.updateControls()
            }
        }
    }

    @objc private func onFormatClicked() {
        guard let dev = selectedDevice() else { return }
        let isFloppy = (modeSegment.selectedSegment == 1)
        let modeDesc = isFloppy
            ? (floppyFsPopup.indexOfSelectedItem == 1 ? L10n.t("Dyskietka 880 KB (OFS)", "880 KB Floppy (OFS)") : L10n.t("Dyskietka 880 KB (FFS)", "880 KB Floppy (FFS)"))
            : L10n.t("Dysk twardy Amigi (RDB + FFS, bootowalny)", "Amiga Hard Drive (RDB + FFS, bootable)")

        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = L10n.t("Sformatować kartę \(dev.bsdName)?", "Format \(dev.bsdName)?")
        alert.informativeText = L10n.t(
            "Nośnik: \(dev.displayName) (\(dev.formattedSize))\nTryb: \(modeDesc)\n\nWszystkie dotychczasowe dane na tej karcie zostaną bezpowrotnie usunięte.",
            "Medium: \(dev.displayName) (\(dev.formattedSize))\nMode: \(modeDesc)\n\nAll existing data on this card will be permanently erased."
        )
        alert.addButton(withTitle: L10n.t("Formatuj", "Format"))
        alert.addButton(withTitle: L10n.t("Anuluj", "Cancel"))
        guard alert.runModal() == .alertFirstButtonReturn else { return }

        let vol = volumeField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
        let volName = vol.isEmpty ? "AmigaSD" : vol
        let fmtMode: Int32 = isFloppy ? (floppyFsPopup.indexOfSelectedItem == 1 ? 0 : 1) : 2

        statusLabel.stringValue = L10n.t("Odmontowywanie i formatowanie \(dev.bsdName)…", "Unmounting & formatting \(dev.bsdName)…")
        formatBtn.isEnabled = false
        mountBtn.isEnabled = false

        DispatchQueue.global(qos: .userInitiated).async {
            let unmounted = Self.unmountDisk(bsdName: dev.bsdName)
            var ok: Int32 = 0
            if unmounted {
                ok = volName.withCString { vPtr in
                    dev.rawPath.withCString { pPtr in
                        amiga_format_amiga_media(pPtr, fmtMode, vPtr)
                    }
                }
            }
            DispatchQueue.main.async {
                self.updateControls()
                if ok != 0 {
                    self.statusLabel.stringValue = L10n.t("Sformatowano pomyślnie jako „\(volName)”.", "Formatted successfully as \"\(volName)\".")
                } else {
                    self.statusLabel.stringValue = L10n.t("Błąd formatowania \(dev.bsdName) (sprawdź uprawnienia do dysku).", "Failed to format \(dev.bsdName) (check disk permissions).")
                }
            }
        }
    }

    @objc private func onMountClicked() {
        guard let dev = selectedDevice() else { return }
        let isFloppy = (modeSegment.selectedSegment == 1)
        statusLabel.stringValue = L10n.t("Odmontowywanie \(dev.bsdName) w macOS…", "Unmounting \(dev.bsdName) in macOS…")
        mountBtn.isEnabled = false

        DispatchQueue.global(qos: .userInitiated).async {
            _ = Self.unmountDisk(bsdName: dev.bsdName)
            DispatchQueue.main.async {
                self.dismiss(nil)
                if isFloppy {
                    self.onAttachAsFloppy?(dev.rawPath)
                } else {
                    self.onAttachAsHardDrive?(dev.rawPath)
                }
            }
        }
    }

    // MARK: - NSTableViewDataSource / Delegate

    func numberOfRows(in tableView: NSTableView) -> Int {
        devices.count
    }

    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        let dev = devices[row]
        let cell = NSTableCellView()
        let title = NSTextField(labelWithString: "\(dev.displayName)  (/dev/\(dev.bsdName)) • \(dev.formattedSize)\(dev.isWritable ? "" : " [RO]")")
        title.font = .systemFont(ofSize: 12, weight: .medium)
        title.lineBreakMode = .byTruncatingMiddle
        title.translatesAutoresizingMaskIntoConstraints = false
        cell.addSubview(title)
        NSLayoutConstraint.activate([
            title.leadingAnchor.constraint(equalTo: cell.leadingAnchor, constant: 8),
            title.trailingAnchor.constraint(equalTo: cell.trailingAnchor, constant: -8),
            title.centerYAnchor.constraint(equalTo: cell.centerYAnchor)
        ])
        return cell
    }

    func tableViewSelectionDidChange(_ notification: Notification) {
        if let dev = selectedDevice(), dev.isSmallCard {
            modeSegment.selectedSegment = 1
        } else if selectedDevice() != nil {
            modeSegment.selectedSegment = 0
        }
        updateControls()
    }

    // MARK: - macOS Disk Discovery

    private static func unmountDisk(bsdName: String) -> Bool {
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/usr/sbin/diskutil")
        p.arguments = ["unmountDisk", "/dev/\(bsdName)"]
        p.standardOutput = Pipe()
        p.standardError = Pipe()
        do {
            try p.run()
            p.waitUntilExit()
            return p.terminationStatus == 0
        } catch {
            return false
        }
    }

    private static func scanExternalPhysicalDisks() -> [SdCardDeviceInfo] {
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/usr/sbin/diskutil")
        p.arguments = ["list", "-plist", "external", "physical"]
        let pipe = Pipe()
        p.standardOutput = pipe
        p.standardError = Pipe()
        let data: Data
        do {
            try p.run()
            data = pipe.fileHandleForReading.readDataToEndOfFile()
            p.waitUntilExit()
        } catch {
            return []
        }
        guard let plist = try? PropertyListSerialization.propertyList(from: data, options: [], format: nil) as? [String: Any],
              let wholeDisks = plist["WholeDisks"] as? [String] else {
            return []
        }

        var results: [SdCardDeviceInfo] = []
        for bsd in wholeDisks {
            if let info = inspectDisk(bsdName: bsd) {
                results.append(info)
            }
        }
        return results
    }

    private static func inspectDisk(bsdName: String) -> SdCardDeviceInfo? {
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/usr/sbin/diskutil")
        p.arguments = ["info", "-plist", "/dev/\(bsdName)"]
        let pipe = Pipe()
        p.standardOutput = pipe
        p.standardError = Pipe()
        let data: Data
        do {
            try p.run()
            data = pipe.fileHandleForReading.readDataToEndOfFile()
            p.waitUntilExit()
        } catch {
            return nil
        }
        guard let dict = try? PropertyListSerialization.propertyList(from: data, options: [], format: nil) as? [String: Any] else {
            return nil
        }
        // Exclude optical drives (CD/DVD/BD)
        if let optical = dict["OpticalMediaType"] as? String, !optical.isEmpty {
            return nil
        }
        if let bus = dict["BusProtocol"] as? String, bus.lowercased().contains("optical") {
            return nil
        }
        let size = (dict["TotalSize"] as? NSNumber)?.uint64Value ?? (dict["Size"] as? NSNumber)?.uint64Value ?? 0
        guard size >= 512 * 1024 else { return nil }
        let name = (dict["MediaName"] as? String)?.trimmingCharacters(in: .whitespacesAndNewlines)
        let vol = (dict["VolumeName"] as? String)?.trimmingCharacters(in: .whitespacesAndNewlines)
        let display = [name, vol].compactMap { $0 }.filter { !$0.isEmpty }.joined(separator: " — ")
        let writable = (dict["WritableMedia"] as? Bool) ?? true
        return SdCardDeviceInfo(
            bsdName: bsdName,
            rawPath: "/dev/r\(bsdName)",
            displayName: display.isEmpty ? "SD / USB" : display,
            sizeBytes: size,
            isWritable: writable
        )
    }
}
