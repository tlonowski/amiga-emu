import Foundation
import AmigaCore

public protocol AmigaInputSink: AnyObject {
    func setJoystickPort(port: Int, up: Bool, down: Bool, left: Bool, right: Bool, fire: Bool, fire2: Bool)
    func setCd32Pad(port: Int, buttons: UInt16)
    func sendKeyEvent(rawKey: UInt8, pressed: Bool)
    func setMouseButtons(left: Bool, right: Bool)
    func triggerReset()
    var isCD32Model: Bool { get }
}

public final class AmigaCoreInputSink: AmigaInputSink {
    private let machine: OpaquePointer

    public init(machine: OpaquePointer) {
        self.machine = machine
    }

    public func setJoystickPort(port: Int, up: Bool, down: Bool, left: Bool, right: Bool, fire: Bool, fire2: Bool) {
        amiga_set_joystick_port(
            machine,
            Int32(port),
            up ? 1 : 0,
            down ? 1 : 0,
            left ? 1 : 0,
            right ? 1 : 0,
            fire ? 1 : 0,
            fire2 ? 1 : 0
        )
    }

    public func setCd32Pad(port: Int, buttons: UInt16) {
        amiga_set_cd32_pad(machine, Int32(port), buttons)
    }

    public func sendKeyEvent(rawKey: UInt8, pressed: Bool) {
        amiga_key_event(machine, rawKey, pressed ? 1 : 0)
    }

    public func setMouseButtons(left: Bool, right: Bool) {
        amiga_mouse_buttons(machine, left ? 1 : 0, right ? 1 : 0)
    }

    public func triggerReset() {
        amiga_reset(machine)
    }

    public var isCD32Model: Bool {
        amiga_get_model(machine) == 4
    }
}

public struct ControllerPortState: Equatable {
    public var up: Bool
    public var down: Bool
    public var left: Bool
    public var right: Bool
    public var fire: Bool
    public var fire2: Bool
    public var cd32Buttons: UInt16

    public init(
        up: Bool = false,
        down: Bool = false,
        left: Bool = false,
        right: Bool = false,
        fire: Bool = false,
        fire2: Bool = false,
        cd32Buttons: UInt16 = 0
    ) {
        self.up = up
        self.down = down
        self.left = left
        self.right = right
        self.fire = fire
        self.fire2 = fire2
        self.cd32Buttons = cd32Buttons
    }
}

public final class JoystickInputMapper {
    private let sink: AmigaInputSink

    public var joystickMode: Bool = false
    public var mouseGrabbed: Bool = false
    public var rightClickKey: Bool = false
    public var rightClickPhysical: Bool = false
    public var rightClickCtrl: Bool = false
    public var rightClickOther: Bool = false
    public var mouseLeft: Bool = false

    public var hwPort0State: ControllerPortState = ControllerPortState() {
        didSet { pushJoystickState() }
    }

    public var hwPort1State: ControllerPortState = ControllerPortState() {
        didSet { pushJoystickState() }
    }

    private var joyUp = false
    private var joyDown = false
    private var joyLeft = false
    private var joyRight = false
    private var joyFireSpace = false
    private var returnPlayJoy = false
    private var numpadEnterPlayJoy = false
    private var joyCd32Play: Bool { returnPlayJoy || numpadEnterPlayJoy }

    private var leftShiftJoy = false
    private var rightShiftJoy = false
    private var joyFireShift: Bool { leftShiftJoy || rightShiftJoy }

    private var leftOptionJoy = false
    private var rightOptionJoy = false
    private var joyCd32RedX = false
    private var joyCd32BlueC = false
    private var joyCd32Yellow = false
    private var joyCd32Green = false
    private var joyCd32Forward = false
    private var joyCd32Rewind = false
    private var joyFire2: Bool { leftOptionJoy || rightOptionJoy || joyCd32BlueC }

    private var leftShiftKey = false
    private var rightShiftKey = false
    private var leftOptionKey = false
    private var rightOptionKey = false
    private var leftCommandDown = false
    private var rightCommandDown = false
    private var capsLockDown = false
    private var controlDown = false
    private var threeFingerResetActive = false

