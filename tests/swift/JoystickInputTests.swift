import XCTest
@testable import AmigaInput
import AmigaCore

private final class MockAmigaInputSink: AmigaInputSink {
    struct JoystickCall: Equatable {
        let port: Int
        let up: Bool
        let down: Bool
        let left: Bool
        let right: Bool
        let fire: Bool
        let fire2: Bool
    }

    struct Cd32Call: Equatable {
        let port: Int
        let buttons: UInt16
    }

    struct KeyCall: Equatable {
        let rawKey: UInt8
        let pressed: Bool
    }

    struct MouseButtonCall: Equatable {
        let left: Bool
        let right: Bool
    }

    var isCD32Model: Bool
    var latestPort0: JoystickCall?
    var latestPort1: JoystickCall?
    var latestCd32Port0: UInt16 = 0
    var latestCd32Port1: UInt16 = 0
    var keyEvents: [KeyCall] = []
    var mouseButtonEvents: [MouseButtonCall] = []
    var resetCount = 0

    init(isCD32Model: Bool = true) {
        self.isCD32Model = isCD32Model
    }

    func setJoystickPort(port: Int, up: Bool, down: Bool, left: Bool, right: Bool, fire: Bool, fire2: Bool) {
        let call = JoystickCall(port: port, up: up, down: down, left: left, right: right, fire: fire, fire2: fire2)
        if port == 0 {
            latestPort0 = call
        } else {
            latestPort1 = call
        }
    }

    func setCd32Pad(port: Int, buttons: UInt16) {
        if port == 0 {
            latestCd32Port0 = buttons
        } else {
            latestCd32Port1 = buttons
        }
    }

    func sendKeyEvent(rawKey: UInt8, pressed: Bool) {
        keyEvents.append(KeyCall(rawKey: rawKey, pressed: pressed))
    }

    func setMouseButtons(left: Bool, right: Bool) {
        mouseButtonEvents.append(MouseButtonCall(left: left, right: right))
    }

    func triggerReset() {
        resetCount += 1
    }
}

final class JoystickInputMapperTests: XCTestCase {
    func testControllerPortStateDefaults() {
        let state = ControllerPortState()
        XCTAssertFalse(state.up)
        XCTAssertFalse(state.down)
        XCTAssertFalse(state.left)
        XCTAssertFalse(state.right)
        XCTAssertFalse(state.fire)
        XCTAssertFalse(state.fire2)
        XCTAssertEqual(state.cd32Buttons, 0)
    }

    func testSpaceAndIndependentLeftRightShiftTriggerFireWithoutRawkeys() {
        let sink = MockAmigaInputSink(isCD32Model: true)
        let mapper = JoystickInputMapper(sink: sink)
        mapper.joystickMode = true

        // Space (49) -> Fire / CD32 Red (0x0002), swallowed without $40 rawkey
        let swallowed = mapper.handleKeyDown(keyCode: 49, isRepeat: false, controlHeld: false, mappedRawKey: 0x40)
        XCTAssertTrue(swallowed)
        XCTAssertTrue(sink.latestPort1?.fire ?? false)
        XCTAssertEqual(sink.latestCd32Port1 & 0x0002, 0x0002)
        XCTAssertTrue(sink.keyEvents.isEmpty)

        // Repeat Space ignored
        XCTAssertFalse(mapper.handleKeyDown(keyCode: 49, isRepeat: true, controlHeld: false, mappedRawKey: 0x40))
        XCTAssertTrue(sink.keyEvents.isEmpty)

        mapper.handleKeyUp(keyCode: 49, mappedRawKey: 0x40)
        XCTAssertFalse(sink.latestPort1?.fire ?? true)
        XCTAssertEqual(sink.latestCd32Port1 & 0x0002, 0)
        XCTAssertTrue(sink.keyEvents.isEmpty)

        // Left Shift (56) -> Fire / Red, no $60 rawkey
        mapper.handleFlagsChanged(keyCode: 56, shift: true, capsLock: false, control: false, option: false, command: false)
        XCTAssertTrue(sink.latestPort1?.fire ?? false)
        XCTAssertEqual(sink.latestCd32Port1 & 0x0002, 0x0002)
        XCTAssertTrue(sink.keyEvents.isEmpty)

        // Press Right Shift (60) while Left Shift held -> Fire still active
        mapper.handleFlagsChanged(keyCode: 60, shift: true, capsLock: false, control: false, option: false, command: false)
        XCTAssertTrue(sink.latestPort1?.fire ?? false)
        XCTAssertEqual(sink.latestCd32Port1 & 0x0002, 0x0002)

        // Release Right Shift (shift flag remains true because Left Shift is still down) -> Fire stays active
        mapper.handleFlagsChanged(keyCode: 60, shift: true, capsLock: false, control: false, option: false, command: false)
        XCTAssertTrue(sink.latestPort1?.fire ?? false)
        XCTAssertEqual(sink.latestCd32Port1 & 0x0002, 0x0002)

        // Release Left Shift (shift == false) -> Fire clears, still no $60/$61 rawkeys
        mapper.handleFlagsChanged(keyCode: 56, shift: false, capsLock: false, control: false, option: false, command: false)
        XCTAssertFalse(sink.latestPort1?.fire ?? true)
        XCTAssertEqual(sink.latestCd32Port1 & 0x0002, 0)
        XCTAssertTrue(sink.keyEvents.isEmpty)
    }

