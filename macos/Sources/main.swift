import AppKit
import AmigaCore
import UniformTypeIdentifiers

private final class AmigaSlotLedView: NSView {
    private let coreLayer = CAGradientLayer()
    private let splitLine = CALayer()
    private let ledWidth: CGFloat
    private let ledHeight: CGFloat

    init(width: CGFloat = 18, height: CGFloat = 4.5) {
        self.ledWidth = width
        self.ledHeight = height
        super.init(frame: NSRect(x: 0, y: 0, width: width, height: height))
        wantsLayer = true
        layer?.masksToBounds = false
        layer?.cornerRadius = 0.8
        layer?.borderWidth = 0.75
        layer?.borderColor = NSColor(white: 0.04, alpha: 0.95).cgColor

        coreLayer.frame = NSRect(x: 0.75, y: 0.75, width: width - 1.5, height: height - 1.5)
        coreLayer.cornerRadius = 0.4
        coreLayer.startPoint = CGPoint(x: 0.0, y: 0.5)
        coreLayer.endPoint = CGPoint(x: 1.0, y: 0.5)
        coreLayer.locations = [0.0, 0.25, 0.5, 0.75, 1.0]
        layer?.addSublayer(coreLayer)

        splitLine.frame = NSRect(x: (width - 0.8) * 0.5, y: 0.75, width: 0.8, height: height - 1.5)
        splitLine.backgroundColor = NSColor(white: 0.0, alpha: 0.28).cgColor
        layer?.addSublayer(splitLine)
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    override var intrinsicContentSize: NSSize {
        return NSSize(width: ledWidth, height: ledHeight)
    }

    func setAppearance(edgeColor: NSColor, coreColor: NSColor, glowColor: NSColor, offColor: NSColor, isOn: Bool, glowStrength: Float = 1.0) {
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        if isOn {
            layer?.backgroundColor = edgeColor.cgColor
            coreLayer.colors = [
                edgeColor.cgColor,
                coreColor.cgColor,
                edgeColor.cgColor,
                coreColor.cgColor,
                edgeColor.cgColor
            ]
            splitLine.backgroundColor = NSColor(white: 0.0, alpha: 0.22).cgColor
            layer?.shadowColor = glowColor.cgColor
            layer?.shadowOffset = .zero
            layer?.shadowRadius = 6.0
            layer?.shadowOpacity = glowStrength
        } else {
            layer?.backgroundColor = offColor.cgColor
            let dim = offColor.blended(withFraction: 0.25, of: .black) ?? offColor
            coreLayer.colors = [dim.cgColor, offColor.cgColor, dim.cgColor, offColor.cgColor, dim.cgColor]
            splitLine.backgroundColor = NSColor(white: 0.0, alpha: 0.38).cgColor
            layer?.shadowColor = nil
            layer?.shadowRadius = 0
            layer?.shadowOpacity = 0
        }
        CATransaction.commit()
    }
}

private final class AmigaLedBarView: NSView {
    private let pwrDot = AmigaSlotLedView(width: 24, height: 6.5)
    private let dfDot = AmigaSlotLedView(width: 24, height: 6.5)
    private let hdDot = AmigaSlotLedView(width: 24, height: 6.5)
    private var lastState: UInt32 = 0xFFFF_FFFF

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        wantsLayer = true
        layer?.backgroundColor = NSColor(white: 0.12, alpha: 1.0).cgColor
        layer?.cornerRadius = 5
        layer?.borderWidth = 1
        layer?.borderColor = NSColor(white: 0.23, alpha: 1.0).cgColor

        let stack = NSStackView()
        stack.orientation = .horizontal
        stack.spacing = 8
        stack.alignment = .centerY
        stack.translatesAutoresizingMaskIntoConstraints = false
        addSubview(stack)

        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: leadingAnchor, constant: 10),
            stack.trailingAnchor.constraint(equalTo: trailingAnchor, constant: -10),
            stack.topAnchor.constraint(equalTo: topAnchor, constant: 3),
            stack.bottomAnchor.constraint(equalTo: bottomAnchor, constant: -3)
        ])

        pwrDot.translatesAutoresizingMaskIntoConstraints = false
        dfDot.translatesAutoresizingMaskIntoConstraints = false
        hdDot.translatesAutoresizingMaskIntoConstraints = false
        pwrDot.toolTip = "POWER"
        dfDot.toolTip = "F. DISK"
        hdDot.toolTip = "H. DISK / CD"

        stack.addArrangedSubview(pwrDot)
        stack.addArrangedSubview(dfDot)
        stack.addArrangedSubview(hdDot)

        update(state: 0x01)
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    override var intrinsicContentSize: NSSize {
        return NSSize(width: 108, height: 20)
    }

    func update(state: UInt32) {
        guard state != lastState else { return }
        lastState = state

        let pwrOn = (state & 0x01) != 0
        let filterBright = (state & 0x08) != 0
        let dfOn = (state & 0x02) != 0
        let hdOn = (state & 0x04) != 0

        pwrDot.setAppearance(
            edgeColor: filterBright
                ? NSColor(red: 0.08, green: 0.92, blue: 0.06, alpha: 1.0)
                : NSColor(red: 0.06, green: 0.52, blue: 0.08, alpha: 1.0),
            coreColor: filterBright
                ? NSColor(red: 0.45, green: 1.0, blue: 0.25, alpha: 1.0)
                : NSColor(red: 0.14, green: 0.72, blue: 0.16, alpha: 1.0),
            glowColor: NSColor(red: 0.15, green: 1.0, blue: 0.15, alpha: 1.0),
            offColor: NSColor(red: 0.10, green: 0.18, blue: 0.10, alpha: 1.0),
            isOn: pwrOn,
            glowStrength: filterBright ? 1.0 : 0.45
        )

        dfDot.setAppearance(
            edgeColor: NSColor(red: 1.0, green: 0.74, blue: 0.0, alpha: 1.0),
            coreColor: NSColor(red: 1.0, green: 0.96, blue: 0.25, alpha: 1.0),
            glowColor: NSColor(red: 1.0, green: 0.82, blue: 0.05, alpha: 1.0),
            offColor: NSColor(red: 0.20, green: 0.17, blue: 0.07, alpha: 1.0),
            isOn: dfOn
        )

        hdDot.setAppearance(
            edgeColor: NSColor(red: 1.0, green: 0.20, blue: 0.10, alpha: 1.0),
            coreColor: NSColor(red: 1.0, green: 0.56, blue: 0.42, alpha: 1.0),
            glowColor: NSColor(red: 1.0, green: 0.22, blue: 0.12, alpha: 1.0),
            offColor: NSColor(red: 0.22, green: 0.10, blue: 0.09, alpha: 1.0),
            isOn: hdOn
        )
    }
}

private final class CenterScreenViewController: NSViewController {
    let metalView: AmigaMetalView

    init(metalView: AmigaMetalView) {
        self.metalView = metalView
        super.init(nibName: nil, bundle: nil)
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    override func loadView() {
        let container = NSView()
        container.wantsLayer = true
        container.layer?.backgroundColor = NSColor.black.cgColor

        metalView.translatesAutoresizingMaskIntoConstraints = false
        container.addSubview(metalView)
        NSLayoutConstraint.activate([
            metalView.topAnchor.constraint(equalTo: container.topAnchor),
            metalView.bottomAnchor.constraint(equalTo: container.bottomAnchor),
            metalView.leadingAnchor.constraint(equalTo: container.leadingAnchor),
            metalView.trailingAnchor.constraint(equalTo: container.trailingAnchor)
        ])
        self.view = container
    }
}

private final class AmigaWindow: NSWindow {
    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { true }
}

final class AppDelegate: NSObject, NSApplicationDelegate, NSWindowDelegate, NSToolbarDelegate, LeftSidebarDelegate, RightDiskBrowserDelegate {
    private var window: AmigaWindow!
    private var mainToolbar: NSToolbar!
    private var isTrueFullScreen = false
    private var widescreenFullScreen = (UserDefaults.standard.object(forKey: "widescreenFullScreen") as? Bool) ?? true
    private var widescreenMenuItem: NSMenuItem?
    private var floppySoundEnabled = (UserDefaults.standard.object(forKey: "floppySoundEnabled") as? Bool) ?? true
    private var smartStereoEnabled = UserDefaults.standard.bool(forKey: "smartStereoEnabled")
    private var pcmciaNetEnabled = UserDefaults.standard.bool(forKey: "pcmciaNetEnabled")
    private var savedWindowFrame: NSRect = .zero
    private var savedLeftCollapsed = false
    private var savedRightCollapsed = false
    private var splitVC: NSSplitViewController!
    private var leftSidebarItem: NSSplitViewItem!
    private var rightSidebarItem: NSSplitViewItem!
    private var leftVC: LeftSidebarViewController!
    private var rightVC: RightDiskBrowserViewController!
    private var metalView: AmigaMetalView!
    private var audioOutput: AmigaAudioOutput!
    private var midiBridge: AmigaMidiBridge!
    private let videoRecorder = AmigaVideoRecorder()
    private var machine: OpaquePointer!
    private var isTerminating = false
    private var mouseMenuItem: NSMenuItem?
    private var warpMenuItem: NSMenuItem?
    private var slomoMenuItem: NSMenuItem?
    private var joystickMenuItem: NSMenuItem?
    private var fullScreenMenuItem: NSMenuItem?
    private var floppySoundMenuItem: NSMenuItem?
    private let ledBarView = AmigaLedBarView()
    private var ledTimer: Timer?
    private let printerSpooler = AmigaPrinterSpooler()
    private var arMonitorController: ActionReplayMonitorWindowController?
    private var controlBridge: LocalControlBridge?
    private var sleepAssertionActivity: NSObjectProtocol?

    private var profiles: [AmigaModelType: AmigaProfileConfig] = [
        .a500: AmigaProfileConfig(model: .a500),
        .a600: AmigaProfileConfig(model: .a600),
        .a1200: AmigaProfileConfig(model: .a1200),
        .a4000: AmigaProfileConfig(model: .a4000),
        .cd32: AmigaProfileConfig(model: .cd32)
    ]
    private var activeModel: AmigaModelType = .a600