    private var swallowedJoyKeyCodes: Set<UInt16> = []
    private var forwardedRawKeys: [UInt16: UInt8] = [:]
    private var commandHeldKeyCodes: Set<UInt16> = []

    public init(sink: AmigaInputSink) {
        self.sink = sink
    }

    public func pushMouseButtons() {
        let mouseRight = rightClickPhysical || rightClickCtrl || rightClickKey || rightClickOther
        sink.setMouseButtons(left: mouseLeft, right: mouseRight)
    }

    public func pushJoystickState() {
        let up = joyUp || hwPort1State.up
        let down = joyDown || hwPort1State.down
        let left = joyLeft || hwPort1State.left
        let right = joyRight || hwPort1State.right
        let fire = joyFireShift || joyFireSpace || joyCd32RedX || hwPort1State.fire
        let fire2 = joyFire2 || hwPort1State.fire2

        sink.setJoystickPort(
            port: 1,
            up: up,
            down: down,
            left: left,
            right: right,
            fire: fire,
            fire2: fire2
        )
        sink.setJoystickPort(
            port: 0,
            up: hwPort0State.up,
            down: hwPort0State.down,
            left: hwPort0State.left,
            right: hwPort0State.right,
            fire: hwPort0State.fire,
            fire2: hwPort0State.fire2
        )

        var cd32Port1 = hwPort1State.cd32Buttons
        if fire { cd32Port1 |= 0x0002 }
        if fire2 { cd32Port1 |= 0x0001 }
        if joyCd32Yellow { cd32Port1 |= 0x0004 }
        if joyCd32Green { cd32Port1 |= 0x0008 }
        if joyCd32Forward { cd32Port1 |= 0x0010 }
        if joyCd32Rewind { cd32Port1 |= 0x0020 }
        if joyCd32Play { cd32Port1 |= 0x0040 }
        sink.setCd32Pad(port: 1, buttons: cd32Port1)

        var cd32Port0 = hwPort0State.cd32Buttons
        if hwPort0State.fire { cd32Port0 |= 0x0002 }
        if hwPort0State.fire2 { cd32Port0 |= 0x0001 }
        sink.setCd32Pad(port: 0, buttons: cd32Port0)
    }

    public func resetJoystickState() {
        joyUp = false
        joyDown = false
        joyLeft = false
        joyRight = false
        leftShiftJoy = false
        rightShiftJoy = false
        joyFireSpace = false
        leftOptionJoy = false
        rightOptionJoy = false
        joyCd32RedX = false
        joyCd32BlueC = false
        joyCd32Yellow = false
        joyCd32Green = false
        joyCd32Forward = false
        joyCd32Rewind = false
        returnPlayJoy = false
        numpadEnterPlayJoy = false
        pushJoystickState()
    }

    public func releaseAllModifiers() {
        if leftShiftKey {
            leftShiftKey = false
            sink.sendKeyEvent(rawKey: 0x60, pressed: false)
        }
        if rightShiftKey {
            rightShiftKey = false
            sink.sendKeyEvent(rawKey: 0x61, pressed: false)
        }
        if controlDown {
            controlDown = false
            sink.sendKeyEvent(rawKey: 0x63, pressed: false)
        }
        if leftOptionKey {
            leftOptionKey = false
            sink.sendKeyEvent(rawKey: 0x64, pressed: false)
        }
        if rightOptionKey {
            rightOptionKey = false
            sink.sendKeyEvent(rawKey: 0x65, pressed: false)
        }
        if leftCommandDown {
            leftCommandDown = false
            sink.sendKeyEvent(rawKey: 0x66, pressed: false)
        }
        if rightCommandDown {
            rightCommandDown = false
            sink.sendKeyEvent(rawKey: 0x67, pressed: false)
        }
        releaseCommandHeldKeys()
        threeFingerResetActive = false
        if rightClickKey || rightClickCtrl {
            rightClickKey = false
            rightClickCtrl = false
            pushMouseButtons()
        }
        resetJoystickState()
    }