    func testLeftAndRightOptionTriggerFire2EvenWhenMouseGrabbed() {
        let sink = MockAmigaInputSink(isCD32Model: true)
        let mapper = JoystickInputMapper(sink: sink)
        mapper.joystickMode = true
        mapper.mouseGrabbed = true

        // Left Option (58) -> Fire 2 / Blue (0x0001)
        mapper.handleFlagsChanged(keyCode: 58, shift: false, capsLock: false, control: false, option: true, command: false)
        XCTAssertTrue(sink.latestPort1?.fire2 ?? false)
        XCTAssertEqual(sink.latestCd32Port1 & 0x0001, 0x0001)
        XCTAssertTrue(sink.mouseButtonEvents.isEmpty)
        XCTAssertTrue(sink.keyEvents.isEmpty)

        // Also press Right Option (61) while mouseGrabbed == true -> Fire 2 active, NOT mouse RMB!
        mapper.handleFlagsChanged(keyCode: 61, shift: false, capsLock: false, control: false, option: true, command: false)
        XCTAssertTrue(sink.latestPort1?.fire2 ?? false)
        XCTAssertEqual(sink.latestCd32Port1 & 0x0001, 0x0001)
        XCTAssertTrue(sink.mouseButtonEvents.isEmpty)

        // Release Left Option while Right Option stays held -> Fire 2 stays active!
        mapper.handleFlagsChanged(keyCode: 58, shift: false, capsLock: false, control: false, option: true, command: false)
        XCTAssertTrue(sink.latestPort1?.fire2 ?? false)
        XCTAssertEqual(sink.latestCd32Port1 & 0x0001, 0x0001)

        // Release Right Option -> Fire 2 clears
        mapper.handleFlagsChanged(keyCode: 61, shift: false, capsLock: false, control: false, option: false, command: false)
        XCTAssertFalse(sink.latestPort1?.fire2 ?? true)
        XCTAssertEqual(sink.latestCd32Port1 & 0x0001, 0)
        XCTAssertTrue(sink.keyEvents.isEmpty)

        // Right Option alone while mouseGrabbed == true in [JOY] mode -> Fire 2 / Blue (regression check)
        mapper.handleFlagsChanged(keyCode: 61, shift: false, capsLock: false, control: false, option: true, command: false)
        XCTAssertTrue(sink.latestPort1?.fire2 ?? false)
        XCTAssertEqual(sink.latestCd32Port1 & 0x0001, 0x0001)
        XCTAssertTrue(sink.mouseButtonEvents.isEmpty)

        // Toggling joystickMode off mid-hold clears cleanly on release without stuck Fire 2 or RMB
        mapper.joystickMode = false
        mapper.handleFlagsChanged(keyCode: 61, shift: false, capsLock: false, control: false, option: false, command: false)
        XCTAssertFalse(sink.latestPort1?.fire2 ?? true)
        XCTAssertEqual(sink.latestCd32Port1 & 0x0001, 0)
        XCTAssertTrue(sink.mouseButtonEvents.isEmpty)

        // Outside [JOY] mode with mouseGrabbed == true, Right Option still triggers mouse RMB (rightClickKey)
        mapper.handleFlagsChanged(keyCode: 61, shift: false, capsLock: false, control: false, option: true, command: false)
        XCTAssertEqual(sink.mouseButtonEvents.last, MockAmigaInputSink.MouseButtonCall(left: false, right: true))
        XCTAssertFalse(sink.latestPort1?.fire2 ?? false)
        mapper.handleFlagsChanged(keyCode: 61, shift: false, capsLock: false, control: false, option: false, command: false)
        XCTAssertEqual(sink.mouseButtonEvents.last, MockAmigaInputSink.MouseButtonCall(left: false, right: false))
    }

