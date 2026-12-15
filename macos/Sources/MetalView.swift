import AppKit
import Metal
import MetalKit
import AmigaCore

final class AmigaMetalView: MTKView, MTKViewDelegate {
    private var commandQueue: MTLCommandQueue!
    private var pipelineState: MTLRenderPipelineState!
    private var screenTexture: MTLTexture!

    private let machine: OpaquePointer
    private var fbWidth = Int(amiga_fb_width())
    private var fbHeight = Int(amiga_fb_height())
    private var lastFrameTime: CFTimeInterval = 0
    private var frameAcc: Double = 0
    private var didPrebuffer: Bool = false
    var isFrozen: Bool = false
    var warpMode: Bool = false
    var slomoEnabled: Bool = false
    var slomoFactor: Double = 0.475
    var joystickMode: Bool = false
    var stretchWidescreen: Bool = false
    var crtScanlines: Bool = false
    var onMouseGrabChanged: ((Bool) -> Void)?
    private var mouseEventMonitor: Any?
    var mouseGrabbed: Bool = false {
        didSet {
            guard mouseGrabbed != oldValue else { return }
            if mouseGrabbed {
                if let src = CGEventSource(stateID: .hidSystemState) {
                    src.localEventsSuppressionInterval = 0.0
                }
                warpCursorToCenter()
                CGAssociateMouseAndMouseCursorPosition(boolean_t(0))
                NSCursor.hide()
                if mouseEventMonitor == nil {
                    mouseEventMonitor = NSEvent.addLocalMonitorForEvents(
                        matching: [.mouseMoved, .leftMouseDragged, .rightMouseDragged]
                    ) { [weak self] event in
                        guard let self = self, self.mouseGrabbed else { return event }
                        self.sendMouseDelta(event)
                        return event
                    }
                }
            } else {
                if let monitor = mouseEventMonitor {
                    NSEvent.removeMonitor(monitor)
                    mouseEventMonitor = nil
                }
                CGAssociateMouseAndMouseCursorPosition(boolean_t(1))
                NSCursor.unhide()
            }
            onMouseGrabChanged?(mouseGrabbed)
        }
    }

    private func warpCursorToCenter() {
        guard let win = window, let screen = win.screen ?? NSScreen.main else { return }
        let viewRect = convert(bounds, to: nil)
        let winRect = win.convertToScreen(viewRect)
        let screenTop = NSScreen.screens.first?.frame.maxY ?? screen.frame.maxY
        let centerQuartz = CGPoint(x: winRect.midX, y: screenTop - winRect.midY)
        CGWarpMouseCursorPosition(centerQuartz)
    }

    private var joyUp = false
    private var joyDown = false
    private var joyLeft = false
    private var joyRight = false
    private var joyFire = false
    private var joyFire2 = false
    private var hwJoyState = AmigaGameControllerManager.JoyState()
    private var hwPort0State = AmigaGameControllerManager.JoyState()
    var onControllerStatusChanged: ((Int, String?) -> Void)?
    private let gameControllerManager = AmigaGameControllerManager()
    private var mouseLeft = false
    private var mouseRight = false
    private var rightClickPhysical = false
    private var rightClickCtrl = false
    private var rightClickKey = false
    private var rightClickOther = false
    private var rightClickDownAt: CFAbsoluteTime = 0
    private var rightClickReleaseWork: DispatchWorkItem?

    private func pushMouseButtons() {
        mouseRight = rightClickPhysical || rightClickCtrl || rightClickKey || rightClickOther
        amiga_mouse_buttons(machine, mouseLeft ? 1 : 0, mouseRight ? 1 : 0)
    }
    private var mouseAccX: Double = 0
    private var mouseAccY: Double = 0
    private var prevModifiers: NSEvent.ModifierFlags = []