    @discardableResult
    public func handleKeyDown(keyCode: UInt16, isRepeat: Bool, controlHeld: Bool, mappedRawKey: UInt8?) -> Bool {
        if isRepeat { return false }

        if joystickMode && !controlHeld {
            switch keyCode {
            case 126:
                joyUp = true
                swallowedJoyKeyCodes.insert(keyCode)
                pushJoystickState()
                return true
            case 125:
                joyDown = true
                swallowedJoyKeyCodes.insert(keyCode)
                pushJoystickState()
                return true
            case 123:
                joyLeft = true
                swallowedJoyKeyCodes.insert(keyCode)
                pushJoystickState()
                return true
            case 124:
                joyRight = true
                swallowedJoyKeyCodes.insert(keyCode)
                pushJoystickState()
                return true
            case 49:
                joyFireSpace = true
                swallowedJoyKeyCodes.insert(keyCode)
                pushJoystickState()
                return true
            case 36:
                if sink.isCD32Model {
                    returnPlayJoy = true
                    pushJoystickState()
                }
            case 76:
                if sink.isCD32Model {
                    numpadEnterPlayJoy = true
                    pushJoystickState()
                }
            case 6:  // Z -> CD32 Yellow
                if sink.isCD32Model {
                    joyCd32Yellow = true
                    swallowedJoyKeyCodes.insert(keyCode)
                    pushJoystickState()
                    return true
                }
            case 7:  // X -> CD32 Red (Fire)
                if sink.isCD32Model {
                    joyCd32RedX = true
                    swallowedJoyKeyCodes.insert(keyCode)
                    pushJoystickState()
                    return true
                }
            case 8:  // C -> CD32 Blue (Fire 2)
                if sink.isCD32Model {
                    joyCd32BlueC = true
                    swallowedJoyKeyCodes.insert(keyCode)
                    pushJoystickState()
                    return true
                }
            case 1:  // S -> CD32 Green
                if sink.isCD32Model {
                    joyCd32Green = true
                    swallowedJoyKeyCodes.insert(keyCode)
                    pushJoystickState()
                    return true
                }
            case 0:  // A -> CD32 Rewind (L1)
                if sink.isCD32Model {
                    joyCd32Rewind = true
                    swallowedJoyKeyCodes.insert(keyCode)
                    pushJoystickState()
                    return true
                }
            case 2:  // D -> CD32 Forward (R1)
                if sink.isCD32Model {
                    joyCd32Forward = true
                    swallowedJoyKeyCodes.insert(keyCode)
                    pushJoystickState()
                    return true
                }
            default:
                break
            }
        }

        if let raw = mappedRawKey {
            forwardedRawKeys[keyCode] = raw
            if leftCommandDown || rightCommandDown {
                commandHeldKeyCodes.insert(keyCode)
            }
            sink.sendKeyEvent(rawKey: raw, pressed: true)
        }
        return false
    }

    private func releaseCommandHeldKeys() {
        for kc in commandHeldKeyCodes {
            if let raw = forwardedRawKeys.removeValue(forKey: kc) {
                sink.sendKeyEvent(rawKey: raw, pressed: false)
            }
        }
        commandHeldKeyCodes.removeAll()
    }