    func testArrowKeysAndTogglingJoystickModeMidHold() {
        let sink = MockAmigaInputSink(isCD32Model: true)
        let mapper = JoystickInputMapper(sink: sink)
        mapper.joystickMode = true

        let cases: [(keyCode: UInt16, rawKey: UInt8, check: (MockAmigaInputSink.JoystickCall) -> Bool)] = [
            (126, 0x4C, { $0.up }),
            (125, 0x4D, { $0.down }),
            (123, 0x4F, { $0.left }),
            (124, 0x4E, { $0.right })
        ]

        for c in cases {
            XCTAssertTrue(mapper.handleKeyDown(keyCode: c.keyCode, isRepeat: false, controlHeld: false, mappedRawKey: c.rawKey))
            XCTAssertTrue(c.check(sink.latestPort1!))
            XCTAssertTrue(sink.keyEvents.isEmpty)

            mapper.handleKeyUp(keyCode: c.keyCode, mappedRawKey: c.rawKey)
            XCTAssertFalse(c.check(sink.latestPort1!))
            XCTAssertTrue(sink.keyEvents.isEmpty)
        }

        // Toggle joystickMode off while Up and Space and Shift are held -> releasing clears without rawkey leakage
        XCTAssertTrue(mapper.handleKeyDown(keyCode: 126, isRepeat: false, controlHeld: false, mappedRawKey: 0x4C))
        XCTAssertTrue(mapper.handleKeyDown(keyCode: 49, isRepeat: false, controlHeld: false, mappedRawKey: 0x40))
        mapper.handleFlagsChanged(keyCode: 56, shift: true, capsLock: false, control: false, option: false, command: false)
        XCTAssertTrue(sink.latestPort1?.up ?? false)
        XCTAssertTrue(sink.latestPort1?.fire ?? false)

        mapper.joystickMode = false
        mapper.handleKeyUp(keyCode: 126, mappedRawKey: 0x4C)
        mapper.handleKeyUp(keyCode: 49, mappedRawKey: 0x40)
        mapper.handleFlagsChanged(keyCode: 56, shift: false, capsLock: false, control: false, option: false, command: false)
        XCTAssertFalse(sink.latestPort1?.up ?? true)
        XCTAssertFalse(sink.latestPort1?.fire ?? true)
        XCTAssertTrue(sink.keyEvents.isEmpty)
    }

    func testControlIsStrictlyReservedForSwitchesAndNeverTriggersFireOrDirections() {
        let sink = MockAmigaInputSink(isCD32Model: true)
        let mapper = JoystickInputMapper(sink: sink)
        mapper.joystickMode = true

        // Control press/release sends only $63 rawkey, never touches joystick/CD32
        mapper.handleFlagsChanged(keyCode: 59, shift: false, capsLock: false, control: true, option: false, command: false)
        XCTAssertEqual(sink.keyEvents, [MockAmigaInputSink.KeyCall(rawKey: 0x63, pressed: true)])
        XCTAssertNil(sink.latestPort1)
        XCTAssertEqual(sink.latestCd32Port1, 0)

        // Control + Space, Control + Arrows, Control + Return must NOT trigger Fire, Directions, or Play
        let combos: [(UInt16, UInt8)] = [(49, 0x40), (126, 0x4C), (125, 0x4D), (123, 0x4F), (124, 0x4E), (36, 0x44), (76, 0x43)]
        for (code, raw) in combos {
            let swallowed = mapper.handleKeyDown(keyCode: code, isRepeat: false, controlHeld: true, mappedRawKey: raw)
            XCTAssertFalse(swallowed)
            XCTAssertNil(sink.latestPort1)
            XCTAssertEqual(sink.latestCd32Port1, 0)
            XCTAssertEqual(sink.keyEvents.last, MockAmigaInputSink.KeyCall(rawKey: raw, pressed: true))
            mapper.handleKeyUp(keyCode: code, mappedRawKey: raw)
            XCTAssertEqual(sink.keyEvents.last, MockAmigaInputSink.KeyCall(rawKey: raw, pressed: false))
        }

        // Release Control (Right Control keyCode 62)
        mapper.handleFlagsChanged(keyCode: 62, shift: false, capsLock: false, control: false, option: false, command: false)
        XCTAssertEqual(sink.keyEvents.last, MockAmigaInputSink.KeyCall(rawKey: 0x63, pressed: false))
    }

