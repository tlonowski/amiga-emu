import AppKit
import IOKit

protocol RightDiskBrowserDelegate: AnyObject {
    func diskBrowserDidSelectDisk(_ path: String, unit: Int, resetMachine: Bool)
    func diskBrowserDidSelectDiskSet(_ paths: [String], resetMachine: Bool)
    func diskBrowserDidSelectSnapshot(_ path: String)
    func diskBrowserDidSelectWHDLoad(_ path: String)
    func diskBrowserDidSelectCDImage(_ path: String)
    func diskBrowserDidEjectCD()
    func diskBrowserDidRequestPickCD()
    func diskBrowserDidSelectMountedISO(path: String?, volumeName: String?)
    func diskBrowserDidRequestBlankDisk(unit: Int)
    func diskBrowserDidDeleteDiskImage(_ path: String)
}

private final class DiskTreeNode {
    let name: String
    let path: String?
    var children: [DiskTreeNode]

    var isFolder: Bool { path == nil }
    var isSnapshot: Bool {
        guard let p = path?.lowercased() else { return false }
        return p.hasSuffix(".arf")
    }
    var isWHDLoad: Bool {
        guard let p = path?.lowercased() else { return false }
        return p.hasSuffix(".lha") || p.hasSuffix(".lzh")
    }
    var isCDImage: Bool {
        guard let p = path?.lowercased() else { return false }
        return p.hasSuffix(".cue") || p.hasSuffix(".iso")
    }

    /// If this folder directly contains 1..4 floppy images (and no subfolders or .arf/.lha packages), returns their sorted paths.
    var autoMountDiskPaths: [String]? {
        guard isFolder, !children.isEmpty, children.count <= 4 else { return nil }
        if name.lowercased() == "saves" || name.lowercased() == "whdload" || name.lowercased() == "cd" { return nil }
        let paths = children.compactMap { $0.path }
        guard paths.count == children.count else { return nil }
        if paths.contains(where: {
            let l = $0.lowercased()
            return l.hasSuffix(".arf") || l.hasSuffix(".lha") || l.hasSuffix(".lzh") || l.hasSuffix(".cue") || l.hasSuffix(".iso")
        }) { return nil }
        return paths
    }

    init(name: String, path: String? = nil, children: [DiskTreeNode] = []) {
        self.name = name
        self.path = path
        self.children = children
    }
}

final class RightDiskBrowserViewController: NSViewController, NSOutlineViewDataSource, NSOutlineViewDelegate, NSSearchFieldDelegate, NSMenuDelegate {
    weak var delegate: RightDiskBrowserDelegate?

    private var allItems: [DiskImageItem] = []
    private var rootNodes: [DiskTreeNode] = []

    private let searchField = NSSearchField()
    private let outlineView = NSOutlineView()
    private let unitPopup = NSPopUpButton()
    private var headerLabel: NSTextField!
    private var blankBtn: NSButton!
    private var refreshBtn: NSButton!
    private var insertBtn: NSButton!
    private var bootBtn: NSButton!

    private var atapiCDPath: String = ""
    private var mountedCDPath: String = ""
    private struct CDDriveEntry {
        let path: String
        let name: String
        let isMountedVolume: Bool
    }
    private var cdDriveEntries: [CDDriveEntry] = []
    private var cdStatusLabel: NSTextField!
    private var cdActivityDot: NSView!
    private var cdLastActive = false
    private var cdPickBtn: NSButton!
    private var cdDevicesPopup: NSPopUpButton!
    private var cdEjectBtn: NSButton!