    public func handleKeyUp(keyCode: UInt16, mappedRawKey: UInt8?) {
        commandHeldKeyCodes.remove(keyCode)
        switch keyCode {
        case 126, 125, 123, 124, 49, 6, 7, 8, 1, 0, 2:
            var changed = false
            switch keyCode {
            case 126:
                if joyUp { joyUp = false; changed = true }
            case 125:
                if joyDown { joyDown = false; changed = true }
            case 123:
                if joyLeft { joyLeft = false; changed = true }
            case 124:
                if joyRight { joyRight = false; changed = true }
            case 49:
                if joyFireSpace { joyFireSpace = false; changed = true }
            case 6:
                if joyCd32Yellow { joyCd32Yellow = false; changed = true }
            case 7:
                if joyCd32RedX { joyCd32RedX = false; changed = true }
            case 8:
                if joyCd32BlueC { joyCd32BlueC = false; changed = true }
            case 1:
                if joyCd32Green { joyCd32Green = false; changed = true }
            case 0:
                if joyCd32Rewind { joyCd32Rewind = false; changed = true }
            case 2:
                if joyCd32Forward { joyCd32Forward = false; changed = true }
            default:
                break
            }
            if changed {
                pushJoystickState()
            }
            if swallowedJoyKeyCodes.remove(keyCode) != nil {
                return
            }
            if let raw = forwardedRawKeys.removeValue(forKey: keyCode) {
                sink.sendKeyEvent(rawKey: raw, pressed: false)
                return
            }
            if !joystickMode, let raw = mappedRawKey {
                sink.sendKeyEvent(rawKey: raw, pressed: false)
            }
            return
        case 36, 76:
            var changed = false
            if keyCode == 36 && returnPlayJoy {
                returnPlayJoy = false
                changed = true
            } else if keyCode == 76 && numpadEnterPlayJoy {
                numpadEnterPlayJoy = false
                changed = true
            }
            if changed {
                pushJoystickState()
            }
            if let raw = forwardedRawKeys.removeValue(forKey: keyCode) {
                sink.sendKeyEvent(rawKey: raw, pressed: false)
            }
            return
        default:
            if let raw = forwardedRawKeys.removeValue(forKey: keyCode) ?? mappedRawKey {
                sink.sendKeyEvent(rawKey: raw, pressed: false)
            }
        }
    }