    private let tbLeftSidebar = NSToolbarItem.Identifier("toggleLeftSidebar")
    private let tbLeds = NSToolbarItem.Identifier("amigaLeds")
    private let tbScreenshot = NSToolbarItem.Identifier("takeScreenshot")
    private let tbRecord = NSToolbarItem.Identifier("recordVideo")
    private let tbRightSidebar = NSToolbarItem.Identifier("toggleRightSidebar")
    private var recordToolbarBtn: NSButton?
    private var recordMenuItem: NSMenuItem?
    private let titleBarLabel = NSTextField(labelWithString: "")

    func applicationDidFinishLaunching(_ notification: Notification) {
        AmigaPaths.ensureDirectoryStructure()
        NSApp.applicationIconImage = AmigaAppIcon.makeIcon()
        let loaded = ConfigStore.load()
        activeModel = loaded.activeModel
        profiles = loaded.profiles

        machine = amiga_create()
        amiga_set_cd32_nvram_path(machine, AmigaPaths.appRoot + "/cd32_nvram.bin")
        amiga_set_floppy_sound_enabled(machine, floppySoundEnabled ? 1 : 0)
        amiga_set_smart_stereo_enabled(machine, smartStereoEnabled ? 1 : 0)
        amiga_set_pcmcia_nic_inserted(machine, pcmciaNetEnabled ? 1 : 0)
        amiga_set_a2065_inserted(machine, pcmciaNetEnabled ? 1 : 0)
        if let profile = profiles[activeModel] {
            applyProfileToMachine(profile)
        } else {
            amiga_reset(machine)
        }

        metalView = AmigaMetalView(frame: NSRect(x: 0, y: 0, width: 800, height: 600), machine: machine)
        metalView.onFilesDropped = { [weak self] urls, optionHeld in
            self?.handleDroppedFiles(urls, noReset: optionHeld)
        }
        metalView.onVideoFrame = { [weak self] ptr, w, h in
            self?.videoRecorder.appendVideoFrame(bytes: ptr, srcWidth: w, srcHeight: h)
        }
        metalView.onMouseGrabChanged = { [weak self] grabbed in
            self?.mouseMenuItem?.state = grabbed ? .on : .off
            self?.updateWindowTitle()
        }
        metalView.onControllerStatusChanged = { [weak self] count, name in
            self?.connectedControllerName = (count > 0) ? (name ?? "USB/BT") : nil
            self?.updateWindowTitle()
        }

        leftVC = LeftSidebarViewController()
        leftVC.delegate = self
        leftVC.configure(profiles: profiles, selected: activeModel)

        let centerVC = CenterScreenViewController(metalView: metalView)

        rightVC = RightDiskBrowserViewController()
        rightVC.delegate = self
        if let profile = profiles[activeModel] {
            rightVC.updateAvailableUnits(profile.floppies.map { $0.unit })
        }

        splitVC = NSSplitViewController()
        leftSidebarItem = NSSplitViewItem(sidebarWithViewController: leftVC)
        leftSidebarItem.minimumThickness = 230
        leftSidebarItem.maximumThickness = 320
        leftSidebarItem.canCollapse = true

        let centerItem = NSSplitViewItem(viewController: centerVC)
        centerItem.minimumThickness = 480

        rightSidebarItem = NSSplitViewItem(inspectorWithViewController: rightVC)
        rightSidebarItem.minimumThickness = 230
        rightSidebarItem.maximumThickness = 340
        rightSidebarItem.canCollapse = true

        splitVC.addSplitViewItem(leftSidebarItem)
        splitVC.addSplitViewItem(centerItem)
        splitVC.addSplitViewItem(rightSidebarItem)

        let contentRect = NSRect(x: 0, y: 0, width: 1260, height: 700)
        window = AmigaWindow(
            contentRect: contentRect,
            styleMask: [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView],
            backing: .buffered,
            defer: false
        )
        window.collectionBehavior = [.fullScreenPrimary]
        window.appearance = NSAppearance(named: .darkAqua)
        window.backgroundColor = MonokaiTheme.bgDark
        window.contentViewController = splitVC
        window.delegate = self

        let toolbar = NSToolbar(identifier: "AmigaToolbar")
        toolbar.delegate = self
        toolbar.displayMode = .iconOnly
        toolbar.allowsUserCustomization = false
        mainToolbar = toolbar
        window.titleVisibility = .hidden
        window.toolbar = toolbar
        window.toolbarStyle = .unified

        updateWindowTitle()
        if let visibleFrame = (window.screen ?? NSScreen.main)?.visibleFrame {
            window.setFrame(visibleFrame, display: true)
        } else {
            window.center()
        }
        window.makeFirstResponder(metalView)
        window.makeKeyAndOrderFront(nil)

        audioOutput = AmigaAudioOutput(machine: machine) { [weak self] ptr, count in
            self?.videoRecorder.appendAudioSamples(ptr, frameCount: count)
        }
        midiBridge = AmigaMidiBridge(machine: machine)

        setupMenu()
        sleepAssertionActivity = ProcessInfo.processInfo.beginActivity(
            options: [.idleDisplaySleepDisabled, .idleSystemSleepDisabled, .userInitiated],
            reason: "Amiga emulation is running"
        )
        ledTimer = Timer.scheduledTimer(withTimeInterval: 1.0 / 30.0, repeats: true) { [weak self] _ in
            guard let self = self, let m = self.machine else { return }
            let ledState = amiga_get_led_state(m)
            self.ledBarView.update(state: ledState)
            self.leftVC.updateDriveActivity(state: ledState)
            self.rightVC.updateCDActivity(active: (ledState & 0x04) != 0)
            self.midiBridge?.pollTx()
            var ioBuf = [UInt8](repeating: 0, count: 4096)
            while true {
                let n = amiga_read_parallel_output(m, &ioBuf, ioBuf.count)
                if n == 0 { break }
                self.printerSpooler.appendParallelBytes(Array(ioBuf.prefix(n)))
            }
            while true {
                let n = amiga_read_serial_output(m, &ioBuf, ioBuf.count)
                if n == 0 { break }
                self.printerSpooler.appendSerialBytes(Array(ioBuf.prefix(n)))
            }
            self.printerSpooler.pollAutoPrint(in: self.window)
        }
        if LocalControlBridge.shouldEnable() {
            controlBridge = LocalControlBridge(machine: machine, metalView: metalView)
            controlBridge?.start()
        }
        UpdateChecker.shared.scheduleBackgroundCheckIfNeeded()
        NSApp.activate(ignoringOtherApps: true)
    }

    func applicationWillTerminate(_ notification: Notification) {
        isTerminating = true
        metalView?.isPaused = true
        if let activity = sleepAssertionActivity {
            ProcessInfo.processInfo.endActivity(activity)
            sleepAssertionActivity = nil
        }
        ledTimer?.invalidate()
        ledTimer = nil
        ConfigStore.save(activeModel: activeModel, profiles: profiles)
        audioOutput?.stop()
        midiBridge?.stop()
        midiBridge = nil
        controlBridge?.stop()
        controlBridge = nil
        if let m = machine {
            machine = nil
            amiga_destroy(m)
        }
    }

    private func saveConfig() {
        ConfigStore.save(activeModel: activeModel, profiles: profiles)
    }

    private static func findPicassoIVFlashRom() -> String? {
        let fm = FileManager.default
        let home = NSHomeDirectory()
        let dirs = [
            home + "/AmigaEmu/Kickstart",
            home + "/AmigaEmu/Kickstart/_Inne",
            home + "/AmigaEmu/ROM",
            Bundle.main.resourcePath ?? ""
        ]
        let preferred = ["picasso-iv.rom", "picasso_iv_flash.rom", "villagetronic-picasso-iv-74.rom"]
        for dir in dirs where !dir.isEmpty {
            for name in preferred {
                let candidate = (dir as NSString).appendingPathComponent(name)
                if fm.fileExists(atPath: candidate) { return candidate }
            }
            if let entries = try? fm.contentsOfDirectory(atPath: dir) {
                for entry in entries.sorted() {
                    let lower = entry.lowercased()
                    if (lower.contains("picasso") && lower.contains("iv") && lower.hasSuffix(".rom")) ||
                       lower == "picasso_iv_flash.rom" {
                        return (dir as NSString).appendingPathComponent(entry)
                    }
                }
            }
        }
        return nil
    }

    private static func findCd32FmvRom() -> String? {
        let fm = FileManager.default
        let home = NSHomeDirectory()
        let dirs = [
            home + "/AmigaEmu/Kickstart",
            home + "/AmigaEmu/Kickstart/_Inne",
            home + "/AmigaEmu/ROM",
            Bundle.main.resourcePath ?? ""
        ]
        let preferred = ["amiga-crt-310-cd32-fmv.rom", "cd32-fmv.rom", "cd32_fmv.rom"]
        for dir in dirs where !dir.isEmpty {
            for name in preferred {
                let candidate = (dir as NSString).appendingPathComponent(name)
                if fm.fileExists(atPath: candidate) { return candidate }
            }
            if let entries = try? fm.contentsOfDirectory(atPath: dir) {
                for entry in entries.sorted() {
                    let lower = entry.lowercased()
                    if lower.contains("cd32") && lower.contains("fmv") && lower.hasSuffix(".rom") {
                        return (dir as NSString).appendingPathComponent(entry)
                    }
                }
            }
        }
        return nil
    }