    override var acceptsFirstResponder: Bool { true }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        for area in trackingAreas {
            removeTrackingArea(area)
        }
        let area = NSTrackingArea(
            rect: bounds,
            options: [.mouseMoved, .activeInKeyWindow, .inVisibleRect],
            owner: self,
            userInfo: nil
        )
        addTrackingArea(area)
    }

    private func sendMouseDelta(_ event: NSEvent) {
        mouseAccX += event.deltaX
        mouseAccY += event.deltaY
        let dx = Int32(mouseAccX.rounded(.towardZero))
        let dy = Int32(mouseAccY.rounded(.towardZero))
        if dx != 0 || dy != 0 {
            mouseAccX -= Double(dx)
            mouseAccY -= Double(dy)
            let clampedDx = max(-60, min(60, dx))
            let clampedDy = max(-60, min(60, dy))
            amiga_mouse_move(machine, clampedDx, clampedDy)
        }
    }

    override func mouseMoved(with event: NSEvent) {
        if !mouseGrabbed {
            sendMouseDelta(event)
        }
    }

    override func mouseDragged(with event: NSEvent) {
        if !mouseGrabbed {
            sendMouseDelta(event)
        }
    }

    override func rightMouseDragged(with event: NSEvent) {
        if !mouseGrabbed {
            sendMouseDelta(event)
        }
    }

    override func mouseDown(with event: NSEvent) {
        window?.makeFirstResponder(self)
        if !mouseGrabbed {
            mouseGrabbed = true
        }
        if event.modifierFlags.contains(.control) {
            rightClickCtrl = true
        } else {
            mouseLeft = true
        }
        pushMouseButtons()
    }

    override func mouseUp(with event: NSEvent) {
        mouseLeft = false
        rightClickCtrl = false
        pushMouseButtons()
    }

    override func rightMouseDown(with event: NSEvent) {
        window?.makeFirstResponder(self)
        rightClickReleaseWork?.cancel()
        rightClickReleaseWork = nil
        rightClickDownAt = CFAbsoluteTimeGetCurrent()
        rightClickPhysical = true
        pushMouseButtons()
    }

    override func rightMouseUp(with event: NSEvent) {
        let elapsed = CFAbsoluteTimeGetCurrent() - rightClickDownAt
        let minHold: CFAbsoluteTime = 0.06
        if elapsed < minHold {
            let work = DispatchWorkItem { [weak self] in
                guard let self else { return }
                self.rightClickPhysical = false
                self.rightClickReleaseWork = nil
                self.pushMouseButtons()
            }
            rightClickReleaseWork = work
            DispatchQueue.main.asyncAfter(deadline: .now() + (minHold - elapsed), execute: work)
        } else {
            rightClickPhysical = false
            pushMouseButtons()
        }
    }

    override func otherMouseDown(with event: NSEvent) {
        window?.makeFirstResponder(self)
        rightClickOther = true
        pushMouseButtons()
    }

    override func otherMouseUp(with event: NSEvent) {
        rightClickOther = false
        pushMouseButtons()
    }

    func resetJoystickState() {
        joyUp = false
        joyDown = false
        joyLeft = false
        joyRight = false
        joyFire = false
        joyFire2 = false
        pushJoystickState()
    }

    private func pushJoystickState() {
        amiga_set_joystick_port(
            machine,
            1,
            (joyUp || hwJoyState.up) ? 1 : 0,
            (joyDown || hwJoyState.down) ? 1 : 0,
            (joyLeft || hwJoyState.left) ? 1 : 0,
            (joyRight || hwJoyState.right) ? 1 : 0,
            (joyFire || hwJoyState.fire) ? 1 : 0,
            (joyFire2 || hwJoyState.fire2) ? 1 : 0
        )
        amiga_set_joystick_port(
            machine,
            0,
            hwPort0State.up ? 1 : 0,
            hwPort0State.down ? 1 : 0,
            hwPort0State.left ? 1 : 0,
            hwPort0State.right ? 1 : 0,
            hwPort0State.fire ? 1 : 0,
            hwPort0State.fire2 ? 1 : 0
        )
    }

    private func macKeyCodeToAmigaRawKey(_ code: UInt16) -> UInt8? {
        switch code {
        case 50: return 0x00 // ` ~
        case 18: return 0x01 // 1
        case 19: return 0x02 // 2
        case 20: return 0x03 // 3
        case 21: return 0x04 // 4
        case 23: return 0x05 // 5
        case 22: return 0x06 // 6
        case 26: return 0x07 // 7
        case 28: return 0x08 // 8
        case 25: return 0x09 // 9
        case 29: return 0x0A // 0
        case 27: return 0x0B // -
        case 24: return 0x0C // =
        case 42: return 0x0D // \
        case 12: return 0x10 // Q
        case 13: return 0x11 // W
        case 14: return 0x12 // E
        case 15: return 0x13 // R
        case 17: return 0x14 // T
        case 16: return 0x15 // Y
        case 32: return 0x16 // U
        case 34: return 0x17 // I
        case 31: return 0x18 // O
        case 35: return 0x19 // P
        case 33: return 0x1A // [
        case 30: return 0x1B // ]
        case 0:  return 0x20 // A
        case 1:  return 0x21 // S
        case 2:  return 0x22 // D
        case 3:  return 0x23 // F
        case 5:  return 0x24 // G
        case 4:  return 0x25 // H
        case 38: return 0x26 // J
        case 40: return 0x27 // K
        case 37: return 0x28 // L
        case 41: return 0x29 // ;
        case 39: return 0x2A // '
        case 6:  return 0x31 // Z
        case 7:  return 0x32 // X
        case 8:  return 0x33 // C
        case 9:  return 0x34 // V
        case 11: return 0x35 // B
        case 45: return 0x36 // N
        case 46: return 0x37 // M
        case 43: return 0x38 // ,
        case 47: return 0x39 // .
        case 44: return 0x3A // /
        case 49: return 0x40 // Space
        case 51: return 0x41 // Backspace
        case 48: return 0x42 // Tab
        case 76: return 0x43 // Numpad Enter
        case 36: return 0x44 // Return
        case 53: return 0x45 // Escape
        case 117: return 0x46 // Forward Delete
        case 126: return 0x4C // Up
        case 125: return 0x4D // Down
        case 124: return 0x4E // Right
        case 123: return 0x4F // Left
        case 122: return 0x50 // F1
        case 120: return 0x51 // F2
        case 99:  return 0x52 // F3
        case 118: return 0x53 // F4
        case 96:  return 0x54 // F5
        case 97:  return 0x55 // F6
        case 98:  return 0x56 // F7
        case 100: return 0x57 // F8
        case 101: return 0x58 // F9
        case 109: return 0x59 // F10
        case 121: return 0x5F // Page Down -> Help
        case 114: return 0x5F // Help / Insert -> Help
        case 10: return 0x00  // ISO Section § -> ` ~
        case 82: return 0x0F // KP 0
        case 83: return 0x1D // KP 1
        case 84: return 0x1E // KP 2
        case 85: return 0x1F // KP 3
        case 86: return 0x2D // KP 4
        case 87: return 0x2E // KP 5
        case 88: return 0x2F // KP 6
        case 89: return 0x3D // KP 7
        case 91: return 0x3E // KP 8
        case 92: return 0x3F // KP 9
        case 65: return 0x3C // KP .
        case 75: return 0x5C // KP /
        case 67: return 0x5D // KP *
        case 78: return 0x4A // KP -
        case 69: return 0x5E // KP +
        case 71: return 0x5A // KP Clear -> KP (
        case 81: return 0x5B // KP = -> KP )
        default: return nil
        }
    }

    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        // Reserve Control+<key> for emulator host shortcuts (menu items);
        // capture Command ("Amiga") and Option ("Alt") key combinations for the emulated Amiga!
        if event.modifierFlags.contains(.control) {
            return super.performKeyEquivalent(with: event)
        }
        if window?.firstResponder === self,
           event.modifierFlags.contains(.command) || event.modifierFlags.contains(.option) {
            if event.type == .keyDown {
                self.keyDown(with: event)
                return true
            } else if event.type == .keyUp {
                self.keyUp(with: event)
                return true
            }
        }
        return super.performKeyEquivalent(with: event)
    }

    override func keyDown(with event: NSEvent) {
        if event.isARepeat { return }

        if joystickMode {
            switch event.keyCode {
            case 126: joyUp = true; pushJoystickState(); return
            case 125: joyDown = true; pushJoystickState(); return
            case 123: joyLeft = true; pushJoystickState(); return
            case 124: joyRight = true; pushJoystickState(); return
            default: break
            }
        }
        if let raw = macKeyCodeToAmigaRawKey(event.keyCode) {
            amiga_key_event(machine, raw, 1)
        }
    }

    override func keyUp(with event: NSEvent) {
        if joystickMode {
            switch event.keyCode {
            case 126: joyUp = false; pushJoystickState(); return
            case 125: joyDown = false; pushJoystickState(); return
            case 123: joyLeft = false; pushJoystickState(); return
            case 124: joyRight = false; pushJoystickState(); return
            default: break
            }
        }
        if let raw = macKeyCodeToAmigaRawKey(event.keyCode) {
            amiga_key_event(machine, raw, 0)
        }
    }

    private var leftShiftDown = false
    private var rightShiftDown = false
    private var leftOptionDown = false
    private var rightOptionDown = false
    private var leftCommandDown = false
    private var rightCommandDown = false
    private var capsLockDown = false

    func releaseAllModifiers() {
        if leftShiftDown { leftShiftDown = false; amiga_key_event(machine, 0x60, 0) }
        if rightShiftDown { rightShiftDown = false; amiga_key_event(machine, 0x61, 0) }
        if leftOptionDown { leftOptionDown = false; amiga_key_event(machine, 0x64, 0) }
        if rightOptionDown { rightOptionDown = false; amiga_key_event(machine, 0x65, 0) }
        if leftCommandDown { leftCommandDown = false; amiga_key_event(machine, 0x66, 0) }
        if rightCommandDown { rightCommandDown = false; amiga_key_event(machine, 0x67, 0) }
        if rightClickKey || rightClickCtrl {
            rightClickKey = false
            rightClickCtrl = false
            pushMouseButtons()
        }
        prevModifiers = []
    }

    override func flagsChanged(with event: NSEvent) {
        let flags = event.modifierFlags

        // Shift -> Amiga Left Shift ($60) / Right Shift ($61) (or Joystick Fire in joystickMode)
        let shiftNow = flags.contains(.shift)
        let shiftPrev = prevModifiers.contains(.shift)
        if shiftNow != shiftPrev {
            if joystickMode {
                joyFire = shiftNow
                pushJoystickState()
            } else if event.keyCode == 60 {
                rightShiftDown = shiftNow
                amiga_key_event(machine, 0x61, shiftNow ? 1 : 0) // Right Shift
            } else {
                leftShiftDown = shiftNow
                amiga_key_event(machine, 0x60, shiftNow ? 1 : 0) // Left Shift
            }
            if !shiftNow {
                if leftShiftDown { leftShiftDown = false; amiga_key_event(machine, 0x60, 0) }
                if rightShiftDown { rightShiftDown = false; amiga_key_event(machine, 0x61, 0) }
            }
        }

        // Caps Lock -> Amiga Caps Lock ($62)
        let capsNow = flags.contains(.capsLock)
        if capsNow != capsLockDown {
            capsLockDown = capsNow
            amiga_key_event(machine, 0x62, capsNow ? 1 : 0)
        }

        // Control -> Amiga Control ($63)
        let ctrlNow = flags.contains(.control)
        let ctrlPrev = prevModifiers.contains(.control)
        if ctrlNow != ctrlPrev {
            amiga_key_event(machine, 0x63, ctrlNow ? 1 : 0) // Control
        }

        // Option -> Amiga Left Alt ($64) / Right Alt ($65), or Right Option = RMB when mouse is grabbed
        let optNow = flags.contains(.option)
        let optPrev = prevModifiers.contains(.option)
        if optNow != optPrev {
            if event.keyCode == 61 && (mouseGrabbed || rightClickKey) {
                rightClickKey = optNow
                pushMouseButtons()
            } else if event.keyCode == 61 {
                rightOptionDown = optNow
                amiga_key_event(machine, 0x65, optNow ? 1 : 0) // Right Alt
            } else {
                leftOptionDown = optNow
                amiga_key_event(machine, 0x64, optNow ? 1 : 0) // Left Alt
            }
            if !optNow {
                if leftOptionDown { leftOptionDown = false; amiga_key_event(machine, 0x64, 0) }
                if rightOptionDown { rightOptionDown = false; amiga_key_event(machine, 0x65, 0) }
                if rightClickKey { rightClickKey = false; pushMouseButtons() }
            }
        }

        // Command (⌘) -> Amiga Left "A" ($66) / Right "A" ($67)
        let cmdNow = flags.contains(.command)
        let cmdPrev = prevModifiers.contains(.command)
        if cmdNow != cmdPrev {
            if event.keyCode == 54 {
                rightCommandDown = cmdNow
                amiga_key_event(machine, 0x67, cmdNow ? 1 : 0) // Right Amiga
            } else {
                leftCommandDown = cmdNow
                amiga_key_event(machine, 0x66, cmdNow ? 1 : 0) // Left Amiga
            }
            if !cmdNow {
                if leftCommandDown { leftCommandDown = false; amiga_key_event(machine, 0x66, 0) }
                if rightCommandDown { rightCommandDown = false; amiga_key_event(machine, 0x67, 0) }
            }
        }

        // Ctrl + Left Amiga + Right Amiga = classic 3-finger Amiga keyboard reset
        if ctrlNow && ((leftCommandDown && rightCommandDown) || (cmdNow && event.keyCode == 54 && leftCommandDown) || (cmdNow && event.keyCode == 55 && rightCommandDown)) {
            amiga_reset(machine)
        }

        prevModifiers = flags
    }

    init(frame: NSRect, machine: OpaquePointer) {
        self.machine = machine
        guard let device = MTLCreateSystemDefaultDevice() else {
            fatalError("Metal is not supported on this Mac.")
        }
        super.init(frame: frame, device: device)
        self.colorPixelFormat = .bgra8Unorm
        self.preferredFramesPerSecond = 60
        self.clearColor = MTLClearColor(red: 0, green: 0, blue: 0, alpha: 1)
        self.delegate = self

        setupMetal(device: device)

        gameControllerManager.onPortsChanged = { [weak self] port0, port1 in
            self?.hwPort0State = port0
            self?.hwJoyState = port1
            self?.pushJoystickState()
        }
        gameControllerManager.onControllersChanged = { [weak self] count, name in
            self?.onControllerStatusChanged?(count, name)
        }
        gameControllerManager.start()
    }

    required init(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    private func setupMetal(device: MTLDevice) {
        commandQueue = device.makeCommandQueue()

        let shaderSource = """
        #include <metal_stdlib>
        using namespace metal;

        struct VertexOut {
            float4 position [[position]];
            float2 uv;
        };

        vertex VertexOut amiga_vertex(uint vid [[vertex_id]]) {
            constexpr float2 pos[4] = {
                float2(-1.0, -1.0),
                float2( 1.0, -1.0),
                float2(-1.0,  1.0),
                float2( 1.0,  1.0)
            };
            constexpr float2 uvs[4] = {
                float2(0.0, 1.0),
                float2(1.0, 1.0),
                float2(0.0, 0.0),
                float2(1.0, 0.0)
            };
            VertexOut out;
            out.position = float4(pos[vid], 0.0, 1.0);
            out.uv = uvs[vid];
            return out;
        }

        struct FragmentUniforms {
            float enableCRT;
        };

        fragment float4 amiga_fragment(VertexOut in [[stage_in]],
                                       texture2d<float> screenTex [[texture(0)]],
                                       constant FragmentUniforms& uniforms [[buffer(0)]]) {
            float2 texSize = float2(screenTex.get_width(), screenTex.get_height());
            float2 texel = in.uv * texSize + 0.5;
            float2 i = floor(texel);
            float2 f = fract(texel);
            float2 fw = max(fwidth(texel), float2(1e-4));
            float2 t = clamp((f - 0.5) / fw + 0.5, 0.0, 1.0);
            float2 uv = (i - 0.5 + t) / texSize;
            constexpr sampler s(mag_filter::linear, min_filter::linear, address::clamp_to_edge);
            float4 col = screenTex.sample(s, uv);
            if (uniforms.enableCRT > 0.5) {
                float scan = 0.86 + 0.14 * sin(in.uv.y * texSize.y * 3.14159265 * 2.0);
                float2 d = in.uv - 0.5;
                float vig = clamp(1.0 - dot(d, d) * 0.38, 0.72, 1.0);
                col.rgb *= scan * vig * 1.04;
            }
            return col;
        }
        """

        let library = try! device.makeLibrary(source: shaderSource, options: nil)

        let desc = MTLRenderPipelineDescriptor()
        desc.vertexFunction = library.makeFunction(name: "amiga_vertex")
        desc.fragmentFunction = library.makeFunction(name: "amiga_fragment")
        desc.colorAttachments[0].pixelFormat = colorPixelFormat
        pipelineState = try! device.makeRenderPipelineState(descriptor: desc)

        let texDesc = MTLTextureDescriptor.texture2DDescriptor(
            pixelFormat: .bgra8Unorm,
            width: fbWidth,
            height: fbHeight,
            mipmapped: false
        )
        texDesc.usage = [.shaderRead]
        screenTexture = device.makeTexture(descriptor: texDesc)
    }

    func mtkView(_ view: MTKView, drawableSizeWillChange size: CGSize) {}

    func draw(in view: MTKView) {
        let steps: Int
        if isFrozen {
            steps = 0
            lastFrameTime = 0
            frameAcc = 0
        } else if warpMode {
            steps = 12
            lastFrameTime = 0
            frameAcc = 0
        } else {
            let now = CACurrentMediaTime()
            if lastFrameTime == 0 {
                lastFrameTime = now
                if !didPrebuffer {
                    didPrebuffer = true
                    steps = 2
                } else {
                    steps = 1
                }
            } else {
                let dt = min(max(now - lastFrameTime, 0), 0.1)
                lastFrameTime = now
                let palFps = 7_093_790.0 / (312.0 * 454.0)
                let speed = slomoEnabled ? min(max(slomoFactor, 0.08), 0.90) : 1.0
                frameAcc += dt * palFps * speed
                steps = min(Int(frameAcc), 4)
                frameAcc -= Double(steps)
            }
        }
        for _ in 0..<steps {
            amiga_step_frame(machine)
        }

        let activeW = max(1, Int(amiga_active_fb_width(machine)))
        let activeH = max(1, Int(amiga_active_fb_height(machine)))
        if activeW != fbWidth || activeH != fbHeight, let dev = device {
            fbWidth = activeW
            fbHeight = activeH
            let texDesc = MTLTextureDescriptor.texture2DDescriptor(
                pixelFormat: .bgra8Unorm,
                width: fbWidth,
                height: fbHeight,
                mipmapped: false
            )
            texDesc.usage = [.shaderRead]
            screenTexture = dev.makeTexture(descriptor: texDesc)
        }

        if let fb = amiga_framebuffer(machine) {
            let region = MTLRegionMake2D(0, 0, fbWidth, fbHeight)
            screenTexture.replace(
                region: region,
                mipmapLevel: 0,
                withBytes: fb,
                bytesPerRow: fbWidth * MemoryLayout<UInt32>.stride
            )
        }

        guard let drawable = currentDrawable,
              let passDesc = currentRenderPassDescriptor,
              let cmdBuf = commandQueue.makeCommandBuffer(),
              let encoder = cmdBuf.makeRenderCommandEncoder(descriptor: passDesc) else {
            return
        }

        let rtgActive = amiga_is_rtg_active(machine) != 0
        let dw = Double(drawableSize.width)
        let dh = Double(drawableSize.height)
        if dw > 0 && dh > 0 {
            if stretchWidescreen {
                encoder.setViewport(MTLViewport(originX: 0.0, originY: 0.0, width: dw, height: dh, znear: 0.0, zfar: 1.0))
            } else {
                let targetAspect = rtgActive ? (Double(fbWidth) / Double(fbHeight)) : (4.0 / 3.0)
                let currentAspect = dw / dh
                var vpW = dw
                var vpH = dh
                var vpX = 0.0
                var vpY = 0.0
                if currentAspect > targetAspect {
                    vpW = dh * targetAspect
                    vpX = (dw - vpW) * 0.5
                } else {
                    vpH = dw / targetAspect
                    vpY = (dh - vpH) * 0.5
                }
                encoder.setViewport(MTLViewport(originX: vpX, originY: vpY, width: vpW, height: vpH, znear: 0.0, zfar: 1.0))
            }
        }

        encoder.setRenderPipelineState(pipelineState)
        encoder.setFragmentTexture(screenTexture, index: 0)
        var crtFlag: Float = (crtScanlines && !rtgActive) ? 1.0 : 0.0
        encoder.setFragmentBytes(&crtFlag, length: MemoryLayout<Float>.size, index: 0)
        encoder.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4)
        encoder.endEncoding()

        cmdBuf.present(drawable)
        cmdBuf.commit()
    }
}