    func testReturnAndNumpadEnterMapToCd32PlayOnlyOnCd32Model() {
        // 1. CD32 model: Return (36) and Numpad Enter (76) set Play (0x0040) AND forward+release rawkey
        let cd32Sink = MockAmigaInputSink(isCD32Model: true)
        let cd32Mapper = JoystickInputMapper(sink: cd32Sink)
        cd32Mapper.joystickMode = true

        for (code, raw) in [(UInt16(36), UInt8(0x44)), (UInt16(76), UInt8(0x43))] {
            let swallowed = cd32Mapper.handleKeyDown(keyCode: code, isRepeat: false, controlHeld: false, mappedRawKey: raw)
            XCTAssertFalse(swallowed)
            XCTAssertEqual(cd32Sink.latestCd32Port1 & 0x0040, 0x0040)
            XCTAssertEqual(cd32Sink.keyEvents.last, MockAmigaInputSink.KeyCall(rawKey: raw, pressed: true))

            cd32Mapper.handleKeyUp(keyCode: code, mappedRawKey: raw)
            XCTAssertEqual(cd32Sink.latestCd32Port1 & 0x0040, 0)
            XCTAssertEqual(cd32Sink.keyEvents.last, MockAmigaInputSink.KeyCall(rawKey: raw, pressed: false))
        }

        // 2. Simultaneous Return (36) + Numpad Enter (76): releasing one preserves CD32 Play until both released
        XCTAssertFalse(cd32Mapper.handleKeyDown(keyCode: 36, isRepeat: false, controlHeld: false, mappedRawKey: 0x44))
        XCTAssertFalse(cd32Mapper.handleKeyDown(keyCode: 76, isRepeat: false, controlHeld: false, mappedRawKey: 0x43))
        XCTAssertEqual(cd32Sink.latestCd32Port1 & 0x0040, 0x0040)

        cd32Mapper.handleKeyUp(keyCode: 36, mappedRawKey: 0x44)
        XCTAssertEqual(cd32Sink.latestCd32Port1 & 0x0040, 0x0040)
        XCTAssertEqual(cd32Sink.keyEvents.last, MockAmigaInputSink.KeyCall(rawKey: 0x44, pressed: false))

        cd32Mapper.handleKeyUp(keyCode: 76, mappedRawKey: 0x43)
        XCTAssertEqual(cd32Sink.latestCd32Port1 & 0x0040, 0)
        XCTAssertEqual(cd32Sink.keyEvents.last, MockAmigaInputSink.KeyCall(rawKey: 0x43, pressed: false))

        // 3. Non-CD32 model (e.g., A500/A1200): Return/Enter must NOT set Play (0x0040)
        let a1200Sink = MockAmigaInputSink(isCD32Model: false)
        let a1200Mapper = JoystickInputMapper(sink: a1200Sink)
        a1200Mapper.joystickMode = true

        XCTAssertFalse(a1200Mapper.handleKeyDown(keyCode: 36, isRepeat: false, controlHeld: false, mappedRawKey: 0x44))
        XCTAssertEqual(a1200Sink.latestCd32Port1, 0)
        XCTAssertEqual(a1200Sink.keyEvents.last, MockAmigaInputSink.KeyCall(rawKey: 0x44, pressed: true))
        a1200Mapper.handleKeyUp(keyCode: 36, mappedRawKey: 0x44)
        XCTAssertEqual(a1200Sink.keyEvents.last, MockAmigaInputSink.KeyCall(rawKey: 0x44, pressed: false))
    }