    private func applyProfileToMachine(_ profile: AmigaProfileConfig) {
        amiga_set_a500_chip_ram_512k(machine, profile.a500Chip512KB ? 1 : 0)
        amiga_set_a500_slow_ram_enabled(machine, profile.a500SlowRamEnabled ? 1 : 0)
        amiga_set_a600_chip_ram_2mb(machine, profile.a600Chip2MB ? 1 : 0)
        amiga_set_model(machine, profile.model.modelCode)
        amiga_set_toccata_enabled(machine, profile.model == .a4000 ? 1 : 0)
        if profile.model == .cd32, let fmvRom = Self.findCd32FmvRom(),
           amiga_load_cd32_fmv_rom_path(machine, fmvRom) == 1 {
            amiga_set_cd32_fmv_enabled(machine, 1)
        } else {
            amiga_set_cd32_fmv_enabled(machine, 0)
        }
        if pcmciaNetEnabled && (profile.model == .a600 || profile.model == .a1200) &&
            profile.fastRamMB != 0 && profile.fastRamMB != 4 {
            profile.fastRamMB = 4
            saveConfig()
        }
        if profile.model == .cd32 && profile.fastRamMB != 0 {
            profile.fastRamMB = 0
            saveConfig()
        }
        let effectiveFastRamMB = (profile.model == .a1200 && profile.rtgCardMode >= 0 && profile.fastRamMB > 4)
            ? 4
            : profile.fastRamMB
        amiga_set_fast_ram_mb(machine, UInt32(effectiveFastRamMB))
        if profile.model == .a1200 || profile.model == .a4000 {
            if profile.rtgCardMode < 0 {
                amiga_set_rtg_enabled(machine, 0)
            } else {
                amiga_set_rtg_card_type(machine, Int32(profile.rtgCardMode))
                if profile.rtgCardMode == 2, let p4Rom = Self.findPicassoIVFlashRom() {
                    _ = amiga_load_picasso_iv_rom_path(machine, p4Rom)
                }
                amiga_set_rtg_enabled(machine, 1)
            }
        } else {
            amiga_set_rtg_enabled(machine, 0)
        }
        if profile.romPath.isEmpty || !FileManager.default.fileExists(atPath: profile.romPath) {
            if let autoRom = KickstartScanner.bestRomPath(for: profile.model) {
                profile.romPath = autoRom
                saveConfig()
            }
        }
        var romLoaded = false
        var romErrorDetail = ""
        if !profile.romPath.isEmpty && FileManager.default.fileExists(atPath: profile.romPath) {
            let scan = KickstartScanner.identify(path: profile.romPath)
            if amiga_load_kickstart_path(machine, profile.romPath) != 0 {
                romLoaded = true
            } else {
                romErrorDetail = scan.error
            }
        }
        if !romLoaded {
            let capturedProfile = profile
            let capturedDetail = romErrorDetail
            DispatchQueue.main.async { [weak self] in
                self?.presentMissingRomAlert(for: capturedProfile, errorDetail: capturedDetail)
            }
        }
        for u in 0..<4 {
            if let slot = profile.floppies.first(where: { $0.unit == u }) {
                amiga_set_floppy_enabled(machine, Int32(u), 1)
                amiga_set_floppy_write_protect(machine, Int32(u), slot.readOnly ? 1 : 0)
                if let p = slot.diskPath {
                    _ = amiga_insert_adf_unit(machine, Int32(u), p)
                } else {
                    amiga_eject_adf_unit(machine, Int32(u))
                }
            } else {
                amiga_eject_adf_unit(machine, Int32(u))
                amiga_set_floppy_enabled(machine, Int32(u), 0)
            }
        }
        amiga_clear_hdfs(machine)
        for hd in profile.hardDrives {
            _ = amiga_add_hdf_path(machine, hd.imagePath)
        }
        if profile.model != .cd32,
           let sharedPath = UserDefaults.standard.string(forKey: "sharedFolderPath"),
           !sharedPath.isEmpty,
           FileManager.default.fileExists(atPath: sharedPath) {
            amiga_set_shared_folder_path(machine, sharedPath, "Mac")
        } else {
            amiga_set_shared_folder_path(machine, "", "Mac")
        }
        amiga_reset(machine)
        metalView?.resetJoystickState()
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        return true
    }

    // MARK: - NSToolbarDelegate

    func toolbarDefaultItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        return [
            .sidebarTrackingSeparator,
            tbLeftSidebar,
            .flexibleSpace,
            tbLeds,
            tbScreenshot,
            tbRecord,
            tbRightSidebar
        ]
    }

