import Foundation
import GameController
import IOKit.hid

/// Polls and monitors connected USB / Bluetooth game controllers via both Apple's GameController
/// framework (MFi / Xbox / PlayStation / Switch) and IOKit HID (generic USB joysticks such as
/// Logitech WingMan, Competition Pro USB, Thrustmaster, etc.), translating directions + buttons
/// into Amiga JoyPort (Port 2) directions + Fire.
final class AmigaGameControllerManager {
    struct JoyState: Equatable {
        var up = false
        var down = false
        var left = false
        var right = false
        var fire = false
        var fire2 = false
        var cd32Buttons: UInt16 = 0
    }

    private struct HIDDeviceState {
        var name: String
        var x: Float = 0        // -1 left .. +1 right
        var y: Float = 0        // -1 up   .. +1 down
        var hatUp = false
        var hatDown = false
        var hatLeft = false
        var hatRight = false
        var dpadUp = false
        var dpadDown = false
        var dpadLeft = false
        var dpadRight = false
        var pressedButtons: Set<UInt32> = []
    }

    var onStateChanged: ((JoyState) -> Void)?
    var onPortsChanged: ((JoyState, JoyState) -> Void)?
    var onControllersChanged: ((Int, String?) -> Void)?

    private(set) var currentState = JoyState()
    private(set) var port0State = JoyState()
    private(set) var connectedCount: Int = 0
    private(set) var primaryControllerName: String?

    private let deadzone: Float = 0.35
    private var observers: [NSObjectProtocol] = []

    // IOKit HID manager for generic USB joysticks / gamepads not covered by GCController
    private var hidManager: IOHIDManager?
    private var hidStates: [UnsafeRawPointer: HIDDeviceState] = [:]

    func start() {
        let nc = NotificationCenter.default
        observers.append(nc.addObserver(forName: .GCControllerDidConnect, object: nil, queue: .main) { [weak self] _ in
            self?.refreshControllers()
        })
        observers.append(nc.addObserver(forName: .GCControllerDidDisconnect, object: nil, queue: .main) { [weak self] _ in
            self?.refreshControllers()
        })
        GCController.startWirelessControllerDiscovery(completionHandler: nil)
        startHIDManager()
        refreshControllers()
    }

    func stop() {
        GCController.stopWirelessControllerDiscovery()
        for obs in observers {
            NotificationCenter.default.removeObserver(obs)
        }
        observers.removeAll()
        stopHIDManager()
    }

    deinit {
        stop()
    }

    // MARK: - IOKit HID Generic Joystick Support

    private func startHIDManager() {
        guard hidManager == nil else { return }
        let mgr = IOHIDManagerCreate(kCFAllocatorDefault, IOOptionBits(kIOHIDOptionsTypeNone))
        let matching: [[String: Any]] = [
            [
                kIOHIDDeviceUsagePageKey as String: kHIDPage_GenericDesktop,
                kIOHIDDeviceUsageKey as String: kHIDUsage_GD_Joystick
            ],
            [
                kIOHIDDeviceUsagePageKey as String: kHIDPage_GenericDesktop,
                kIOHIDDeviceUsageKey as String: kHIDUsage_GD_GamePad
            ],
            [
                kIOHIDDeviceUsagePageKey as String: kHIDPage_GenericDesktop,
                kIOHIDDeviceUsageKey as String: kHIDUsage_GD_MultiAxisController
            ]
        ]
        IOHIDManagerSetDeviceMatchingMultiple(mgr, matching as CFArray)

        let ctx = Unmanaged.passUnretained(self).toOpaque()

        IOHIDManagerRegisterDeviceMatchingCallback(mgr, { ctx, _, _, device in
            guard let ctx = ctx else { return }
            let mgrObj = Unmanaged<AmigaGameControllerManager>.fromOpaque(ctx).takeUnretainedValue()
            mgrObj.handleHIDDeviceConnected(device)
        }, ctx)

        IOHIDManagerRegisterDeviceRemovalCallback(mgr, { ctx, _, _, device in
            guard let ctx = ctx else { return }
            let mgrObj = Unmanaged<AmigaGameControllerManager>.fromOpaque(ctx).takeUnretainedValue()
            mgrObj.handleHIDDeviceDisconnected(device)
        }, ctx)

        IOHIDManagerRegisterInputValueCallback(mgr, { ctx, _, _, value in
            guard let ctx = ctx else { return }
            let mgrObj = Unmanaged<AmigaGameControllerManager>.fromOpaque(ctx).takeUnretainedValue()
            mgrObj.handleHIDInputValue(value)
        }, ctx)

        IOHIDManagerScheduleWithRunLoop(mgr, CFRunLoopGetMain(), CFRunLoopMode.commonModes.rawValue)
        let rc = IOHIDManagerOpen(mgr, IOOptionBits(kIOHIDOptionsTypeNone))
        if rc == kIOReturnSuccess {
            hidManager = mgr
            if let devices = IOHIDManagerCopyDevices(mgr) as? Set<IOHIDDevice> {
                for dev in devices {
                    registerHIDDeviceIfNeeded(dev)
                }
            }
        } else {
            IOHIDManagerUnscheduleFromRunLoop(mgr, CFRunLoopGetMain(), CFRunLoopMode.commonModes.rawValue)
        }
    }