    public func handleFlagsChanged(
        keyCode: UInt16,
        shift: Bool,
        capsLock: Bool,
        control: Bool,
        option: Bool,
        command: Bool
    ) {
        // Shift -> Amiga Left Shift ($60) / Right Shift ($61) or Joystick Fire 1 in joystickMode
        let leftShiftAny = leftShiftJoy || leftShiftKey
        let rightShiftAny = rightShiftJoy || rightShiftKey
        if !shift {
            if leftShiftAny || rightShiftAny {
                let hadJoy = leftShiftJoy || rightShiftJoy
                leftShiftJoy = false
                rightShiftJoy = false
                if leftShiftKey {
                    leftShiftKey = false
                    sink.sendKeyEvent(rawKey: 0x60, pressed: false)
                }
                if rightShiftKey {
                    rightShiftKey = false
                    sink.sendKeyEvent(rawKey: 0x61, pressed: false)
                }
                if hadJoy {
                    pushJoystickState()
                }
            }
        } else {
            if keyCode == 60 {
                if !rightShiftAny {
                    if joystickMode {
                        rightShiftJoy = true
                        pushJoystickState()
                    } else {
                        rightShiftKey = true
                        sink.sendKeyEvent(rawKey: 0x61, pressed: true)
                    }
                } else if leftShiftAny {
                    if rightShiftJoy {
                        rightShiftJoy = false
                        pushJoystickState()
                    }
                    if rightShiftKey {
                        rightShiftKey = false
                        sink.sendKeyEvent(rawKey: 0x61, pressed: false)
                    }
                }
            } else if keyCode == 56 || (!leftShiftAny && !rightShiftAny) {
                if !leftShiftAny {
                    if joystickMode {
                        leftShiftJoy = true
                        pushJoystickState()
                    } else {
                        leftShiftKey = true
                        sink.sendKeyEvent(rawKey: 0x60, pressed: true)
                    }
                } else if rightShiftAny {
                    if leftShiftJoy {
                        leftShiftJoy = false
                        pushJoystickState()
                    }
                    if leftShiftKey {
                        leftShiftKey = false
                        sink.sendKeyEvent(rawKey: 0x60, pressed: false)
                    }
                }
            }
        }

        // Caps Lock -> Amiga Caps Lock ($62)
        if capsLock != capsLockDown {
            capsLockDown = capsLock
            sink.sendKeyEvent(rawKey: 0x62, pressed: capsLock)
        }

        // Control -> Amiga Control ($63); strictly reserved for switches, never triggers Fire/directions
        if control != controlDown {
            controlDown = control
            sink.sendKeyEvent(rawKey: 0x63, pressed: control)
        }

        // Option -> Amiga Left Alt ($64) / Right Alt ($65), Right Option = RMB when mouseGrabbed (!joystickMode),
        // or BOTH Left & Right Option = Fire 2 / CD32 Blue in joystickMode (independent of mouseGrabbed).
        let leftOptAny = leftOptionJoy || leftOptionKey
        let rightOptAny = rightOptionJoy || rightOptionKey || rightClickKey
        if !option {
            if leftOptAny || rightOptAny {
                let hadJoy = leftOptionJoy || rightOptionJoy
                leftOptionJoy = false
                rightOptionJoy = false
                if hadJoy {
                    pushJoystickState()
                }
                if leftOptionKey {
                    leftOptionKey = false
                    sink.sendKeyEvent(rawKey: 0x64, pressed: false)
                }
                if rightOptionKey {
                    rightOptionKey = false
                    sink.sendKeyEvent(rawKey: 0x65, pressed: false)
                }
                if rightClickKey {
                    rightClickKey = false
                    pushMouseButtons()
                }
            }
        } else {
            if keyCode == 61 {
                if !rightOptAny {
                    if joystickMode {
                        rightOptionJoy = true
                        pushJoystickState()
                    } else if mouseGrabbed || rightClickKey {
                        rightClickKey = true
                        pushMouseButtons()
                    } else {
                        rightOptionKey = true
                        sink.sendKeyEvent(rawKey: 0x65, pressed: true)
                    }
                } else if leftOptAny {
                    if rightOptionJoy {
                        rightOptionJoy = false
                        pushJoystickState()
                    }
                    if rightOptionKey {
                        rightOptionKey = false
                        sink.sendKeyEvent(rawKey: 0x65, pressed: false)
                    }
                    if rightClickKey {
                        rightClickKey = false
                        pushMouseButtons()
                    }
                }
            } else if keyCode == 58 || (!leftOptAny && !rightOptAny) {
                if !leftOptAny {
                    if joystickMode {
                        leftOptionJoy = true
                        pushJoystickState()
                    } else {
                        leftOptionKey = true
                        sink.sendKeyEvent(rawKey: 0x64, pressed: true)
                    }
                } else if rightOptAny {
                    if leftOptionJoy {
                        leftOptionJoy = false
                        pushJoystickState()
                    }
                    if leftOptionKey {
                        leftOptionKey = false
                        sink.sendKeyEvent(rawKey: 0x64, pressed: false)
                    }
                }
            }
        }

        // Command -> Amiga Left "A" ($66) / Right "A" ($67)
        if !command {
            // macOS AppKit swallows keyUp events for keys released while Command is held;
            // explicitly release them when Command goes up so they never get stuck.
            releaseCommandHeldKeys()
            if leftCommandDown {
                leftCommandDown = false
                sink.sendKeyEvent(rawKey: 0x66, pressed: false)
            }
            if rightCommandDown {
                rightCommandDown = false
                sink.sendKeyEvent(rawKey: 0x67, pressed: false)
            }
        } else {
            if keyCode == 54 {
                if !rightCommandDown {
                    rightCommandDown = true
                    sink.sendKeyEvent(rawKey: 0x67, pressed: true)
                } else if leftCommandDown {
                    rightCommandDown = false
                    sink.sendKeyEvent(rawKey: 0x67, pressed: false)
                }
            } else if keyCode == 55 || (!leftCommandDown && !rightCommandDown) {
                if !leftCommandDown {
                    leftCommandDown = true
                    sink.sendKeyEvent(rawKey: 0x66, pressed: true)
                } else if rightCommandDown {
                    leftCommandDown = false
                    sink.sendKeyEvent(rawKey: 0x66, pressed: false)
                }
            }
        }

        // Ctrl + Left Amiga + Right Amiga = classic 3-finger Amiga keyboard reset
        let threeFingerNow = control && leftCommandDown && rightCommandDown
        if threeFingerNow && !threeFingerResetActive {
            threeFingerResetActive = true
            sink.triggerReset()
            resetJoystickState()
        } else if !threeFingerNow {
            threeFingerResetActive = false
        }
    }
}