    func toolbarAllowedItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        return toolbarDefaultItemIdentifiers(toolbar)
    }

    func toolbar(_ toolbar: NSToolbar, itemForItemIdentifier itemIdentifier: NSToolbarItem.Identifier, willBeInsertedIntoToolbar flag: Bool) -> NSToolbarItem? {
        if itemIdentifier == .sidebarTrackingSeparator {
            return NSTrackingSeparatorToolbarItem(identifier: .sidebarTrackingSeparator, splitView: splitVC.splitView, dividerIndex: 0)
        }
        let item = NSToolbarItem(itemIdentifier: itemIdentifier)
        item.target = self
        switch itemIdentifier {
        case tbLeftSidebar:
            let btn = NSButton(
                image: NSImage(systemSymbolName: "sidebar.left", accessibilityDescription: L10n.t("Maszyny", "Machines")) ?? NSImage(),
                target: self,
                action: #selector(toggleLeftSidebar)
            )
            btn.bezelStyle = .texturedRounded
            btn.isBordered = false
            btn.imagePosition = .imageOnly
            btn.toolTip = L10n.t("Pokaż/ukryj panel maszyn Amigi (Ctrl+1)", "Show/hide Amiga machines panel (Ctrl+1)")
            btn.translatesAutoresizingMaskIntoConstraints = false
            btn.widthAnchor.constraint(equalToConstant: 28).isActive = true
            btn.heightAnchor.constraint(equalToConstant: 24).isActive = true

            titleBarLabel.font = NSFont.systemFont(ofSize: 13, weight: .semibold)
            titleBarLabel.textColor = MonokaiTheme.text
            titleBarLabel.lineBreakMode = .byTruncatingTail
            titleBarLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)

            let stack = NSStackView(views: [btn, titleBarLabel])
            stack.orientation = .horizontal
            stack.alignment = .centerY
            stack.spacing = 6
            item.label = L10n.t("Maszyny", "Machines")
            item.view = stack
        case tbLeds:
            item.label = L10n.t("Diody Amigi", "Amiga LEDs")
            item.toolTip = L10n.t("PWR (zasilanie) • DF (stacja dyskietek + ścieżka) • HD (dysk twardy)", "PWR (power) • DF (floppy + track) • HD (hard drive)")
            item.view = ledBarView
        case tbScreenshot:
            item.label = L10n.t("Zrzut ekranu", "Screenshot")
            item.toolTip = L10n.t("Zapisz zrzut ekranu .png na Biurku (Ctrl+Shift+P)", "Save .png screenshot to Desktop (Ctrl+Shift+P)")
            item.image = NSImage(systemSymbolName: "camera", accessibilityDescription: item.label)
            item.action = #selector(takeScreenshot)
        case tbRecord:
            let btn = NSButton(
                image: NSImage(systemSymbolName: "record.circle", accessibilityDescription: L10n.t("Nagrywaj MP4", "Record MP4")) ?? NSImage(),
                target: self,
                action: #selector(toggleVideoRecording)
            )
            btn.bezelStyle = .texturedRounded
            btn.isBordered = false
            btn.imagePosition = .imageOnly
            btn.toolTip = L10n.t("Nagrywaj wideo .mp4 (obraz + dźwięk) na Biurko (Ctrl+Shift+R)", "Record .mp4 video (with audio) to Desktop (Ctrl+Shift+R)")
            btn.translatesAutoresizingMaskIntoConstraints = false
            btn.widthAnchor.constraint(equalToConstant: 28).isActive = true
            btn.heightAnchor.constraint(equalToConstant: 24).isActive = true
            recordToolbarBtn = btn
            item.label = L10n.t("Nagrywaj MP4", "Record MP4")
            item.view = btn
        case tbRightSidebar:
            item.label = L10n.t("Obrazy dysków", "Disk Images")
            item.toolTip = L10n.t("Pokaż/ukryj panel obrazów dysków (Ctrl+2)", "Show/hide disk images panel (Ctrl+2)")
            item.image = NSImage(systemSymbolName: "sidebar.right", accessibilityDescription: item.label)
            item.action = #selector(toggleRightSidebar)
        default:
            return nil
        }
        return item
    }

    // MARK: - Menu

    private func setupMenu() {
        let mainMenu = NSMenu()

        let appItem = NSMenuItem()
        mainMenu.addItem(appItem)
        let appMenu = NSMenu()
        appItem.submenu = appMenu

        @discardableResult
        func addCtrlItem(_ title: String, action: Selector, key: String, extraModifiers: NSEvent.ModifierFlags = []) -> NSMenuItem {
            let item = appMenu.addItem(withTitle: title, action: action, keyEquivalent: key)
            if !key.isEmpty {
                var mask: NSEvent.ModifierFlags = [.control]
                mask.formUnion(extraModifiers)
                item.keyEquivalentModifierMask = mask
            }
            return item
        }

        addCtrlItem(L10n.t("Otwórz Kickstart ROM...", "Open Kickstart ROM..."), action: #selector(openRom), key: "o")
        addCtrlItem(L10n.t("Włóż dyskietkę (.adf/.ipf/.dms)...", "Insert Floppy (.adf/.ipf/.dms)..."), action: #selector(insertAdf), key: "d")
        addCtrlItem(L10n.t("Współdzielony folder macOS (MAC0:)...", "Mount Shared Folder (MAC0:)..."), action: #selector(chooseSharedFolder), key: "")
        addCtrlItem(L10n.t("Odłącz współdzielony folder (MAC0:)", "Unmount Shared Folder (MAC0:)"), action: #selector(clearSharedFolder), key: "")
        addCtrlItem(L10n.t("Zamroź i zapisz stan (.arf)", "Freeze & Save State (.arf)"), action: #selector(freezeMachineSnapshot), key: "s")
        addCtrlItem(L10n.t("Wczytaj stan (.arf)...", "Load State (.arf)..."), action: #selector(openMachineSnapshotDialog), key: "l")
        addCtrlItem(L10n.t("Action Replay — Monitor i Edytor Pamięci...", "Action Replay — Freeze Monitor & Memory Editor..."), action: #selector(openActionReplayMonitor), key: "e")
        addCtrlItem(L10n.t("Resetuj Amigę", "Reset Amiga"), action: #selector(resetMachine), key: "r")
        appMenu.addItem(NSMenuItem.separator())
        let savedWarp = UserDefaults.standard.bool(forKey: "warpMode")
        let savedSlomo = savedWarp ? false : UserDefaults.standard.bool(forKey: "slomoEnabled")
        let savedJoy = UserDefaults.standard.bool(forKey: "joystickMode")
        metalView.warpMode = savedWarp
        metalView.slomoEnabled = savedSlomo
        if savedSlomo, let leftVC = leftVC {
            metalView.slomoFactor = leftVC.slomoSpeedMultiplier
        }
        metalView.joystickMode = savedJoy
        warpMenuItem = addCtrlItem(L10n.t("Tryb Warp", "Toggle Warp Speed"), action: #selector(toggleWarp(_:)), key: "t")
        warpMenuItem?.state = metalView.warpMode ? .on : .off
        slomoMenuItem = addCtrlItem(L10n.t("Action Replay SLOMO (Spowolnienie)", "Action Replay SLOMO (Slow Motion)"), action: #selector(toggleSlomo(_:)), key: "g")
        slomoMenuItem?.state = metalView.slomoEnabled ? .on : .off
        joystickMenuItem = addCtrlItem(L10n.t("Tryb Joysticka (Strzałki + Shift)", "Toggle Joystick Mode (Arrows + Shift)"), action: #selector(toggleJoystick(_:)), key: "j")
        joystickMenuItem?.state = metalView.joystickMode ? .on : .off
        mouseMenuItem = addCtrlItem(L10n.t("Przechwyć mysz", "Capture Mouse"), action: #selector(toggleMouseGrab), key: "m")
        mouseMenuItem?.state = metalView.mouseGrabbed ? .on : .off
        fullScreenMenuItem = addCtrlItem(L10n.t("Pełen ekran", "Toggle Full Screen"), action: #selector(toggleFullScreen), key: "f")
        fullScreenMenuItem?.state = (isTrueFullScreen || window.styleMask.contains(.fullScreen)) ? .on : .off
        let wsItem = addCtrlItem(L10n.t("Widescreen na pełnym ekranie", "Widescreen in Full Screen"), action: #selector(toggleWidescreenFullScreen(_:)), key: "f", extraModifiers: [.shift])
        wsItem.state = widescreenFullScreen ? .on : .off
        widescreenMenuItem = wsItem
        let crtSaved = UserDefaults.standard.bool(forKey: "crtScanlines")
        metalView.crtScanlines = crtSaved
        let crtItem = addCtrlItem(L10n.t("Filtr CRT / Scanlines (1084S)", "CRT / Scanlines Filter (1084S)"), action: #selector(toggleCRTScanlines(_:)), key: "s", extraModifiers: [.shift])
        crtItem.state = crtSaved ? .on : .off
        let floppySoundItem = addCtrlItem(L10n.t("Dźwięk stacji dyskietek", "Floppy Drive Sound"), action: #selector(toggleFloppySound(_:)), key: "d", extraModifiers: [.shift])
        floppySoundItem.state = floppySoundEnabled ? .on : .off
        floppySoundMenuItem = floppySoundItem
        appMenu.addItem(NSMenuItem.separator())
        addCtrlItem(L10n.t("Kopiuj z Amigi do macOS", "Copy from Amiga to macOS"), action: #selector(copyAmigaClipboardToMac), key: "c", extraModifiers: [.shift])
        addCtrlItem(L10n.t("Wklej z macOS do Amigi", "Paste from macOS to Amiga"), action: #selector(pasteMacClipboardToAmiga), key: "v", extraModifiers: [.shift])
        appMenu.addItem(NSMenuItem.separator())
        addCtrlItem(L10n.t("Zrzut ekranu (.png) na Biurko", "Screenshot (.png) to Desktop"), action: #selector(takeScreenshot), key: "p", extraModifiers: [.shift])
        recordMenuItem = addCtrlItem(L10n.t("Nagrywaj wideo (.mp4)...", "Record Video (.mp4)..."), action: #selector(toggleVideoRecording), key: "r", extraModifiers: [.shift])
        appMenu.addItem(NSMenuItem.separator())
        addCtrlItem(L10n.t("Drukuj z Amigi (PRT: / PAR: / SER:)...", "Print from Amiga (PRT: / PAR: / SER:)..."), action: #selector(printAmigaOutput), key: "p")
        let autoPrintItem = addCtrlItem(L10n.t("Automatyczny wydruk z Amigi na macOS", "Auto-Print from Amiga to macOS"), action: #selector(toggleAutoPrint(_:)), key: "")
        autoPrintItem.state = printerSpooler.autoPrintEnabled ? .on : .off
        addCtrlItem(L10n.t("Wyczyść bufor drukarki Amigi", "Clear Amiga Printer Buffer"), action: #selector(clearAmigaPrinterBuffer), key: "")
        appMenu.addItem(NSMenuItem.separator())
        addCtrlItem(L10n.t("Panel maszyn", "Toggle Machines Panel"), action: #selector(toggleLeftSidebar), key: "1")
        addCtrlItem(L10n.t("Panel obrazów dysków", "Toggle Disks Panel"), action: #selector(toggleRightSidebar), key: "2")
        appMenu.addItem(NSMenuItem.separator())
        let langRoot = NSMenuItem(title: L10n.t("Język / Language", "Language"), action: nil, keyEquivalent: "")
        let langMenu = NSMenu()
        let autoItem = NSMenuItem(title: "Auto (System)", action: #selector(selectLanguage(_:)), keyEquivalent: "")
        autoItem.tag = 0
        autoItem.state = (L10n.setting == .auto) ? .on : .off
        let plItem = NSMenuItem(title: "Polski", action: #selector(selectLanguage(_:)), keyEquivalent: "")
        plItem.tag = 1
        plItem.state = (L10n.setting == .pl) ? .on : .off
        let enItem = NSMenuItem(title: "English", action: #selector(selectLanguage(_:)), keyEquivalent: "")
        enItem.tag = 2
        enItem.state = (L10n.setting == .en) ? .on : .off
        let deItem = NSMenuItem(title: "Deutsch", action: #selector(selectLanguage(_:)), keyEquivalent: "")
        deItem.tag = 3
        deItem.state = (L10n.setting == .de) ? .on : .off
        langMenu.addItem(autoItem)
        langMenu.addItem(plItem)
        langMenu.addItem(enItem)
        langMenu.addItem(deItem)
        langRoot.submenu = langMenu
        appMenu.addItem(langRoot)
        appMenu.addItem(NSMenuItem.separator())
        addCtrlItem(L10n.t("Sprawdź aktualizacje…", "Check for Updates…"), action: #selector(checkForUpdates), key: "")
        appMenu.addItem(NSMenuItem.separator())
        addCtrlItem(L10n.t("Zakończ Ami the Emu", "Quit Ami the Emu"), action: #selector(NSApplication.terminate(_:)), key: "q")

        NSApp.mainMenu = mainMenu
    }

    @objc private func checkForUpdates() {
        UpdateChecker.shared.checkForUpdates(interactive: true)
    }

    @objc private func selectLanguage(_ sender: NSMenuItem) {
        switch sender.tag {
        case 1: L10n.setting = .pl
        case 2: L10n.setting = .en
        case 3: L10n.setting = .de
        default: L10n.setting = .auto
        }
        setupMenu()
        leftVC.reloadUI()
        rightVC.refreshLocalization()
    }

    @objc private func toggleLeftSidebar() {
        leftSidebarItem.animator().isCollapsed.toggle()
    }

    @objc private func toggleRightSidebar() {
        rightSidebarItem.animator().isCollapsed.toggle()
    }

    @objc private func openRom() {
        guard let profile = profiles[activeModel] else { return }
        sidebarDidRequestRomPick(for: profile)
    }

    @objc private func insertAdf() {
        guard let profile = profiles[activeModel] else { return }
        sidebarDidRequestInsertFloppy(unit: 0, for: profile)
    }

    @objc private func resetMachine() {
        leftVC?.flashTool(.reset)
        if let profile = profiles[activeModel] {
            amiga_clear_hdfs(machine)
            for hd in profile.hardDrives {
                _ = amiga_add_hdf_path(machine, hd.imagePath)
            }
        }
        amiga_reset(machine)
        metalView?.resetJoystickState()
        window.makeFirstResponder(metalView)
    }

    @objc private func chooseSharedFolder() {
        guard let machine = machine else { return }
        let panel = NSOpenPanel()
        panel.canChooseFiles = false
        panel.canChooseDirectories = true
        panel.allowsMultipleSelection = false
        panel.prompt = L10n.t("Zamontuj jako MAC0:", "Mount as MAC0:")
        panel.beginSheetModal(for: window) { [weak self] resp in
            guard resp == .OK, let url = panel.url else { return }
            UserDefaults.standard.set(url.path, forKey: "sharedFolderPath")
            amiga_set_shared_folder_path(machine, url.path, "Mac")
            amiga_reset(machine)
            self?.metalView?.resetJoystickState()
            self?.updateWindowTitle()
        }
    }

    @objc private func clearSharedFolder() {
        guard let machine = machine else { return }
        UserDefaults.standard.removeObject(forKey: "sharedFolderPath")
        amiga_set_shared_folder_path(machine, "", "Mac")
        amiga_reset(machine)
        metalView?.resetJoystickState()
        updateWindowTitle()
    }

    private var connectedControllerName: String?

    private func updateWindowTitle() {
        var tags: [String] = []
        if metalView.joystickMode { tags.append("[JOY]") }
        if let pad = connectedControllerName { tags.append("[PAD: \(pad)]") }
        if metalView.mouseGrabbed { tags.append("[MOUSE - Ctrl+M release]") }
        if metalView.warpMode { tags.append("[WARP 12x]") }
        if metalView.slomoEnabled {
            let pct = Int((metalView.slomoFactor * 100.0).rounded())
            tags.append("[SLOMO \(pct)%]")
        }
        let base = "Ami the Emu — \(activeModel.rawValue)"
        let fullTitle = tags.isEmpty ? base : (base + " " + tags.joined(separator: " "))
        window.title = fullTitle
        titleBarLabel.stringValue = fullTitle
        let hasController = (connectedControllerName != nil)
        let isFull = isTrueFullScreen || window.styleMask.contains(.fullScreen)
        warpMenuItem?.state = metalView.warpMode ? .on : .off
        slomoMenuItem?.state = metalView.slomoEnabled ? .on : .off
        joystickMenuItem?.state = metalView.joystickMode ? .on : .off
        fullScreenMenuItem?.state = isFull ? .on : .off
        leftVC?.setToolStates(
            warp: metalView.warpMode,
            joystick: metalView.joystickMode || hasController,
            fullScreen: isFull,
            slomo: metalView.slomoEnabled,
            smartStereo: smartStereoEnabled,
            floppySound: floppySoundEnabled,
            pcmciaNet: pcmciaNetEnabled
        )
    }

    func windowDidEnterFullScreen(_ notification: Notification) {
        updateWindowTitle()
    }

    func windowDidExitFullScreen(_ notification: Notification) {
        updateWindowTitle()
    }

    func windowDidResignKey(_ notification: Notification) {
        guard !isTerminating, machine != nil else { return }
        metalView.mouseGrabbed = false
        metalView.releaseAllModifiers()
    }

    @objc private func toggleMouseGrab(_ sender: NSMenuItem) {
        metalView.mouseGrabbed.toggle()
        sender.state = metalView.mouseGrabbed ? .on : .off
        updateWindowTitle()
    }

    @objc private func toggleFullScreen() {
        if window.styleMask.contains(.fullScreen) {
            window.toggleFullScreen(nil)
            return
        }
        if !isTrueFullScreen {
            savedWindowFrame = window.frame
            savedLeftCollapsed = leftSidebarItem.isCollapsed
            savedRightCollapsed = rightSidebarItem.isCollapsed
            isTrueFullScreen = true

            leftSidebarItem.isCollapsed = true
            rightSidebarItem.isCollapsed = true
            window.toolbar = nil
            window.styleMask = [.borderless]
            NSApp.presentationOptions = [.hideDock, .hideMenuBar]
            let targetFrame = (window.screen ?? NSScreen.main)?.frame ?? savedWindowFrame
            window.setFrame(targetFrame, display: true)
            metalView.stretchWidescreen = widescreenFullScreen
            updateWindowTitle()
            window.makeKeyAndOrderFront(nil)
            window.makeFirstResponder(metalView)
        } else {
            isTrueFullScreen = false
            metalView.stretchWidescreen = false
            NSApp.presentationOptions = []
            window.styleMask = [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView]
            window.titleVisibility = .hidden
            window.toolbar = mainToolbar
            window.toolbarStyle = .unified
            leftSidebarItem.isCollapsed = savedLeftCollapsed
            rightSidebarItem.isCollapsed = savedRightCollapsed
            window.setFrame(savedWindowFrame, display: true)
            updateWindowTitle()
            window.makeKeyAndOrderFront(nil)
            window.makeFirstResponder(metalView)
        }
    }

    @objc private func toggleWidescreenFullScreen(_ sender: NSMenuItem) {
        widescreenFullScreen.toggle()
        UserDefaults.standard.set(widescreenFullScreen, forKey: "widescreenFullScreen")
        sender.state = widescreenFullScreen ? .on : .off
        if isTrueFullScreen {
            metalView.stretchWidescreen = widescreenFullScreen
        }
    }

    @objc private func toggleCRTScanlines(_ sender: NSMenuItem) {
        metalView.crtScanlines.toggle()
        UserDefaults.standard.set(metalView.crtScanlines, forKey: "crtScanlines")
        sender.state = metalView.crtScanlines ? .on : .off
    }

    @objc private func toggleFloppySound(_ sender: NSMenuItem) {
        toggleFloppySoundToolbar()
    }

    @objc private func toggleFloppySoundToolbar() {
        floppySoundEnabled.toggle()
        UserDefaults.standard.set(floppySoundEnabled, forKey: "floppySoundEnabled")
        floppySoundMenuItem?.state = floppySoundEnabled ? .on : .off
        if let machine = machine {
            amiga_set_floppy_sound_enabled(machine, floppySoundEnabled ? 1 : 0)
        }
        updateWindowTitle()
    }

    @objc private func pasteMacClipboardToAmiga() {
        guard let machine = machine,
              let text = NSPasteboard.general.string(forType: .string),
              !text.isEmpty else { return }
        amiga_type_text(machine, text)
        window.makeFirstResponder(metalView)
    }

    @objc private func copyAmigaClipboardToMac() {
        guard let machine = machine else { return }
        var buf = [CChar](repeating: 0, count: 65536)
        let len = amiga_read_clipboard_text(machine, &buf, buf.count)
        let text: String
        if len > 0 {
            text = String(cString: buf)
        } else {
            return
        }
        let pb = NSPasteboard.general
        pb.clearContents()
        pb.setString(text, forType: .string)
    }

    @objc private func printAmigaOutput() {
        leftVC?.flashTool(.print)
        printerSpooler.printCurrentJob(in: window)
        window.makeFirstResponder(metalView)
    }

    @objc private func toggleAutoPrint(_ sender: NSMenuItem) {
        printerSpooler.autoPrintEnabled.toggle()
        sender.state = printerSpooler.autoPrintEnabled ? .on : .off
    }

    @objc private func clearAmigaPrinterBuffer() {
        printerSpooler.clearBuffers()
    }

    @objc private func toggleJoystick(_ sender: NSMenuItem) {
        metalView.joystickMode.toggle()
        UserDefaults.standard.set(metalView.joystickMode, forKey: "joystickMode")
        sender.state = metalView.joystickMode ? .on : .off
        metalView.resetJoystickState()
        updateWindowTitle()
        window.makeFirstResponder(metalView)
    }

    @objc private func toggleJoystickToolbar() {
        metalView.joystickMode.toggle()
        UserDefaults.standard.set(metalView.joystickMode, forKey: "joystickMode")
        metalView.resetJoystickState()
        updateWindowTitle()
        window.makeFirstResponder(metalView)
    }

    @objc private func toggleWarp(_ sender: NSMenuItem) {
        metalView.warpMode.toggle()
        if metalView.warpMode {
            metalView.slomoEnabled = false
        }
        UserDefaults.standard.set(metalView.warpMode, forKey: "warpMode")
        UserDefaults.standard.set(metalView.slomoEnabled, forKey: "slomoEnabled")
        sender.state = metalView.warpMode ? .on : .off
        updateWindowTitle()
    }

    @objc private func toggleWarpToolbar() {
        metalView.warpMode.toggle()
        if metalView.warpMode {
            metalView.slomoEnabled = false
        }
        UserDefaults.standard.set(metalView.warpMode, forKey: "warpMode")
        UserDefaults.standard.set(metalView.slomoEnabled, forKey: "slomoEnabled")
        updateWindowTitle()
        window.makeFirstResponder(metalView)
    }

    @objc private func toggleSlomo(_ sender: NSMenuItem) {
        metalView.slomoEnabled.toggle()
        if metalView.slomoEnabled {
            metalView.warpMode = false
            if let leftVC = leftVC {
                metalView.slomoFactor = leftVC.slomoSpeedMultiplier
            }
        }
        UserDefaults.standard.set(metalView.slomoEnabled, forKey: "slomoEnabled")
        UserDefaults.standard.set(metalView.warpMode, forKey: "warpMode")
        updateWindowTitle()
        window.makeFirstResponder(metalView)
    }

    func sidebarDidChangeSlomo(enabled: Bool, factor: Double) {
        metalView.slomoEnabled = enabled
        metalView.slomoFactor = factor
        if enabled {
            metalView.warpMode = false
        }
        UserDefaults.standard.set(metalView.slomoEnabled, forKey: "slomoEnabled")
        UserDefaults.standard.set(metalView.warpMode, forKey: "warpMode")
        updateWindowTitle()
        window.makeFirstResponder(metalView)
    }

    func sidebarDidRequestActionReplayMonitor() {
        openActionReplayMonitor()
    }

    @objc private func openActionReplayMonitor() {
        guard let machine = machine else { return }
        metalView.isFrozen = true
        if arMonitorController == nil {
            arMonitorController = ActionReplayMonitorWindowController(
                machine: machine,
                onSaveSnapshot: { [weak self] in
                    self?.freezeMachineSnapshot()
                },
                onResumeEmulation: { [weak self] in
                    guard let self = self else { return }
                    self.metalView.isFrozen = false
                    self.window.makeFirstResponder(self.metalView)
                }
            )
            if let win = arMonitorController?.window {
                NotificationCenter.default.addObserver(
                    forName: NSWindow.willCloseNotification,
                    object: win,
                    queue: .main
                ) { [weak self] _ in
                    self?.metalView.isFrozen = false
                }
            }
        }
        arMonitorController?.refreshAll()
        arMonitorController?.showWindow(nil)
        arMonitorController?.window?.makeKeyAndOrderFront(nil)
    }

    // MARK: - LeftSidebarDelegate

    func sidebarDidRequestTool(_ tool: SidebarTool) {
        switch tool {
        case .reset: resetMachine()
        case .freeze: freezeMachineSnapshot()
        case .warp: toggleWarpToolbar()
        case .joystick: toggleJoystickToolbar()
        case .smartStereo: toggleSmartStereoToolbar()
        case .floppySound: toggleFloppySoundToolbar()
        case .pcmciaNet: togglePcmciaNetToolbar()
        case .print: printAmigaOutput()
        case .fullScreen: toggleFullScreen()
        }
    }

    @objc private func togglePcmciaNetToolbar() {
        pcmciaNetEnabled.toggle()
        UserDefaults.standard.set(pcmciaNetEnabled, forKey: "pcmciaNetEnabled")
        if let m = machine {
            amiga_set_pcmcia_nic_inserted(m, pcmciaNetEnabled ? 1 : 0)
            amiga_set_a2065_inserted(m, pcmciaNetEnabled ? 1 : 0)
            if pcmciaNetEnabled && (activeModel == .a600 || activeModel == .a1200),
               let profile = profiles[activeModel],
               profile.fastRamMB != 0 && profile.fastRamMB != 4 {
                profile.fastRamMB = 4
                saveConfig()
                amiga_set_fast_ram_mb(m, 4)
                leftVC?.updateSelected(activeModel)
            }
        }
        updateWindowTitle()
    }

    @objc private func toggleSmartStereoToolbar() {
        smartStereoEnabled.toggle()
        UserDefaults.standard.set(smartStereoEnabled, forKey: "smartStereoEnabled")
        if let m = machine {
            amiga_set_smart_stereo_enabled(m, smartStereoEnabled ? 1 : 0)
        }
        updateWindowTitle()
    }

    @objc private func freezeMachineSnapshot() {
        guard let machine = machine else { return }
        leftVC?.flashTool(.freeze)
        AmigaPaths.ensureDirectoryStructure()
        let savesDir = AmigaPaths.savesDirectoryPath
        let fm = FileManager.default
        if !fm.fileExists(atPath: savesDir) {
            try? fm.createDirectory(atPath: savesDir, withIntermediateDirectories: true)
        }

        let baseName: String
        if let profile = profiles[activeModel],
           let df0 = profile.floppies.first(where: { $0.unit == 0 })?.diskPath,
           !df0.isEmpty {
            baseName = URL(fileURLWithPath: df0).deletingPathExtension().lastPathComponent
        } else {
            baseName = activeModel.rawValue.replacingOccurrences(of: " ", with: "")
        }

        let df = DateFormatter()
        df.dateFormat = "yyyy-MM-dd_HH-mm-ss"
        let stamp = df.string(from: Date())
        let filename = "\(baseName)_\(stamp).arf"
        let fullPath = (savesDir as NSString).appendingPathComponent(filename)

        if amiga_save_arf_path(machine, fullPath) != 0 {
            rightVC.reloadLibrary()
            rightVC.expandSavesFolder()
        }
        window.makeFirstResponder(metalView)
    }

    private func rememberedDirectory(forKey key: String, fallback: URL) -> URL {
        if let saved = UserDefaults.standard.string(forKey: key), !saved.isEmpty {
            var isDir: ObjCBool = false
            if FileManager.default.fileExists(atPath: saved, isDirectory: &isDir), isDir.boolValue {
                return URL(fileURLWithPath: saved, isDirectory: true)
            }
        }
        return fallback
    }

    private func rememberDirectory(forKey key: String, fileURL: URL) {
        UserDefaults.standard.set(fileURL.deletingLastPathComponent().path, forKey: key)
    }

    @objc private func openMachineSnapshotDialog() {
        let panel = NSOpenPanel()
        panel.directoryURL = rememberedDirectory(
            forKey: "lastSnapshotDirectory",
            fallback: URL(fileURLWithPath: AmigaPaths.savesDirectoryPath, isDirectory: true)
        )
        panel.canChooseFiles = true
        panel.canChooseDirectories = false
        if panel.runModal() == .OK, let url = panel.url {
            rememberDirectory(forKey: "lastSnapshotDirectory", fileURL: url)
            loadMachineSnapshot(path: url.path)
        }
    }

    private func loadMachineSnapshot(path: String) {
        guard let machine = machine else { return }
        guard amiga_load_arf_path(machine, path) != 0 else { return }

        let rawModel = amiga_get_model(machine)
        if let restoredModel = AmigaModelType.allCases.first(where: { $0.modelCode == rawModel }) {
            activeModel = restoredModel
        }
        if let profile = profiles[activeModel] {
            profile.a500Chip512KB = (amiga_get_a500_chip_ram_512k(machine) != 0)
            profile.a500SlowRamEnabled = (amiga_get_a500_slow_ram_enabled(machine) != 0)
            profile.a600Chip2MB = (amiga_get_a600_chip_ram_2mb(machine) != 0)
            profile.fastRamMB = Int(amiga_get_fast_ram_mb(machine))

            var newFloppies: [FloppyDriveSlot] = []
            for u in 0..<4 {
                let enabled = (amiga_get_floppy_enabled(machine, Int32(u)) != 0)
                let ro = (amiga_get_floppy_write_protect(machine, Int32(u)) != 0)
                let cPath = amiga_get_floppy_path(machine, Int32(u))
                let diskPath = (cPath != nil) ? String(cString: cPath!) : ""
                if u == 0 || enabled || !diskPath.isEmpty {
                    newFloppies.append(FloppyDriveSlot(
                        unit: u,
                        diskPath: diskPath.isEmpty ? nil : diskPath,
                        readOnly: ro
                    ))
                }
            }
            profile.floppies = newFloppies
            rightVC.updateAvailableUnits(profile.floppies.map { $0.unit })
        }

        leftVC.updateSelected(activeModel)
        saveConfig()
        updateWindowTitle()
        window.makeFirstResponder(metalView)
    }

    func sidebarDidSelectModel(_ model: AmigaModelType) {
        activeModel = model
        if let profile = profiles[model] {
            rightVC.updateAvailableUnits(profile.floppies.map { $0.unit })
            sidebarDidRequestApplyAndReset(profile: profile)
        } else {
            updateWindowTitle()
        }
    }

    func sidebarDidRequestRomPick(for profile: AmigaProfileConfig) {
        let panel = NSOpenPanel()
        panel.directoryURL = rememberedDirectory(
            forKey: "lastKickstartDirectory",
            fallback: AmigaPaths.preferredDirectory(subpath: "Kickstart")
        )
        panel.canChooseFiles = true
        panel.canChooseDirectories = false
        if panel.runModal() == .OK, let url = panel.url {
            rememberDirectory(forKey: "lastKickstartDirectory", fileURL: url)
            let scan = KickstartScanner.identify(path: url.path)
            if !scan.valid {
                let alert = NSAlert()
                alert.alertStyle = .warning
                alert.messageText = L10n.t("Nierozpoznany plik Kickstart ROM", "Unrecognized Kickstart ROM")
                alert.informativeText = scan.error.isEmpty
                    ? L10n.t("Wybrany plik nie wygląda na poprawny Kickstart ROM.", "The selected file does not look like a valid Kickstart ROM.")
                    : scan.error
                alert.runModal()
                return
            }
            profile.romPath = url.path
            leftVC.reloadUI()
            saveConfig()
            if profile.model == activeModel && amiga_load_kickstart_path(machine, url.path) != 0 {
                amiga_clear_hdfs(machine)
                for hd in profile.hardDrives {
                    _ = amiga_add_hdf_path(machine, hd.imagePath)
                }
                amiga_reset(machine)
                metalView?.resetJoystickState()
                window.makeFirstResponder(metalView)
            }
        }
    }

    func sidebarDidRequestRomAutoDetect(for profile: AmigaProfileConfig) {
        if let found = KickstartScanner.bestRomPath(for: profile.model) {
            sidebarDidSelectRom(path: found, for: profile)
        } else {
            presentMissingRomAlert(for: profile, errorDetail: "")
        }
    }

    func sidebarDidSelectRom(path: String, for profile: AmigaProfileConfig) {
        profile.romPath = path
        leftVC.reloadUI()
        saveConfig()
        if profile.model == activeModel && amiga_load_kickstart_path(machine, path) != 0 {
            amiga_clear_hdfs(machine)
            for hd in profile.hardDrives {
                _ = amiga_add_hdf_path(machine, hd.imagePath)
            }
            amiga_reset(machine)
            metalView?.resetJoystickState()
            window.makeFirstResponder(metalView)
        }
    }

    private func presentMissingRomAlert(for profile: AmigaProfileConfig, errorDetail: String) {
        let alert = NSAlert()
        alert.alertStyle = .informational
        alert.messageText = L10n.t(
            "Brak lub błąd Kickstart ROM dla \(profile.model.rawValue)",
            "Missing or invalid Kickstart ROM for \(profile.model.rawValue)"
        )
        let kickDir = AmigaPaths.appRoot + "/Kickstart"
        if !errorDetail.isEmpty {
            alert.informativeText = L10n.t(
                "\(errorDetail)\n\nWrzuć odpowiedni plik Kickstart ROM (dowolna nazwa — emulator rozpozna go po zawartości) do katalogu:\n\(kickDir)",
                "\(errorDetail)\n\nPlace a matching Kickstart ROM (any filename — detected by content) in:\n\(kickDir)"
            )
        } else {
            alert.informativeText = L10n.t(
                "Nie znaleziono pasującego ROM-u dla \(profile.model.rawValue).\n\nWrzuć plik Kickstart ROM (dowolna nazwa — emulator rozpozna go automatycznie po zawartości; obsługiwane są też szyfrowane ROM-y z rom.key) do katalogu:\n\(kickDir)",
                "No matching Kickstart ROM found for \(profile.model.rawValue).\n\nPlace a Kickstart ROM (any filename — auto-detected by content; encrypted Amiga Forever ROMs with rom.key are also supported) in:\n\(kickDir)"
            )
        }
        alert.addButton(withTitle: L10n.t("Wybierz ROM...", "Choose ROM..."))
        alert.addButton(withTitle: L10n.t("Otwórz folder Kickstart", "Open Kickstart Folder"))
        alert.addButton(withTitle: L10n.t("Później", "Later"))
        let resp = alert.runModal()
        if resp == .alertFirstButtonReturn {
            sidebarDidRequestRomPick(for: profile)
        } else if resp == .alertSecondButtonReturn {
            AmigaPaths.ensureDirectoryStructure()
            NSWorkspace.shared.open(URL(fileURLWithPath: kickDir))
        }
    }

    func sidebarDidRequestInsertFloppy(unit: Int, for profile: AmigaProfileConfig) {
        let panel = NSOpenPanel()
        panel.directoryURL = rememberedDirectory(
            forKey: "lastFloppyDirectory",
            fallback: URL(fileURLWithPath: DiskLibrary.rootPath, isDirectory: true)
        )
        panel.canChooseFiles = true
        panel.canChooseDirectories = false
        if panel.runModal() == .OK, let url = panel.url {
            rememberDirectory(forKey: "lastFloppyDirectory", fileURL: url)
            mountFloppy(path: url.path, unit: unit, in: profile, resetMachine: false)
        }
    }

    func sidebarDidRequestCreateBlankFloppy(unit: Int, for profile: AmigaProfileConfig) {
        createBlankFloppy(unit: unit, in: profile)
    }

    func sidebarDidEjectFloppy(unit: Int, for profile: AmigaProfileConfig) {
        if let idx = profile.floppies.firstIndex(where: { $0.unit == unit }) {
            profile.floppies[idx].diskPath = nil
            leftVC.reloadUI()
            saveConfig()
        }
        if profile.model == activeModel {
            amiga_eject_adf_unit(machine, Int32(unit))
        }
    }

    func sidebarDidToggleFloppyWriteProtect(unit: Int, for profile: AmigaProfileConfig) {
        if let idx = profile.floppies.firstIndex(where: { $0.unit == unit }) {
            profile.floppies[idx].readOnly.toggle()
            let ro = profile.floppies[idx].readOnly
            leftVC.reloadUI()
            saveConfig()
            if profile.model == activeModel {
                amiga_set_floppy_write_protect(machine, Int32(unit), ro ? 1 : 0)
            }
        }
    }

    func sidebarDidAddFloppy(for profile: AmigaProfileConfig) {
        if let unit = profile.addFloppyDrive() {
            leftVC.reloadUI()
            saveConfig()
            if profile.model == activeModel {
                amiga_set_floppy_enabled(machine, Int32(unit), 1)
                rightVC.updateAvailableUnits(profile.floppies.map { $0.unit })
            }
        }
    }

    func sidebarDidRemoveFloppy(unit: Int, for profile: AmigaProfileConfig) {
        profile.removeFloppyDrive(unit: unit)
        leftVC.reloadUI()
        saveConfig()
        if profile.model == activeModel {
            amiga_eject_adf_unit(machine, Int32(unit))
            amiga_set_floppy_enabled(machine, Int32(unit), 0)
            rightVC.updateAvailableUnits(profile.floppies.map { $0.unit })
        }
    }

    func sidebarDidRequestAddHardDrive(for profile: AmigaProfileConfig) {
        let panel = NSOpenPanel()
        panel.directoryURL = rememberedDirectory(
            forKey: "lastHardDriveDirectory",
            fallback: AmigaPaths.preferredDirectory(subpath: "Hard Drives")
        )
        panel.canChooseFiles = true
        panel.canChooseDirectories = false
        if panel.runModal() == .OK, let url = panel.url {
            rememberDirectory(forKey: "lastHardDriveDirectory", fileURL: url)
            profile.addHardDrive(path: url.path)
            leftVC.reloadUI()
            saveConfig()
        }
    }

    func sidebarDidRequestCreateBlankHardDrive(for profile: AmigaProfileConfig) {
        let alert = NSAlert()
        alert.messageText = L10n.t("Utwórz pusty dysk twardy (.hdf)", "Create Blank Hard Drive (.hdf)")
        alert.informativeText = L10n.t("Wybierz rozmiar nowego obrazu dysku:", "Choose the size of the new disk image:")
        alert.addButton(withTitle: L10n.t("Dalej...", "Next..."))
        alert.addButton(withTitle: L10n.t("Anuluj", "Cancel"))

        let sizePopup = NSPopUpButton(frame: NSRect(x: 0, y: 0, width: 180, height: 26), pullsDown: false)
        for mb in [20, 40, 80, 128] {
            sizePopup.addItem(withTitle: "\(mb) MB")
            sizePopup.lastItem?.tag = mb
        }
        alert.accessoryView = sizePopup

        guard alert.runModal() == .alertFirstButtonReturn else { return }
        let sizeMB = UInt32(max(20, sizePopup.selectedTag()))

        let panel = NSSavePanel()
        panel.directoryURL = rememberedDirectory(
            forKey: "lastHardDriveDirectory",
            fallback: AmigaPaths.preferredDirectory(subpath: "Hard Drives")
        )
        panel.nameFieldStringValue = "AmigaHD_\(sizeMB)MB.hdf"
        panel.canCreateDirectories = true
        if panel.runModal() == .OK, let url = panel.url {
            rememberDirectory(forKey: "lastHardDriveDirectory", fileURL: url)
            let volName = url.deletingPathExtension().lastPathComponent
            if amiga_create_blank_hdf_path(url.path, sizeMB, volName) != 0 {
                profile.addHardDrive(path: url.path)
                leftVC.reloadUI()
                saveConfig()
            }
        }
    }

    func sidebarDidRemoveHardDrive(unit: Int, for profile: AmigaProfileConfig) {
        profile.removeHardDrive(unit: unit)
        leftVC.reloadUI()
        saveConfig()
    }

    func sidebarDidRequestSdCardManager(for profile: AmigaProfileConfig) {
        let sheet = SdCardSheetController()
        sheet.onAttachAsHardDrive = { [weak self] rawPath in
            guard let self else { return }
            profile.hardDrives.removeAll { $0.imagePath == rawPath }
            profile.addHardDrive(path: rawPath)
            self.leftVC.reloadUI()
            self.saveConfig()
            if profile.model == self.activeModel {
                self.sidebarDidRequestApplyAndReset(profile: profile)
            }
        }
        sheet.onAttachAsFloppy = { [weak self] rawPath in
            guard let self else { return }
            if profile.floppies.isEmpty {
                profile.floppies.append(FloppyDriveSlot(unit: 0, diskPath: rawPath))
            } else {
                profile.floppies[0].diskPath = rawPath
            }
            self.leftVC.reloadUI()
            self.saveConfig()
            if profile.model == self.activeModel {
                self.sidebarDidRequestApplyAndReset(profile: profile)
            }
        }
        window.contentViewController?.presentAsSheet(sheet)
    }

    func sidebarDidChangeA500ChipRam(use512KB: Bool, slowRamEnabled: Bool, for profile: AmigaProfileConfig) {
        profile.a500Chip512KB = use512KB
        profile.a500SlowRamEnabled = slowRamEnabled
        leftVC.reloadUI()
        saveConfig()
        if profile.model == activeModel {
            applyProfileToMachine(profile)
            updateWindowTitle()
            window.makeFirstResponder(metalView)
        }
    }

    func sidebarDidChangeA600ChipRam(use2MB: Bool, for profile: AmigaProfileConfig) {
        profile.a600Chip2MB = use2MB
        leftVC.reloadUI()
        saveConfig()
        if profile.model == activeModel {
            applyProfileToMachine(profile)
            updateWindowTitle()
            window.makeFirstResponder(metalView)
        }
    }

    func sidebarDidChangeFastRam(mb: Int, for profile: AmigaProfileConfig) {
        if pcmciaNetEnabled && (profile.model == .a600 || profile.model == .a1200) && mb != 0 && mb != 4 {
            profile.fastRamMB = 4
        } else {
            profile.fastRamMB = mb
        }
        saveConfig()
        if profile.model == activeModel {
            applyProfileToMachine(profile)
            updateWindowTitle()
            window.makeFirstResponder(metalView)
        }
    }

    func sidebarDidChangeRtgCardMode(_ mode: Int, for profile: AmigaProfileConfig) {
        profile.rtgCardMode = mode
        if profile.model == .a1200 && mode >= 0 && profile.fastRamMB > 4 {
            profile.fastRamMB = 4
            leftVC?.reloadUI()
        }
        saveConfig()
        if profile.model == activeModel {
            applyProfileToMachine(profile)
            updateWindowTitle()
            window.makeFirstResponder(metalView)
        }
    }

    func diskBrowserDidSelectMountedISO(path: String?, volumeName: String?) {
        guard let machine = machine else { return }
        if let p = path, !p.isEmpty {
            let vol = (volumeName?.isEmpty == false) ? volumeName! : URL(fileURLWithPath: p).lastPathComponent
            amiga_set_cd_folder_path(machine, p, vol)
            rightVC?.setMountedCDPath(p)
        } else {
            amiga_set_cd_folder_path(machine, "", "CD0")
            rightVC?.setMountedCDPath("")
        }
        amiga_reset(machine)
        metalView?.resetJoystickState()
        window.makeFirstResponder(metalView)
    }

    func attachAtapiCD(path: String?) {
        guard let machine = machine else { return }
        if let p = path, !p.isEmpty {
            if amiga_attach_cdrom_path(machine, p) != 0 {
                rightVC?.setAtapiCDPath(p)
            } else {
                rightVC?.setAtapiCDPath("")
                let alert = NSAlert()
                alert.messageText = L10n.t("Nie można otworzyć nośnika CD-ROM", "Cannot open CD-ROM medium")
                alert.informativeText = p.hasPrefix("/dev/")
                    ? L10n.t("Brak dostępu do urządzenia \(p). Jeśli płyta ma dane, możesz zamontować ją w Finderze i użyć listy Napędy.", "Cannot access device \(p). If it is a data disc, you can mount it in Finder and use the Drives menu.")
                    : L10n.t("Plik \(URL(fileURLWithPath: p).lastPathComponent) jest nieprawidłowy lub uszkodzony.", "File \(URL(fileURLWithPath: p).lastPathComponent) is invalid or unreadable.")
                alert.runModal()
            }
        } else {
            amiga_detach_cdrom(machine)
            rightVC?.setAtapiCDPath("")
        }
        window.makeFirstResponder(metalView)
    }

    func diskBrowserDidRequestPickCD() {
        let panel = NSOpenPanel()
        panel.canChooseFiles = true
        panel.canChooseDirectories = false
        panel.allowsMultipleSelection = false
        panel.directoryURL = rememberedDirectory(
            forKey: "lastCDDirectory",
            fallback: AmigaPaths.preferredDirectory(subpath: "CD")
        )
        var types: [UTType] = []
        if let isoType = UTType(filenameExtension: "iso") { types.append(isoType) }
        if let cueType = UTType(filenameExtension: "cue") { types.append(cueType) }
        if !types.isEmpty { panel.allowedContentTypes = types }
        if panel.runModal() == .OK, let url = panel.url {
            rememberDirectory(forKey: "lastCDDirectory", fileURL: url)
            diskBrowserDidSelectCDImage(url.path)
        }
    }

    func diskBrowserDidEjectCD() {
        attachAtapiCD(path: nil)
    }

    func diskBrowserDidSelectCDImage(_ path: String) {
        attachAtapiCD(path: path)
        if let machine = machine {
            amiga_reset(machine)
            metalView?.resetJoystickState()
        }
    }

    func sidebarDidRequestApplyAndReset(profile: AmigaProfileConfig) {
        activeModel = profile.model
        saveConfig()
        applyProfileToMachine(profile)
        updateWindowTitle()
        window.makeFirstResponder(metalView)
    }

    // MARK: - RightDiskBrowserDelegate

    func diskBrowserDidSelectDisk(_ path: String, unit: Int, resetMachine: Bool) {
        if path.lowercased().hasSuffix(".arf") {
            loadMachineSnapshot(path: path)
            return
        }
        guard let profile = profiles[activeModel] else { return }
        mountFloppy(path: path, unit: unit, in: profile, resetMachine: resetMachine)
    }

    func diskBrowserDidSelectSnapshot(_ path: String) {
        loadMachineSnapshot(path: path)
    }

    func diskBrowserDidSelectWHDLoad(_ path: String) {
        do {
            let pkg = try WHDLoadManager.prepareBootablePackage(lhaPath: path)
            if pkg.slaveName == nil {
                amiga_set_whd_folder_bootable(machine, pkg.gameDirPath, "WHD", 0)
                amiga_reset(machine)
                metalView?.resetJoystickState()
                window.makeFirstResponder(metalView)
                return
            }
            guard pkg.hasWHDLoadBinary else {
                let alert = NSAlert()
                alert.alertStyle = .warning
                alert.messageText = L10n.t("Brak pliku WHDLoad", "Missing WHDLoad Runtime")
                alert.informativeText = L10n.t(
                    "Aby uruchamiać paczki WHDLoad bezpośrednio, umieść plik WHDLoad_usr_small.lha (lub WHDLoad_usr.lha) w katalogu:\n\(AmigaPaths.whdloadDirectoryPath)",
                    "To auto-boot WHDLoad packages, place WHDLoad_usr_small.lha (or WHDLoad_usr.lha) in:\n\(AmigaPaths.whdloadDirectoryPath)"
                )
                alert.runModal()
                return
            }
            // Eject floppies so boot goes straight to Mac: WHDLoad package
            for u in 0..<4 {
                amiga_eject_adf_unit(machine, Int32(u))
            }
            amiga_set_whd_folder_bootable(machine, pkg.gameDirPath, "WHD", 1)
            amiga_reset(machine)
            metalView?.resetJoystickState()
            window.makeFirstResponder(metalView)
        } catch {
            let alert = NSAlert()
            alert.alertStyle = .warning
            alert.messageText = L10n.t("Nie można uruchomić paczki WHDLoad", "Cannot Launch WHDLoad Package")
            alert.informativeText = error.localizedDescription
            alert.runModal()
        }
    }

    func diskBrowserDidSelectDiskSet(_ paths: [String], resetMachine: Bool) {
        guard let profile = profiles[activeModel], !paths.isEmpty else { return }
        let count = min(4, paths.count)
        for u in 0..<count {
            if !profile.floppies.contains(where: { $0.unit == u }) {
                profile.floppies.append(FloppyDriveSlot(unit: u, diskPath: nil))
            }
        }
        if count < 4 {
            for u in count..<4 {
                amiga_eject_adf_unit(machine, Int32(u))
                amiga_set_floppy_enabled(machine, Int32(u), 0)
            }
            profile.floppies.removeAll { $0.unit >= count }
        }
        profile.floppies.sort { $0.unit < $1.unit }
        for u in 0..<count {
            if let idx = profile.floppies.firstIndex(where: { $0.unit == u }) {
                profile.floppies[idx].diskPath = paths[u]
            }
            amiga_set_floppy_enabled(machine, Int32(u), 1)
            _ = amiga_insert_adf_unit(machine, Int32(u), paths[u])
        }
        leftVC.reloadUI()
        rightVC.updateAvailableUnits(profile.floppies.map { $0.unit })
        saveConfig()
        if resetMachine {
            amiga_clear_hdfs(machine)
            for hd in profile.hardDrives {
                _ = amiga_add_hdf_path(machine, hd.imagePath)
            }
            amiga_reset(machine)
            metalView?.resetJoystickState()
        }
        window.makeFirstResponder(metalView)
    }

    func diskBrowserDidRequestBlankDisk(unit: Int) {
        guard let profile = profiles[activeModel] else { return }
        createBlankFloppy(unit: unit, in: profile)
    }

    func diskBrowserDidDeleteDiskImage(_ path: String) {
        var didEject = false
        for (_, profile) in profiles {
            for i in profile.floppies.indices where profile.floppies[i].diskPath == path {
                let unit = profile.floppies[i].unit
                profile.floppies[i].diskPath = nil
                if profile.model == activeModel {
                    amiga_eject_adf_unit(machine, Int32(unit))
                }
                didEject = true
            }
        }
        if didEject {
            saveConfig()
            leftVC.reloadUI()
        }
    }

    private func createBlankFloppy(unit: Int, in profile: AmigaProfileConfig) {
        let panel = NSSavePanel()
        panel.directoryURL = rememberedDirectory(
            forKey: "lastFloppyDirectory",
            fallback: URL(fileURLWithPath: DiskLibrary.rootPath, isDirectory: true)
        )
        panel.nameFieldStringValue = "NowyDysk.adf"
        panel.canCreateDirectories = true
        if panel.runModal() == .OK, let url = panel.url {
            rememberDirectory(forKey: "lastFloppyDirectory", fileURL: url)
            let volName = url.deletingPathExtension().lastPathComponent
            if amiga_create_blank_adf_path(url.path, volName) != 0 {
                rightVC.reloadLibrary()
                mountFloppy(path: url.path, unit: unit, in: profile, resetMachine: false)
            }
        }
    }

    @objc private func takeScreenshot() {
        guard let machine = machine else { return }
        if let url = AmigaMediaCapture.savePngScreenshot(machine: machine) {
            titleBarLabel.stringValue = L10n.t("Zapisano zrzut: \(url.lastPathComponent)", "Saved screenshot: \(url.lastPathComponent)")
            DispatchQueue.main.asyncAfter(deadline: .now() + 2.5) { [weak self] in
                self?.updateWindowTitle()
            }
        }
    }

    @objc private func toggleVideoRecording() {
        guard let machine = machine else { return }
        if videoRecorder.recording {
            videoRecorder.stop { [weak self] url in
                guard let self = self else { return }
                self.recordToolbarBtn?.contentTintColor = nil
                self.recordMenuItem?.state = .off
                if let url = url {
                    self.titleBarLabel.stringValue = L10n.t("Zapisano wideo: \(url.lastPathComponent)", "Saved video: \(url.lastPathComponent)")
                    DispatchQueue.main.asyncAfter(deadline: .now() + 3.0) { [weak self] in
                        self?.updateWindowTitle()
                    }
                } else {
                    self.updateWindowTitle()
                }
            }
        } else {
            let w = max(1, Int(amiga_active_fb_width(machine)))
            let h = max(1, Int(amiga_active_fb_height(machine)))
            if videoRecorder.start(width: w, height: h) != nil {
                recordToolbarBtn?.contentTintColor = .systemRed
                recordMenuItem?.state = .on
                titleBarLabel.stringValue = L10n.t("REC • Nagrywanie MP4...", "REC • Recording MP4...")
            }
        }
    }

    private func handleDroppedFiles(_ urls: [URL], noReset: Bool) {
        guard let profile = profiles[activeModel] else { return }
        let sorted = urls.sorted { $0.lastPathComponent.localizedStandardCompare($1.lastPathComponent) == .orderedAscending }
        if let first = sorted.first {
            let ext = first.pathExtension.lowercased()
            if ext == "arf" {
                diskBrowserDidSelectSnapshot(first.path)
                return
            }
            if ext == "lha" || ext == "lzh" {
                diskBrowserDidSelectWHDLoad(first.path)
                return
            }
            if ext == "hdf" {
                let unit = profile.hardDrives.count
                profile.hardDrives.append(HardDriveSlot(unit: unit, imagePath: first.path))
                leftVC.reloadUI()
                saveConfig()
                if profile.model == activeModel {
                    _ = amiga_add_hdf_path(machine, first.path)
                    if !noReset {
                        amiga_reset(machine)
                        metalView?.resetJoystickState()
                    }
                }
                window.makeFirstResponder(metalView)
                return
            }
        }
        let floppyExts: Set<String> = ["adf", "adz", "dms", "scp", "ipf"]
        let floppies = sorted.filter { floppyExts.contains($0.pathExtension.lowercased()) }.map { $0.path }
        guard !floppies.isEmpty else { return }
        if floppies.count == 1 {
            diskBrowserDidSelectDisk(floppies[0], unit: 0, resetMachine: !noReset)
        } else {
            diskBrowserDidSelectDiskSet(Array(floppies.prefix(4)), resetMachine: !noReset)
        }
    }

    private func mountFloppy(path: String, unit: Int, in profile: AmigaProfileConfig, resetMachine: Bool) {
        if let idx = profile.floppies.firstIndex(where: { $0.unit == unit }) {
            profile.floppies[idx].diskPath = path
            leftVC.reloadUI()
            saveConfig()
        }
        if profile.model == activeModel {
            amiga_set_floppy_enabled(machine, Int32(unit), 1)
            _ = amiga_insert_adf_unit(machine, Int32(unit), path)
            if resetMachine {
                amiga_clear_hdfs(machine)
                for hd in profile.hardDrives {
                    _ = amiga_add_hdf_path(machine, hd.imagePath)
                }
                amiga_reset(machine)
                metalView?.resetJoystickState()
            }
            window.makeFirstResponder(metalView)
        }
    }
}

let app = NSApplication.shared
app.setActivationPolicy(.regular)
let delegate = AppDelegate()
app.delegate = delegate
app.run()