    func testReleaseAllModifiersThreeFingerResetAndHwControllerMerge() {
        let sink = MockAmigaInputSink(isCD32Model: true)
        let mapper = JoystickInputMapper(sink: sink)

        // hwPort0State / hwPort1State updates propagate and merge with keyboard inputs
        mapper.hwPort0State = ControllerPortState(up: true, fire: true, cd32Buttons: 0x0004)
        XCTAssertEqual(sink.latestPort0, MockAmigaInputSink.JoystickCall(port: 0, up: true, down: false, left: false, right: false, fire: true, fire2: false))
        XCTAssertEqual(sink.latestCd32Port0, 0x0006)

        mapper.hwPort0State = ControllerPortState(up: true, fire: true, fire2: true, cd32Buttons: 0x0004)
        XCTAssertEqual(sink.latestPort0, MockAmigaInputSink.JoystickCall(port: 0, up: true, down: false, left: false, right: false, fire: true, fire2: true))
        XCTAssertEqual(sink.latestCd32Port0, 0x0007)

        mapper.hwPort1State = ControllerPortState(right: true, cd32Buttons: 0x0008)  // Green
        XCTAssertEqual(sink.latestPort1, MockAmigaInputSink.JoystickCall(port: 1, up: false, down: false, left: false, right: true, fire: false, fire2: false))
        XCTAssertEqual(sink.latestCd32Port1, 0x0008)

        // Keyboard [JOY] inputs OR with hwPort1State
        mapper.joystickMode = true
        _ = mapper.handleKeyDown(keyCode: 49, isRepeat: false, controlHeld: false, mappedRawKey: 0x40)  // Space -> Fire/Red
        mapper.handleFlagsChanged(keyCode: 58, shift: false, capsLock: false, control: false, option: true, command: false)  // Option -> Fire2/Blue
        XCTAssertTrue(sink.latestPort1?.right ?? false)
        XCTAssertTrue(sink.latestPort1?.fire ?? false)
        XCTAssertTrue(sink.latestPort1?.fire2 ?? false)
        XCTAssertEqual(sink.latestCd32Port1, 0x0008 | 0x0002 | 0x0001)

        // resetJoystickState() clears keyboard joy inputs while preserving hwPort1State
        mapper.resetJoystickState()
        XCTAssertTrue(sink.latestPort1?.right ?? false)
        XCTAssertFalse(sink.latestPort1?.fire ?? true)
        XCTAssertFalse(sink.latestPort1?.fire2 ?? true)
        XCTAssertEqual(sink.latestCd32Port1, 0x0008)

        // releaseAllModifiers() clears held Control, Alt, Command, RMB, and keyboard joystick inputs
        mapper.joystickMode = false
        mapper.mouseGrabbed = true
        mapper.handleFlagsChanged(keyCode: 59, shift: false, capsLock: false, control: true, option: false, command: false)
        mapper.handleFlagsChanged(keyCode: 61, shift: false, capsLock: false, control: true, option: true, command: false)
        sink.keyEvents.removeAll()
        sink.mouseButtonEvents.removeAll()

        mapper.releaseAllModifiers()
        XCTAssertTrue(sink.keyEvents.contains(MockAmigaInputSink.KeyCall(rawKey: 0x63, pressed: false)))
        XCTAssertEqual(sink.mouseButtonEvents.last, MockAmigaInputSink.MouseButtonCall(left: false, right: false))

        // 3-finger reset: Ctrl + Left Command (55) + Right Command (54)
        mapper.joystickMode = true
        _ = mapper.handleKeyDown(keyCode: 49, isRepeat: false, controlHeld: false, mappedRawKey: 0x40)
        XCTAssertTrue(sink.latestPort1?.fire ?? false)
        mapper.handleFlagsChanged(keyCode: 59, shift: false, capsLock: false, control: true, option: false, command: false)
        mapper.handleFlagsChanged(keyCode: 55, shift: false, capsLock: false, control: true, option: false, command: true)
        XCTAssertEqual(sink.resetCount, 0)
        mapper.handleFlagsChanged(keyCode: 54, shift: false, capsLock: false, control: true, option: false, command: true)
        XCTAssertEqual(sink.resetCount, 1)
        XCTAssertFalse(sink.latestPort1?.fire ?? true)
    }
}

final class AmigaCoreJoystickIntegrationTests: XCTestCase {
    private func writeBE16(_ buf: inout [UInt8], _ offset: Int, _ val: UInt16) {
        buf[offset] = UInt8((val >> 8) & 0xFF)
        buf[offset + 1] = UInt8(val & 0xFF)
    }