    override func loadView() {
        let root = MonokaiTheme.makePanelView()
        self.view = root

        headerLabel = NSTextField(labelWithString: L10n.t("OBRAZY DYSKÓW", "DISK IMAGES"))
        let header = headerLabel!
        header.font = .systemFont(ofSize: 11, weight: .semibold)
        header.textColor = MonokaiTheme.yellow
        header.translatesAutoresizingMaskIntoConstraints = false

        blankBtn = NSButton(title: L10n.t("+ Pusty", "+ Blank"), target: self, action: #selector(onBlankClicked))
        blankBtn.bezelStyle = .inline
        blankBtn.controlSize = .small
        blankBtn.toolTip = L10n.t("Utwórz nowy pusty dysk .adf (880 KB OFS)", "Create a new blank .adf disk (880 KB OFS)")
        blankBtn.translatesAutoresizingMaskIntoConstraints = false

        refreshBtn = NSButton(image: NSImage(systemSymbolName: "arrow.clockwise", accessibilityDescription: L10n.t("Odśwież", "Refresh"))!, target: self, action: #selector(reloadLibrary))
        refreshBtn.bezelStyle = .inline
        refreshBtn.controlSize = .small
        refreshBtn.translatesAutoresizingMaskIntoConstraints = false

        searchField.placeholderString = L10n.t("Szukaj obrazu...", "Search disk image...")
        searchField.delegate = self
        searchField.translatesAutoresizingMaskIntoConstraints = false

        let col = NSTableColumn(identifier: NSUserInterfaceItemIdentifier("disk"))
        col.width = 240
        col.resizingMask = .autoresizingMask
        outlineView.addTableColumn(col)
        outlineView.outlineTableColumn = col
        outlineView.columnAutoresizingStyle = .uniformColumnAutoresizingStyle
        outlineView.headerView = nil
        outlineView.backgroundColor = .clear
        outlineView.rowHeight = 24
        outlineView.indentationPerLevel = 14
        outlineView.dataSource = self
        outlineView.delegate = self
        outlineView.target = self
        outlineView.doubleAction = #selector(onDoubleClick)
        let ctxMenu = NSMenu()
        ctxMenu.delegate = self
        outlineView.menu = ctxMenu

        let scroll = NSScrollView()
        scroll.drawsBackground = false
        scroll.hasVerticalScroller = true
        scroll.documentView = outlineView
        scroll.translatesAutoresizingMaskIntoConstraints = false

        unitPopup.addItem(withTitle: "DF0:")
        unitPopup.lastItem?.tag = 0
        unitPopup.controlSize = .small
        unitPopup.translatesAutoresizingMaskIntoConstraints = false

        insertBtn = NSButton(title: L10n.t("Włóż", "Insert"), target: self, action: #selector(onInsertClicked))
        insertBtn.bezelStyle = .rounded
        insertBtn.controlSize = .regular
        insertBtn.translatesAutoresizingMaskIntoConstraints = false

        bootBtn = NSButton(title: L10n.t("Bootuj", "Boot"), target: self, action: #selector(onBootClicked))
        bootBtn.bezelStyle = .rounded
        bootBtn.controlSize = .regular
        bootBtn.toolTip = L10n.t("Włóż wybrany obraz do DF0: i zrestartuj Amigę", "Insert selected image into DF0: and reset Amiga")
        bootBtn.translatesAutoresizingMaskIntoConstraints = false

        let cdSep = NSBox()
        cdSep.boxType = .separator
        cdSep.translatesAutoresizingMaskIntoConstraints = false

        cdActivityDot = NSView()
        cdActivityDot.wantsLayer = true
        cdActivityDot.layer?.cornerRadius = 3
        cdActivityDot.layer?.backgroundColor = NSColor(white: 0.25, alpha: 1.0).cgColor
        cdActivityDot.translatesAutoresizingMaskIntoConstraints = false

        cdStatusLabel = NSTextField(labelWithString: "")
        cdStatusLabel.font = .systemFont(ofSize: 11, weight: .medium)
        cdStatusLabel.textColor = MonokaiTheme.text.withAlphaComponent(0.75)
        cdStatusLabel.lineBreakMode = .byTruncatingMiddle
        cdStatusLabel.translatesAutoresizingMaskIntoConstraints = false

        let cdRefreshBtn = NSButton(title: "↻", target: self, action: #selector(onRefreshCDDrivesClicked))
        cdRefreshBtn.bezelStyle = .inline
        cdRefreshBtn.controlSize = .mini
        cdRefreshBtn.toolTip = L10n.t("Odśwież napędy CD USB i wolumeny", "Refresh USB CD drives and volumes")
        cdRefreshBtn.translatesAutoresizingMaskIntoConstraints = false

        cdPickBtn = NSButton(title: L10n.t("+ .iso/.cue", "+ .iso/.cue"), target: self, action: #selector(onPickCDClicked))
        cdPickBtn.bezelStyle = .rounded
        cdPickBtn.controlSize = .small
        cdPickBtn.translatesAutoresizingMaskIntoConstraints = false

        cdDevicesPopup = NSPopUpButton(frame: .zero, pullsDown: true)
        cdDevicesPopup.controlSize = .small
        cdDevicesPopup.translatesAutoresizingMaskIntoConstraints = false
        cdDevicesPopup.target = self
        cdDevicesPopup.action = #selector(onCDDeviceSelected(_:))

        cdEjectBtn = NSButton(title: L10n.t("Wysuń", "Eject"), target: self, action: #selector(onEjectCDClicked))
        cdEjectBtn.bezelStyle = .rounded
        cdEjectBtn.controlSize = .small
        cdEjectBtn.translatesAutoresizingMaskIntoConstraints = false

        root.addSubview(header)
        root.addSubview(blankBtn)
        root.addSubview(refreshBtn)
        root.addSubview(searchField)
        root.addSubview(scroll)
        root.addSubview(unitPopup)
        root.addSubview(insertBtn)
        root.addSubview(bootBtn)
        root.addSubview(cdSep)
        root.addSubview(cdActivityDot)
        root.addSubview(cdStatusLabel)
        root.addSubview(cdRefreshBtn)
        root.addSubview(cdPickBtn)
        root.addSubview(cdDevicesPopup)
        root.addSubview(cdEjectBtn)

        NSLayoutConstraint.activate([
            header.topAnchor.constraint(equalTo: root.safeAreaLayoutGuide.topAnchor, constant: 10),
            header.leadingAnchor.constraint(equalTo: root.leadingAnchor, constant: 12),

            refreshBtn.centerYAnchor.constraint(equalTo: header.centerYAnchor),
            refreshBtn.trailingAnchor.constraint(equalTo: root.trailingAnchor, constant: -10),

            blankBtn.centerYAnchor.constraint(equalTo: header.centerYAnchor),
            blankBtn.trailingAnchor.constraint(equalTo: refreshBtn.leadingAnchor, constant: -6),

            searchField.topAnchor.constraint(equalTo: header.bottomAnchor, constant: 8),
            searchField.leadingAnchor.constraint(equalTo: root.leadingAnchor, constant: 10),
            searchField.trailingAnchor.constraint(equalTo: root.trailingAnchor, constant: -10),

            scroll.topAnchor.constraint(equalTo: searchField.bottomAnchor, constant: 8),
            scroll.leadingAnchor.constraint(equalTo: root.leadingAnchor),
            scroll.trailingAnchor.constraint(equalTo: root.trailingAnchor),
            scroll.bottomAnchor.constraint(equalTo: insertBtn.topAnchor, constant: -10),

            unitPopup.leadingAnchor.constraint(equalTo: root.leadingAnchor, constant: 10),
            unitPopup.centerYAnchor.constraint(equalTo: insertBtn.centerYAnchor),
            unitPopup.widthAnchor.constraint(equalToConstant: 64),

            insertBtn.leadingAnchor.constraint(equalTo: unitPopup.trailingAnchor, constant: 6),
            insertBtn.bottomAnchor.constraint(equalTo: cdSep.topAnchor, constant: -10),

            bootBtn.leadingAnchor.constraint(equalTo: insertBtn.trailingAnchor, constant: 6),
            bootBtn.trailingAnchor.constraint(equalTo: root.trailingAnchor, constant: -10),
            bootBtn.centerYAnchor.constraint(equalTo: insertBtn.centerYAnchor),
            bootBtn.widthAnchor.constraint(equalTo: insertBtn.widthAnchor),

            cdSep.leadingAnchor.constraint(equalTo: root.leadingAnchor, constant: 10),
            cdSep.trailingAnchor.constraint(equalTo: root.trailingAnchor, constant: -10),
            cdSep.bottomAnchor.constraint(equalTo: cdStatusLabel.topAnchor, constant: -8),

            cdActivityDot.leadingAnchor.constraint(equalTo: root.leadingAnchor, constant: 10),
            cdActivityDot.centerYAnchor.constraint(equalTo: cdStatusLabel.centerYAnchor),
            cdActivityDot.widthAnchor.constraint(equalToConstant: 12),
            cdActivityDot.heightAnchor.constraint(equalToConstant: 6),

            cdStatusLabel.leadingAnchor.constraint(equalTo: cdActivityDot.trailingAnchor, constant: 6),
            cdStatusLabel.trailingAnchor.constraint(lessThanOrEqualTo: cdRefreshBtn.leadingAnchor, constant: -6),
            cdStatusLabel.bottomAnchor.constraint(equalTo: cdPickBtn.topAnchor, constant: -6),

            cdRefreshBtn.trailingAnchor.constraint(equalTo: root.trailingAnchor, constant: -10),
            cdRefreshBtn.centerYAnchor.constraint(equalTo: cdStatusLabel.centerYAnchor),

            cdPickBtn.leadingAnchor.constraint(equalTo: root.leadingAnchor, constant: 10),
            cdPickBtn.bottomAnchor.constraint(equalTo: root.safeAreaLayoutGuide.bottomAnchor, constant: -10),

            cdDevicesPopup.leadingAnchor.constraint(equalTo: cdPickBtn.trailingAnchor, constant: 6),
            cdDevicesPopup.centerYAnchor.constraint(equalTo: cdPickBtn.centerYAnchor),

            cdEjectBtn.leadingAnchor.constraint(greaterThanOrEqualTo: cdDevicesPopup.trailingAnchor, constant: 6),
            cdEjectBtn.trailingAnchor.constraint(equalTo: root.trailingAnchor, constant: -10),
            cdEjectBtn.centerYAnchor.constraint(equalTo: cdPickBtn.centerYAnchor)
        ])

        refreshCDUI()
        reloadLibrary()
    }

    func updateAvailableUnits(_ units: [Int]) {
        let prev = unitPopup.selectedTag()
        unitPopup.removeAllItems()
        for u in units {
            unitPopup.addItem(withTitle: "DF\(u):")
            unitPopup.lastItem?.tag = u
        }
        if !unitPopup.selectItem(withTag: prev), unitPopup.numberOfItems > 0 {
            unitPopup.selectItem(at: 0)
        }
    }

    @objc func reloadLibrary() {
        allItems = DiskLibrary.scanImages()
        applyFilter()
        refreshCDUI()
    }

    func expandSavesFolder() {
        if let savesNode = rootNodes.first(where: { $0.isFolder && $0.name.lowercased() == "saves" }) {
            outlineView.expandItem(savesNode)
        }
    }

    func refreshLocalization() {
        guard isViewLoaded else { return }
        headerLabel?.stringValue = L10n.t("OBRAZY DYSKÓW", "DISK IMAGES")
        blankBtn?.title = L10n.t("+ Pusty", "+ Blank")
        blankBtn?.toolTip = L10n.t("Utwórz nowy pusty dysk .adf (880 KB OFS)", "Create a new blank .adf disk (880 KB OFS)")
        searchField.placeholderString = L10n.t("Szukaj obrazu...", "Search disk image...")
        insertBtn?.title = L10n.t("Włóż", "Insert")
        bootBtn?.title = L10n.t("Bootuj", "Boot")
        bootBtn?.toolTip = L10n.t("Włóż wybrany obraz do DF0: i zrestartuj Amigę", "Insert selected image into DF0: and reset Amiga")
        cdPickBtn?.title = L10n.t("+ .iso/.cue", "+ .iso/.cue")
        cdEjectBtn?.title = L10n.t("Wysuń", "Eject")
        refreshCDUI()
    }

    func setAtapiCDPath(_ path: String) {
        atapiCDPath = path
        if isViewLoaded { refreshCDUI() }
    }

    func setMountedCDPath(_ path: String) {
        mountedCDPath = path
        if isViewLoaded { refreshCDUI() }
    }

    func updateCDActivity(active: Bool) {
        guard isViewLoaded, active != cdLastActive else { return }
        cdLastActive = active
        cdActivityDot.layer?.backgroundColor = active
            ? NSColor(red: 1.0, green: 0.25, blue: 0.14, alpha: 1.0).cgColor
            : NSColor(white: 0.25, alpha: 1.0).cgColor
    }

    private func refreshCDUI() {
        var entries: [CDDriveEntry] = []
        var seenBSD = Set<String>()
        for className in ["IOCDMedia", "IODVDMedia", "IOBDMedia"] {
            guard let matching = IOServiceMatching(className) else { continue }
            var iter: io_iterator_t = 0
            guard IOServiceGetMatchingServices(kIOMainPortDefault, matching, &iter) == KERN_SUCCESS else { continue }
            defer { IOObjectRelease(iter) }
            while case let service = IOIteratorNext(iter), service != 0 {
                defer { IOObjectRelease(service) }
                if let bsdCF = IORegistryEntryCreateCFProperty(service, "BSD Name" as CFString, kCFAllocatorDefault, 0)?.takeRetainedValue() as? String,
                   !bsdCF.isEmpty,
                   !seenBSD.contains(bsdCF) {
                    seenBSD.insert(bsdCF)
                    entries.append(CDDriveEntry(path: "/dev/r\(bsdCF)", name: "USB CD (/dev/r\(bsdCF))", isMountedVolume: false))
                }
            }
        }
        let fm = FileManager.default
        let keys: [URLResourceKey] = [.volumeNameKey, .volumeIsReadOnlyKey]
        if let urls = fm.mountedVolumeURLs(includingResourceValuesForKeys: keys, options: [.skipHiddenVolumes]) {
            for url in urls {
                guard url.path.hasPrefix("/Volumes/") else { continue }
                guard let vals = try? url.resourceValues(forKeys: Set(keys)),
                      vals.volumeIsReadOnly == true else { continue }
                let name = vals.volumeName ?? url.lastPathComponent
                entries.append(CDDriveEntry(path: url.path, name: name, isMountedVolume: true))
            }
        }
        let cdRoot = URL(fileURLWithPath: AmigaPaths.appRoot).appendingPathComponent("CD", isDirectory: true)
        if let en = fm.enumerator(at: cdRoot, includingPropertiesForKeys: [.isRegularFileKey], options: [.skipsHiddenFiles]) {
            var localImgs: [CDDriveEntry] = []
            for case let url as URL in en {
                let ext = url.pathExtension.lowercased()
                guard ext == "cue" || ext == "iso" else { continue }
                localImgs.append(CDDriveEntry(path: url.path, name: url.lastPathComponent, isMountedVolume: false))
            }
            localImgs.sort { $0.name.localizedCaseInsensitiveCompare($1.name) == .orderedAscending }
            entries.append(contentsOf: localImgs)
        }
        cdDriveEntries = entries

        cdDevicesPopup.removeAllItems()
        cdDevicesPopup.addItem(withTitle: L10n.t("Napędy", "Drives"))
        if entries.isEmpty {
            let item = NSMenuItem(title: L10n.t("(brak napędów USB / wolumenów)", "(no USB drives / volumes)"), action: nil, keyEquivalent: "")
            item.isEnabled = false
            cdDevicesPopup.menu?.addItem(item)
        } else {
            for (idx, entry) in entries.enumerated() {
                let item = NSMenuItem(title: entry.name, action: nil, keyEquivalent: "")
                item.tag = idx
                cdDevicesPopup.menu?.addItem(item)
            }
        }

        if !atapiCDPath.isEmpty {
            let name = URL(fileURLWithPath: atapiCDPath).lastPathComponent
            cdStatusLabel.stringValue = "CD: \(name)"
            cdStatusLabel.textColor = MonokaiTheme.cyan
            cdEjectBtn.isEnabled = true
        } else if !mountedCDPath.isEmpty {
            let name = URL(fileURLWithPath: mountedCDPath).lastPathComponent
            cdStatusLabel.stringValue = "CD0: \(name)"
            cdStatusLabel.textColor = MonokaiTheme.cyan
            cdEjectBtn.isEnabled = true
        } else {
            cdStatusLabel.stringValue = L10n.t("CD-ROM: (pusty)", "CD-ROM: (empty)")
            cdStatusLabel.textColor = MonokaiTheme.text.withAlphaComponent(0.65)
            cdEjectBtn.isEnabled = false
        }
    }

    @objc private func onRefreshCDDrivesClicked() {
        refreshCDUI()
    }

    @objc private func onPickCDClicked() {
        delegate?.diskBrowserDidRequestPickCD()
    }

    @objc private func onEjectCDClicked() {
        if !atapiCDPath.isEmpty {
            atapiCDPath = ""
            delegate?.diskBrowserDidEjectCD()
        }
        if !mountedCDPath.isEmpty {
            mountedCDPath = ""
            delegate?.diskBrowserDidSelectMountedISO(path: nil, volumeName: nil)
        }
        refreshCDUI()
    }

    @objc private func onCDDeviceSelected(_ sender: NSPopUpButton) {
        guard let item = sender.selectedItem else { return }
        let idx = item.tag
        guard idx >= 0, idx < cdDriveEntries.count else { return }
        let entry = cdDriveEntries[idx]
        if entry.isMountedVolume {
            delegate?.diskBrowserDidSelectMountedISO(path: entry.path, volumeName: entry.name)
        } else {
            delegate?.diskBrowserDidSelectCDImage(entry.path)
        }
    }

    private func buildTree(from items: [DiskImageItem]) -> [DiskTreeNode] {
        let root = DiskTreeNode(name: "")
        let prefix = DiskLibrary.rootPath.hasSuffix("/") ? DiskLibrary.rootPath : (DiskLibrary.rootPath + "/")
        let whdPrefix = AmigaPaths.whdloadDirectoryPath.hasSuffix("/") ? AmigaPaths.whdloadDirectoryPath : (AmigaPaths.whdloadDirectoryPath + "/")

        for item in items {
            let rel: String
            if item.path.hasPrefix(prefix) {
                rel = String(item.path.dropFirst(prefix.count))
            } else if item.path.hasPrefix(whdPrefix) {
                rel = "WHDLoad/" + String(item.path.dropFirst(whdPrefix.count))
            } else {
                rel = "\(item.category)/\(item.name)"
            }
            let parts = rel.split(separator: "/").map(String.init)
            var current = root
            if parts.count > 1 {
                for folderName in parts.dropLast() {
                    if let existing = current.children.first(where: { $0.isFolder && $0.name == folderName }) {
                        current = existing
                    } else {
                        let folder = DiskTreeNode(name: folderName)
                        current.children.append(folder)
                        current = folder
                    }
                }
            }
            current.children.append(DiskTreeNode(name: item.name, path: item.path))
        }

        func sortRecursive(_ node: DiskTreeNode) {
            node.children.sort {
                if $0.isFolder != $1.isFolder { return $0.isFolder }
                return $0.name.localizedStandardCompare($1.name) == .orderedAscending
            }
            for child in node.children where child.isFolder {
                sortRecursive(child)
            }
        }
        sortRecursive(root)
        return root.children
    }

    private func applyFilter() {
        let q = searchField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
        let filtered: [DiskImageItem]
        if q.isEmpty {
            filtered = allItems
        } else {
            filtered = allItems.filter {
                $0.name.localizedCaseInsensitiveContains(q) || $0.path.localizedCaseInsensitiveContains(q)
            }
        }
        rootNodes = buildTree(from: filtered)
        outlineView.reloadData()
        if !q.isEmpty {
            outlineView.expandItem(nil, expandChildren: true)
        }
        outlineView.sizeLastColumnToFit()
    }

    func controlTextDidChange(_ obj: Notification) {
        applyFilter()
    }

    private func selectedNode() -> DiskTreeNode? {
        let row = outlineView.selectedRow
        guard row >= 0 else { return nil }
        return outlineView.item(atRow: row) as? DiskTreeNode
    }

    private func selectedDiskPath() -> String? {
        return selectedNode()?.path
    }

    @objc private func onDoubleClick() {
        let row = outlineView.clickedRow >= 0 ? outlineView.clickedRow : outlineView.selectedRow
        guard row >= 0, let node = outlineView.item(atRow: row) as? DiskTreeNode else { return }
        if node.isFolder {
            if let paths = node.autoMountDiskPaths {
                outlineView.expandItem(node)
                delegate?.diskBrowserDidSelectDiskSet(paths, resetMachine: false)
            } else if outlineView.isItemExpanded(node) {
                outlineView.collapseItem(node)
            } else {
                outlineView.expandItem(node)
            }
        } else if let path = node.path {
            if node.isSnapshot {
                delegate?.diskBrowserDidSelectSnapshot(path)
            } else if node.isWHDLoad {
                delegate?.diskBrowserDidSelectWHDLoad(path)
            } else if node.isCDImage {
                delegate?.diskBrowserDidSelectCDImage(path)
            } else {
                delegate?.diskBrowserDidSelectDisk(path, unit: 0, resetMachine: false)
            }
        }
    }

    @objc private func onInsertClicked() {
        guard let node = selectedNode() else { return }
        if let paths = node.autoMountDiskPaths {
            delegate?.diskBrowserDidSelectDiskSet(paths, resetMachine: false)
        } else if let path = node.path {
            if node.isSnapshot {
                delegate?.diskBrowserDidSelectSnapshot(path)
            } else if node.isWHDLoad {
                delegate?.diskBrowserDidSelectWHDLoad(path)
            } else if node.isCDImage {
                delegate?.diskBrowserDidSelectCDImage(path)
            } else {
                let unit = max(0, unitPopup.selectedTag())
                delegate?.diskBrowserDidSelectDisk(path, unit: unit, resetMachine: false)
            }
        }
    }

    @objc private func onBootClicked() {
        guard let node = selectedNode() else { return }
        if let paths = node.autoMountDiskPaths {
            delegate?.diskBrowserDidSelectDiskSet(paths, resetMachine: true)
        } else if let path = node.path {
            if node.isSnapshot {
                delegate?.diskBrowserDidSelectSnapshot(path)
            } else if node.isWHDLoad {
                delegate?.diskBrowserDidSelectWHDLoad(path)
            } else if node.isCDImage {
                delegate?.diskBrowserDidSelectCDImage(path)
            } else {
                delegate?.diskBrowserDidSelectDisk(path, unit: 0, resetMachine: true)
            }
        }
    }

    @objc private func onBlankClicked() {
        let unit = max(0, unitPopup.selectedTag())
        delegate?.diskBrowserDidRequestBlankDisk(unit: unit)
    }

    // MARK: - NSOutlineViewDataSource & Delegate

    func outlineViewSelectionDidChange(_ notification: Notification) {
        guard let node = selectedNode(), let paths = node.autoMountDiskPaths else { return }
        if !outlineView.isItemExpanded(node) {
            outlineView.expandItem(node)
        }
        delegate?.diskBrowserDidSelectDiskSet(paths, resetMachine: false)
    }

    func outlineView(_ outlineView: NSOutlineView, numberOfChildrenOfItem item: Any?) -> Int {
        if let node = item as? DiskTreeNode {
            return node.children.count
        }
        return rootNodes.count
    }

    func outlineView(_ outlineView: NSOutlineView, child index: Int, ofItem item: Any?) -> Any {
        if let node = item as? DiskTreeNode {
            return node.children[index]
        }
        return rootNodes[index]
    }

    func outlineView(_ outlineView: NSOutlineView, isItemExpandable item: Any) -> Bool {
        guard let node = item as? DiskTreeNode else { return false }
        return node.isFolder && !node.children.isEmpty
    }

    func outlineView(_ outlineView: NSOutlineView, viewFor tableColumn: NSTableColumn?, item: Any) -> NSView? {
        guard let node = item as? DiskTreeNode else { return nil }
        let cell = NSTableCellView()

        let icon = NSImageView()
        let autoDisks = node.autoMountDiskPaths
        let isSavesFolder = node.isFolder && node.name.lowercased() == "saves"
        let symbolName: String
        let tintColor: NSColor
        if node.isFolder {
            if isSavesFolder {
                symbolName = "folder.fill.badge.gearshape"
                tintColor = MonokaiTheme.pink
            } else if autoDisks != nil {
                symbolName = "folder.fill.badge.plus"
                tintColor = MonokaiTheme.green
            } else {
                symbolName = "folder.fill"
                tintColor = MonokaiTheme.yellow
            }
        } else if node.isSnapshot {
            symbolName = "snowflake"
            tintColor = MonokaiTheme.pink
        } else if node.isWHDLoad {
            symbolName = "shippingbox.fill"
            tintColor = MonokaiTheme.orange
        } else if node.isCDImage {
            symbolName = "opticaldisc.fill"
            tintColor = MonokaiTheme.cyan
        } else {
            symbolName = "opticaldiscdrive"
            tintColor = MonokaiTheme.cyan
        }
        icon.image = NSImage(systemSymbolName: symbolName, accessibilityDescription: nil)
        icon.contentTintColor = tintColor
        icon.translatesAutoresizingMaskIntoConstraints = false

        let lowerName = node.name.lowercased()
        let isWhdSystemPkg = node.isWHDLoad && (
            lowerName.hasPrefix("whdload_usr") ||
            lowerName.hasPrefix("skick") ||
            lowerName.hasPrefix("installer")
        )
        let labelText: String
        if let autoDisks = autoDisks {
            labelText = "\(node.name) (\(autoDisks.count) ADF)"
        } else if node.isSnapshot {
            labelText = "\(node.name).arf"
        } else if node.isWHDLoad {
            labelText = isWhdSystemPkg ? "\(node.name).lha [sys]" : "\(node.name).lha"
        } else if node.isCDImage, let p = node.path {
            let ext = URL(fileURLWithPath: p).pathExtension.lowercased()
            labelText = "\(node.name).\(ext)"
        } else {
            labelText = node.name
        }
        let title = NSTextField(labelWithString: labelText)
        title.font = .systemFont(ofSize: 12, weight: node.isFolder ? .medium : .regular)
        title.textColor = isWhdSystemPkg ? MonokaiTheme.text.withAlphaComponent(0.55) : MonokaiTheme.text
        title.lineBreakMode = .byTruncatingTail
        title.translatesAutoresizingMaskIntoConstraints = false

        cell.addSubview(icon)
        cell.addSubview(title)

        let isFloppyImage = !node.isFolder && !node.isWHDLoad && !node.isCDImage && !node.isSnapshot
        if (node.isSnapshot || isFloppyImage), let itemPath = node.path {
            let delBtn = NSButton(title: "", target: self, action: #selector(onDeleteItemClicked(_:)))
            delBtn.isBordered = false
            delBtn.bezelStyle = .inline
            let symbol = node.isSnapshot ? "minus.circle.fill" : "trash"
            let tip = node.isSnapshot
                ? L10n.t("Usuń ten zapis (.arf)", "Delete this save (.arf)")
                : L10n.t("Przenieś obraz dyskietki do Kosza", "Move disk image to Trash")
            delBtn.image = NSImage(systemSymbolName: symbol, accessibilityDescription: tip)
            delBtn.imagePosition = .imageOnly
            delBtn.contentTintColor = (node.isSnapshot ? MonokaiTheme.pink : MonokaiTheme.orange).withAlphaComponent(0.75)
            delBtn.toolTip = tip
            delBtn.identifier = NSUserInterfaceItemIdentifier(itemPath)
            delBtn.translatesAutoresizingMaskIntoConstraints = false
            cell.addSubview(delBtn)

            NSLayoutConstraint.activate([
                icon.leadingAnchor.constraint(equalTo: cell.leadingAnchor, constant: 4),
                icon.centerYAnchor.constraint(equalTo: cell.centerYAnchor),
                icon.widthAnchor.constraint(equalToConstant: 15),
                icon.heightAnchor.constraint(equalToConstant: 15),

                title.leadingAnchor.constraint(equalTo: icon.trailingAnchor, constant: 6),
                title.trailingAnchor.constraint(equalTo: delBtn.leadingAnchor, constant: -4),
                title.centerYAnchor.constraint(equalTo: cell.centerYAnchor),

                delBtn.trailingAnchor.constraint(equalTo: cell.trailingAnchor, constant: -4),
                delBtn.centerYAnchor.constraint(equalTo: cell.centerYAnchor),
                delBtn.widthAnchor.constraint(equalToConstant: 16),
                delBtn.heightAnchor.constraint(equalToConstant: 16)
            ])
        } else {
            NSLayoutConstraint.activate([
                icon.leadingAnchor.constraint(equalTo: cell.leadingAnchor, constant: 4),
                icon.centerYAnchor.constraint(equalTo: cell.centerYAnchor),
                icon.widthAnchor.constraint(equalToConstant: 15),
                icon.heightAnchor.constraint(equalToConstant: 15),

                title.leadingAnchor.constraint(equalTo: icon.trailingAnchor, constant: 6),
                title.trailingAnchor.constraint(equalTo: cell.trailingAnchor, constant: -6),
                title.centerYAnchor.constraint(equalTo: cell.centerYAnchor)
            ])
        }
        return cell
    }

    // MARK: - Context Menu & Deletion

    func menuNeedsUpdate(_ menu: NSMenu) {
        menu.removeAllItems()
        let clickedRow = outlineView.clickedRow
        guard clickedRow >= 0, let node = outlineView.item(atRow: clickedRow) as? DiskTreeNode,
              !node.isFolder, let path = node.path else {
            return
        }
        let revealItem = NSMenuItem(
            title: L10n.t("Pokaż w Finderze", "Reveal in Finder"),
            action: #selector(onRevealInFinder(_:)),
            keyEquivalent: ""
        )
        revealItem.target = self
        revealItem.representedObject = path
        menu.addItem(revealItem)

        menu.addItem(NSMenuItem.separator())

        let deleteTitle = node.isSnapshot
            ? L10n.t("Usuń ten zapis (.arf)", "Delete this save (.arf)")
            : L10n.t("Przenieś do Kosza…", "Move to Trash…")
        let deleteItem = NSMenuItem(
            title: deleteTitle,
            action: #selector(onDeleteMenuItem(_:)),
            keyEquivalent: ""
        )
        deleteItem.target = self
        deleteItem.representedObject = path
        menu.addItem(deleteItem)
    }

    @objc private func onRevealInFinder(_ sender: NSMenuItem) {
        guard let path = sender.representedObject as? String, !path.isEmpty else { return }
        NSWorkspace.shared.activateFileViewerSelecting([URL(fileURLWithPath: path)])
    }

    @objc private func onDeleteMenuItem(_ sender: NSMenuItem) {
        guard let path = sender.representedObject as? String, !path.isEmpty else { return }
        deleteItem(at: path)
    }

    @objc private func onDeleteItemClicked(_ sender: NSButton) {
        guard let path = sender.identifier?.rawValue, !path.isEmpty else { return }
        deleteItem(at: path)
    }

    private func deleteItem(at path: String) {
        let url = URL(fileURLWithPath: path)
        let isSnapshot = url.pathExtension.lowercased() == "arf"
        if !isSnapshot {
            let alert = NSAlert()
            alert.alertStyle = .warning
            alert.messageText = L10n.t("Usunąć obraz dyskietki?", "Delete disk image?")
            alert.informativeText = L10n.t(
                "Plik „\(url.lastPathComponent)” zostanie przeniesiony do Kosza. Jeśli jest włożony do napędu, zostanie najpierw wysunięty.",
                "“\(url.lastPathComponent)” will be moved to Trash. If currently mounted, it will be ejected first."
            )
            alert.addButton(withTitle: L10n.t("Przenieś do Kosza", "Move to Trash"))
            alert.addButton(withTitle: L10n.t("Anuluj", "Cancel"))
            guard alert.runModal() == .alertFirstButtonReturn else { return }
        }
        delegate?.diskBrowserDidDeleteDiskImage(path)
        let fm = FileManager.default
        if (try? fm.trashItem(at: url, resultingItemURL: nil)) == nil {
            try? fm.removeItem(at: url)
        }
        reloadLibrary()
        if isSnapshot {
            expandSavesFolder()
        }
    }
}