    private func stopHIDManager() {
        guard let mgr = hidManager else { return }
        IOHIDManagerRegisterDeviceMatchingCallback(mgr, nil, nil)
        IOHIDManagerRegisterDeviceRemovalCallback(mgr, nil, nil)
        IOHIDManagerRegisterInputValueCallback(mgr, nil, nil)
        IOHIDManagerUnscheduleFromRunLoop(mgr, CFRunLoopGetMain(), CFRunLoopMode.commonModes.rawValue)
        IOHIDManagerClose(mgr, IOOptionBits(kIOHIDOptionsTypeNone))
        hidManager = nil
        hidStates.removeAll()
    }

    private func registerHIDDeviceIfNeeded(_ device: IOHIDDevice) {
        // Avoid double-handling devices already managed natively by GameController framework.
        if GCController.supportsHIDDevice(device) {
            return
        }
        let key = UnsafeRawPointer(Unmanaged.passUnretained(device).toOpaque())
        if hidStates[key] == nil {
            let name = (IOHIDDeviceGetProperty(device, kIOHIDProductKey as CFString) as? String)
                ?? (IOHIDDeviceGetProperty(device, kIOHIDManufacturerKey as CFString) as? String)
                ?? "USB Joystick"
            hidStates[key] = HIDDeviceState(name: name)
        }
    }

    private func handleHIDDeviceConnected(_ device: IOHIDDevice) {
        registerHIDDeviceIfNeeded(device)
        refreshControllers()
    }

    private func handleHIDDeviceDisconnected(_ device: IOHIDDevice) {
        let key = UnsafeRawPointer(Unmanaged.passUnretained(device).toOpaque())
        hidStates.removeValue(forKey: key)
        refreshControllers()
    }

    private func handleHIDInputValue(_ value: IOHIDValue) {
        let element = IOHIDValueGetElement(value)
        let device = IOHIDElementGetDevice(element)
        let key = UnsafeRawPointer(Unmanaged.passUnretained(device).toOpaque())
        guard var devState = hidStates[key] else { return }

        let page = IOHIDElementGetUsagePage(element)
        let usage = IOHIDElementGetUsage(element)
        let intVal = IOHIDValueGetIntegerValue(value)

        if page == UInt32(kHIDPage_GenericDesktop) {
            let lmin = IOHIDElementGetLogicalMin(element)
            let lmax = IOHIDElementGetLogicalMax(element)

            switch Int(usage) {
            case kHIDUsage_GD_X:
                if lmax > lmin {
                    let norm = Float(intVal - lmin) / Float(lmax - lmin) * 2.0 - 1.0
                    devState.x = max(-1.0, min(1.0, norm))
                }
            case kHIDUsage_GD_Y:
                if lmax > lmin {
                    let norm = Float(intVal - lmin) / Float(lmax - lmin) * 2.0 - 1.0
                    devState.y = max(-1.0, min(1.0, norm))
                }
            case kHIDUsage_GD_Hatswitch:
                devState.hatUp = false
                devState.hatDown = false
                devState.hatLeft = false
                devState.hatRight = false
                let span = lmax - lmin + 1
                let idx = intVal - lmin
                if idx >= 0 && idx < span {
                    if span == 8 {
                        // 0=N, 1=NE, 2=E, 3=SE, 4=S, 5=SW, 6=W, 7=NW
                        devState.hatUp = (idx == 7 || idx == 0 || idx == 1)
                        devState.hatRight = (idx == 1 || idx == 2 || idx == 3)
                        devState.hatDown = (idx == 3 || idx == 4 || idx == 5)
                        devState.hatLeft = (idx == 5 || idx == 6 || idx == 7)
                    } else if span == 4 {
                        // 0=N, 1=E, 2=S, 3=W
                        devState.hatUp = (idx == 0)
                        devState.hatRight = (idx == 1)
                        devState.hatDown = (idx == 2)
                        devState.hatLeft = (idx == 3)
                    }
                }
            case kHIDUsage_GD_DPadUp:
                devState.dpadUp = (intVal != 0)
            case kHIDUsage_GD_DPadDown:
                devState.dpadDown = (intVal != 0)
            case kHIDUsage_GD_DPadLeft:
                devState.dpadLeft = (intVal != 0)
            case kHIDUsage_GD_DPadRight:
                devState.dpadRight = (intVal != 0)
            default:
                return
            }
        } else if page == UInt32(kHIDPage_Button), usage >= 1 {
            if intVal != 0 {
                devState.pressedButtons.insert(usage)
            } else {
                devState.pressedButtons.remove(usage)
            }
        } else {
            return
        }

        hidStates[key] = devState
        recomputeState()
    }