    private func writeBE32(_ buf: inout [UInt8], _ offset: Int, _ val: UInt32) {
        writeBE16(&buf, offset, UInt16((val >> 16) & 0xFFFF))
        writeBE16(&buf, offset + 2, UInt16(val & 0xFFFF))
    }

    private func buildProbeROM() -> [UInt8] {
        var rom = [UInt8](repeating: 0xFF, count: 256 * 1024)
        writeBE32(&rom, 0x0000, 0x00080000)  // SSP
        writeBE32(&rom, 0x0004, 0x00F80100)  // PC

        var p = 0x0100
        func emit16(_ w: UInt16) {
            writeBE16(&rom, p, w)
            p += 2
        }
        func emit32(_ l: UInt32) {
            writeBE32(&rom, p, l)
            p += 4
        }

        // Disable OVL and clear iteration counter at $000130
        emit16(0x13FC); emit16(0x0003); emit32(0x00BFE201)  // MOVE.B #$03, $BFE201
        emit16(0x13FC); emit16(0x0000); emit32(0x00BFE001)  // MOVE.B #$00, $BFE001
        emit16(0x42B9); emit32(0x00000130)                  // CLR.L $000130

        let loopTopPC = UInt32(0x00F80000 + p)
        // Non-shift sampling: POTGO=$FF00 -> read CIA-A PRA ($BFE001), POTGOR ($DFF016), JOY1DAT ($DFF00C)
        emit16(0x33FC); emit16(0xFF00); emit32(0x00DFF034)  // MOVE.W #$FF00, $DFF034
        emit16(0x13F9); emit32(0x00BFE001); emit32(0x00000100)  // MOVE.B $BFE001, $000100
        emit16(0x33F9); emit32(0x00DFF016); emit32(0x00000104)  // MOVE.W $DFF016, $000104
        emit16(0x33F9); emit32(0x00DFF00C); emit32(0x00000106)  // MOVE.W $DFF00C, $000106

        // CD32 9-bit serial shift read via DDRA open-drain into $000110..$000120
        emit16(0x13FC); emit16(0x0003); emit32(0x00BFE201)  // MOVE.B #$03, $BFE201 (bit 7 input)
        emit16(0x13FC); emit16(0x0000); emit32(0x00BFE001)  // MOVE.B #$00, $BFE001 (latch 0)
        emit16(0x33FC); emit16(0x6F00); emit32(0x00DFF034)  // MOVE.W #$6F00, $DFF034 (Port 1 shift mode)
        emit16(0x41F9); emit32(0x00000110)                  // LEA $000110, A0
        emit16(0x7208)                                      // MOVEQ #8, D1
        let shiftLoopPC = UInt32(0x00F80000 + p)
        emit16(0x30F9); emit32(0x00DFF016)                  // MOVE.W $DFF016, (A0)+
        emit16(0x13FC); emit16(0x0083); emit32(0x00BFE201)  // MOVE.B #$83, $BFE201 (drive clk low)
        emit16(0x13FC); emit16(0x0003); emit32(0x00BFE201)  // MOVE.B #$03, $BFE201 (pull-up 0->1 clk)
        let dbfDisp = Int16(truncatingIfNeeded: Int32(shiftLoopPC) - Int32(0x00F80000 + p + 2))
        emit16(0x51C9); emit16(UInt16(bitPattern: dbfDisp))  // DBF D1, shiftLoop
        emit16(0x33FC); emit16(0xFF00); emit32(0x00DFF034)  // MOVE.W #$FF00, $DFF034
        emit16(0x52B9); emit32(0x00000130)                  // ADDQ.L #1, $000130
        let braDisp = Int16(truncatingIfNeeded: Int32(loopTopPC) - Int32(0x00F80000 + p + 2))
        emit16(0x6000); emit16(UInt16(bitPattern: braDisp))  // BRA.W loopTop

        return rom
    }

    private func peekBE16(_ machine: OpaquePointer, _ addr: UInt32) -> UInt16 {
        let hi = UInt16(amiga_peek_ram8(machine, addr))
        let lo = UInt16(amiga_peek_ram8(machine, addr + 1))
        return (hi << 8) | lo
    }

    private func peekBE32(_ machine: OpaquePointer, _ addr: UInt32) -> UInt32 {
        let hi = UInt32(peekBE16(machine, addr))
        let lo = UInt32(peekBE16(machine, addr + 2))
        return (hi << 16) | lo
    }

    private func runFullSampleCycles(_ machine: OpaquePointer, count: UInt32 = 2) {
        let start = peekBE32(machine, 0x000130)
        var steps = 0
        while peekBE32(machine, 0x000130) < start + count && steps < 10000 {
            _ = amiga_step_cpu(machine)
            steps += 1
        }
        XCTAssertGreaterThanOrEqual(peekBE32(machine, 0x000130), start + count)
    }

    private func readShiftBitmask(_ machine: OpaquePointer) -> UInt16 {
        var mask: UInt16 = 0
        for i in 0..<9 {
            let pot = peekBE16(machine, 0x000110 + UInt32(i * 2))
            if (pot & 0x4000) == 0 {
                mask |= UInt16(1 << i)
            }
        }
        return mask
    }

    func testJoystickMapperReachesEmulatedCd32HardwareRegisters() {
        guard let machine = amiga_create() else {
            XCTFail("amiga_create returned nil")
            return
        }
        defer { amiga_destroy(machine) }

        amiga_set_model(machine, 4)  // CD32
        let rom = buildProbeROM()
        let loaded = rom.withUnsafeBytes { rawBuf -> Int32 in
            guard let ptr = rawBuf.baseAddress?.assumingMemoryBound(to: UInt8.self) else { return 0 }
            return amiga_load_rom(machine, ptr, rom.count)
        }
        XCTAssertEqual(loaded, 1)
        amiga_reset(machine)

        let sink = AmigaCoreInputSink(machine: machine)
        let mapper = JoystickInputMapper(sink: sink)
        mapper.joystickMode = true
        mapper.mouseGrabbed = true

        // 0. Idle state: /FIR1 high (bit 7 = 1), POTGOR bit 14 high (0x4000), JOY1DAT = 0, shift = ID bit 8 only (0x0100)
        runFullSampleCycles(machine)
        XCTAssertEqual(amiga_peek_ram8(machine, 0x000100) & 0x80, 0x80)
        XCTAssertEqual(peekBE16(machine, 0x000104) & 0x4000, 0x4000)
        XCTAssertEqual(peekBE16(machine, 0x000106), 0x0000)
        XCTAssertEqual(readShiftBitmask(machine), 0x0100)

        // 1. Space (49) -> CIA-A PRA bit 7 low (0x00) and CD32 Red (bit 1 = 0x0002)
        mapper.handleKeyDown(keyCode: 49, isRepeat: false, controlHeld: false, mappedRawKey: 0x40)
        runFullSampleCycles(machine)
        XCTAssertEqual(amiga_peek_ram8(machine, 0x000100) & 0x80, 0x00)
        XCTAssertEqual(readShiftBitmask(machine), 0x0102)
        mapper.handleKeyUp(keyCode: 49, mappedRawKey: 0x40)

        // 2. Left Shift (56) -> CIA-A PRA bit 7 low and CD32 Red (0x0002)
        mapper.handleFlagsChanged(keyCode: 56, shift: true, capsLock: false, control: false, option: false, command: false)
        runFullSampleCycles(machine)
        XCTAssertEqual(amiga_peek_ram8(machine, 0x000100) & 0x80, 0x00)
        XCTAssertEqual(readShiftBitmask(machine), 0x0102)
        mapper.handleFlagsChanged(keyCode: 56, shift: false, capsLock: false, control: false, option: false, command: false)

        // 3. Right Option (61) while mouseGrabbed == true -> POTGOR bit 14 low (0x0000) and CD32 Blue (bit 0 = 0x0001)
        mapper.handleFlagsChanged(keyCode: 61, shift: false, capsLock: false, control: false, option: true, command: false)
        runFullSampleCycles(machine)
        XCTAssertEqual(peekBE16(machine, 0x000104) & 0x4000, 0x0000)
        XCTAssertEqual(readShiftBitmask(machine), 0x0101)
        mapper.handleFlagsChanged(keyCode: 61, shift: false, capsLock: false, control: false, option: false, command: false)

        // 4. Return (36) on CD32 -> CD32 Play (bit 6 = 0x0040)
        mapper.handleKeyDown(keyCode: 36, isRepeat: false, controlHeld: false, mappedRawKey: 0x44)
        runFullSampleCycles(machine)
        XCTAssertEqual(readShiftBitmask(machine), 0x0140)
        mapper.handleKeyUp(keyCode: 36, mappedRawKey: 0x44)

        // 5. Arrow keys -> JOY1DAT ($DFF00C)
        mapper.handleKeyDown(keyCode: 124, isRepeat: false, controlHeld: false, mappedRawKey: 0x4E)  // Right
        runFullSampleCycles(machine)
        XCTAssertEqual(peekBE16(machine, 0x000106), 0x0003)
        mapper.handleKeyUp(keyCode: 124, mappedRawKey: 0x4E)

        mapper.handleKeyDown(keyCode: 126, isRepeat: false, controlHeld: false, mappedRawKey: 0x4C)  // Up
        runFullSampleCycles(machine)
        XCTAssertEqual(peekBE16(machine, 0x000106), 0x0100)
        mapper.handleKeyUp(keyCode: 126, mappedRawKey: 0x4C)

        // 6. Control + Space / Arrows / Return must NOT trigger Fire, JOY1DAT, or CD32 Play
        mapper.handleFlagsChanged(keyCode: 59, shift: false, capsLock: false, control: true, option: false, command: false)
        mapper.handleKeyDown(keyCode: 49, isRepeat: false, controlHeld: true, mappedRawKey: 0x40)
        mapper.handleKeyDown(keyCode: 124, isRepeat: false, controlHeld: true, mappedRawKey: 0x4E)
        mapper.handleKeyDown(keyCode: 36, isRepeat: false, controlHeld: true, mappedRawKey: 0x44)
        runFullSampleCycles(machine)
        XCTAssertEqual(amiga_peek_ram8(machine, 0x000100) & 0x80, 0x80)
        XCTAssertEqual(peekBE16(machine, 0x000104) & 0x4000, 0x4000)
        XCTAssertEqual(peekBE16(machine, 0x000106), 0x0000)
        XCTAssertEqual(readShiftBitmask(machine), 0x0100)

        // 7. Port 0 hwPort0State (fire + fire2 + cd32Buttons) must not be clobbered by setCd32Pad(port: 0, ...)
        mapper.hwPort0State = ControllerPortState(fire: true, fire2: true, cd32Buttons: 0x0004)
        runFullSampleCycles(machine)
        XCTAssertEqual(amiga_peek_ram8(machine, 0x000100) & 0x40, 0x00)       // /FIR0 low
        XCTAssertEqual(peekBE16(machine, 0x000104) & 0x0400, 0x0000)           // POTGOR bit 10 (/DATLY) low
        mapper.hwPort0State = ControllerPortState()
        runFullSampleCycles(machine)
        XCTAssertEqual(amiga_peek_ram8(machine, 0x000100) & 0x40, 0x40)       // /FIR0 released
        XCTAssertEqual(peekBE16(machine, 0x000104) & 0x0400, 0x0400)           // POTGOR bit 10 released

        // 8. Z (Yellow), X (Red), C (Blue), S (Green), A (Rewind), D (Forward) map to CD32 pad bits
        let cd32Extra: [(UInt16, UInt8, UInt16)] = [
            (6, 0x31, 0x0004),   // Z -> Yellow
            (7, 0x32, 0x0002),   // X -> Red
            (8, 0x33, 0x0001),   // C -> Blue
            (1, 0x21, 0x0008),   // S -> Green
            (2, 0x22, 0x0010),   // D -> Forward
            (0, 0x20, 0x0020)    // A -> Rewind
        ]
        for (code, raw, expectedBit) in cd32Extra {
            XCTAssertTrue(mapper.handleKeyDown(keyCode: code, isRepeat: false, controlHeld: false, mappedRawKey: raw))
            runFullSampleCycles(machine)
            XCTAssertEqual(readShiftBitmask(machine) & expectedBit, expectedBit, "CD32 bit \(expectedBit) should be set for keyCode \(code)")
            mapper.handleKeyUp(keyCode: code, mappedRawKey: raw)
            runFullSampleCycles(machine)
            XCTAssertEqual(readShiftBitmask(machine) & expectedBit, 0)
        }
    }
}