    // MARK: - Combined Controller State

    func refreshControllers() {
        let controllers = GCController.controllers()
        connectedCount = controllers.count + hidStates.count
        primaryControllerName = controllers.first?.vendorName
            ?? controllers.first?.productCategory
            ?? hidStates.values.first?.name

        for controller in controllers {
            if let ext = controller.extendedGamepad {
                ext.valueChangedHandler = { [weak self] _, _ in
                    self?.recomputeState()
                }
            } else if let micro = controller.microGamepad {
                micro.valueChangedHandler = { [weak self] _, _ in
                    self?.recomputeState()
                }
            }
        }
        recomputeState()
        onControllersChanged?(connectedCount, primaryControllerName)
    }

    func recomputeState() {
        var devices: [JoyState] = []

        for controller in GCController.controllers() {
            var st = JoyState()
            if let ext = controller.extendedGamepad {
                if ext.dpad.up.isPressed || ext.leftThumbstick.yAxis.value > deadzone { st.up = true }
                if ext.dpad.down.isPressed || ext.leftThumbstick.yAxis.value < -deadzone { st.down = true }
                if ext.dpad.left.isPressed || ext.leftThumbstick.xAxis.value < -deadzone { st.left = true }
                if ext.dpad.right.isPressed || ext.leftThumbstick.xAxis.value > deadzone { st.right = true }
                if ext.buttonA.isPressed || ext.rightTrigger.isPressed { st.fire = true }
                if ext.buttonB.isPressed || ext.buttonX.isPressed || ext.leftTrigger.isPressed { st.fire2 = true }
                var cd32: UInt16 = 0
                if ext.buttonB.isPressed { cd32 |= 0x0001 }                             // Blue
                if ext.buttonA.isPressed { cd32 |= 0x0002 }                             // Red
                if ext.buttonY.isPressed { cd32 |= 0x0004 }                             // Yellow
                if ext.buttonX.isPressed { cd32 |= 0x0008 }                             // Green
                if ext.rightShoulder.isPressed || ext.rightTrigger.isPressed { cd32 |= 0x0010 }  // Forward (R1/RT)
                if ext.leftShoulder.isPressed || ext.leftTrigger.isPressed { cd32 |= 0x0020 }    // Reverse (L1/LT)
                if ext.buttonMenu.isPressed { cd32 |= 0x0040 }                          // Play/Pause
                st.cd32Buttons = cd32
            } else if let micro = controller.microGamepad {
                if micro.dpad.up.isPressed || micro.dpad.yAxis.value > deadzone { st.up = true }
                if micro.dpad.down.isPressed || micro.dpad.yAxis.value < -deadzone { st.down = true }
                if micro.dpad.left.isPressed || micro.dpad.xAxis.value < -deadzone { st.left = true }
                if micro.dpad.right.isPressed || micro.dpad.xAxis.value > deadzone { st.right = true }
                if micro.buttonA.isPressed { st.fire = true }
                if micro.buttonX.isPressed { st.fire2 = true }
            }
            devices.append(st)
        }

        for hid in hidStates.values {
            var st = JoyState()
            if hid.y < -deadzone || hid.hatUp || hid.dpadUp { st.up = true }
            if hid.y > deadzone || hid.hatDown || hid.dpadDown { st.down = true }
            if hid.x < -deadzone || hid.hatLeft || hid.dpadLeft { st.left = true }
            if hid.x > deadzone || hid.hatRight || hid.dpadRight { st.right = true }
            if hid.pressedButtons.contains(1) { st.fire = true }
            if hid.pressedButtons.contains(where: { $0 >= 2 }) { st.fire2 = true }
            devices.append(st)
        }

        let nextPort1 = devices.count >= 1 ? devices[0] : JoyState()
        let nextPort0 = devices.count >= 2 ? devices[1] : JoyState()

        if nextPort1 != currentState || nextPort0 != port0State {
            currentState = nextPort1
            port0State = nextPort0
            onStateChanged?(nextPort1)
            onPortsChanged?(nextPort0, nextPort1)
        }
    }
}
