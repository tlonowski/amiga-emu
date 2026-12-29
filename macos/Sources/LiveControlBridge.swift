import AppKit
import AmigaCore
import Darwin
import Foundation
import ImageIO
import UniformTypeIdentifiers

/// Opt-in local Unix domain socket bridge for private automation/MCP tooling.
/// Active only when explicitly enabled via UserDefaults ("LocalControlSocketEnabled"),
/// environment variable AMIGA_EMU_CONTROL_SOCKET=1, or ~/AmigaEmu/.live_control.
final class LocalControlBridge {
    static let socketPath = "/tmp/amiga-emu-live.sock"

    private let machine: OpaquePointer
    private weak var metalView: AmigaMetalView?
    private let queue = DispatchQueue(label: "com.amigaemu.livecontrol", qos: .userInitiated)
    private var listenFD: Int32 = -1
    private var running = false

    static func shouldEnable() -> Bool {
        if UserDefaults.standard.bool(forKey: "LocalControlSocketEnabled") {
            return true
        }
        if ProcessInfo.processInfo.environment["AMIGA_EMU_CONTROL_SOCKET"] == "1" {
            return true
        }
        let marker = AmigaPaths.appRoot + "/.live_control"
        return FileManager.default.fileExists(atPath: marker)
    }

    init(machine: OpaquePointer, metalView: AmigaMetalView) {
        self.machine = machine
        self.metalView = metalView
    }

    deinit {
        stop()
    }

    func start() {
        guard !running else { return }
        unlink(Self.socketPath)

        let fd = socket(AF_UNIX, SOCK_STREAM, 0)
        guard fd >= 0 else { return }

        var addr = sockaddr_un()
        addr.sun_family = sa_family_t(AF_UNIX)
        let pathBytes = Array(Self.socketPath.utf8CString)
        guard pathBytes.count <= MemoryLayout.size(ofValue: addr.sun_path) else {
            close(fd)
            return
        }
        withUnsafeMutableBytes(of: &addr.sun_path) { buf in
            for i in 0..<pathBytes.count {
                buf[i] = UInt8(bitPattern: pathBytes[i])
            }
        }

        let bindResult = withUnsafePointer(to: &addr) { ptr -> Int32 in
            ptr.withMemoryRebound(to: sockaddr.self, capacity: 1) { sockPtr in
                bind(fd, sockPtr, socklen_t(MemoryLayout<sockaddr_un>.size))
            }
        }
        guard bindResult == 0 else {
            close(fd)
            return
        }
        chmod(Self.socketPath, 0o600)

        guard listen(fd, 4) == 0 else {
            close(fd)
            unlink(Self.socketPath)
            return
        }

        listenFD = fd
        running = true

        queue.async { [weak self] in
            self?.acceptLoop()
        }
    }

    func stop() {
        guard running else { return }
        running = false
        let fd = listenFD
        listenFD = -1
        if fd >= 0 {
            shutdown(fd, SHUT_RDWR)
            close(fd)
        }
        unlink(Self.socketPath)
    }

    private func acceptLoop() {
        while running {
            let fd = listenFD
            if fd < 0 { break }
            let clientFD = accept(fd, nil, nil)
            if clientFD < 0 {
                if !running { break }
                continue
            }
            var tv = timeval(tv_sec: 10, tv_usec: 0)
            setsockopt(clientFD, SOL_SOCKET, SO_RCVTIMEO, &tv, socklen_t(MemoryLayout<timeval>.size))
            setsockopt(clientFD, SOL_SOCKET, SO_SNDTIMEO, &tv, socklen_t(MemoryLayout<timeval>.size))
            handleClient(fd: clientFD)
            close(clientFD)
        }
    }

    private func handleClient(fd: Int32) {
        var buffer = Data()
        var chunk = [UInt8](repeating: 0, count: 4096)

        while running {
            let n = read(fd, &chunk, chunk.count)
            if n <= 0 { break }
            buffer.append(contentsOf: chunk[0..<n])

            while let nlIndex = buffer.firstIndex(of: 0x0A) {
                let lineData = buffer.subdata(in: buffer.startIndex..<nlIndex)
                buffer.removeSubrange(buffer.startIndex...nlIndex)
                guard !lineData.isEmpty else { continue }

                let responseObj = processRequestData(lineData)
                guard var respData = try? JSONSerialization.data(withJSONObject: responseObj, options: []) else {
                    continue
                }
                respData.append(0x0A)
                respData.withUnsafeBytes { raw in
                    guard let base = raw.baseAddress else { return }
                    var sent = 0
                    while sent < respData.count {
                        let written = write(fd, base.advanced(by: sent), respData.count - sent)
                        if written <= 0 { break }
                        sent += written
                    }
                }
            }
        }
    }

    private func processRequestData(_ data: Data) -> [String: Any] {
        guard let req = (try? JSONSerialization.jsonObject(with: data, options: [])) as? [String: Any],
              let cmd = req["cmd"] as? String else {
            return ["ok": false, "error": "Invalid JSON request or missing cmd"]
        }
        return DispatchQueue.main.sync { [weak self] in
            guard let self = self else {
                return ["ok": false, "error": "Bridge shutting down"]
            }
            return self.executeOnMain(cmd: cmd, args: req)
        }
    }

    private func modelName(_ code: Int32) -> String {
        switch code {
        case 0: return "a500"
        case 1: return "a600"
        case 2: return "a1200"
        case 3: return "a4000"
        case 4: return "cd32"
        default: return "unknown"
        }
    }

    private func parseModelCode(_ name: String) -> Int32? {
        switch name.lowercased() {
        case "a500", "500": return 0
        case "a600", "600": return 1
        case "a1200", "1200": return 2
        case "a4000", "4000": return 3
        case "cd32": return 4
        default: return nil
        }
    }

    private func rtgCardName(_ code: Int32) -> String {
        if amiga_get_rtg_enabled(machine) == 0 { return "none" }
        return (code == 2) ? "picasso4" : "picasso2"
    }

    private func readStatus() -> [String: Any] {
        let modelCode = amiga_get_model(machine)
        let dRegs = (0..<8).map { String(format: "0x%08X", amiga_get_d_reg(machine, Int32($0))) }
        let aRegs = (0..<8).map { String(format: "0x%08X", amiga_get_a_reg(machine, Int32($0))) }
        var floppies: [String] = []
        for u in 0..<4 {
            if let p = amiga_get_floppy_path(machine, Int32(u)) {
                floppies.append(String(cString: p))
            } else {
                floppies.append("")
            }
        }
        let cdPath = amiga_get_cdrom_path(machine).map { String(cString: $0) } ?? ""
        let sharedPath = amiga_get_shared_folder_path(machine).map { String(cString: $0) } ?? ""
        let cardType = amiga_get_rtg_card_type(machine)
        return [
            "ok": true,
            "mode": "live",
            "model": modelName(modelCode),
            "model_code": modelCode,
            "pc": String(format: "0x%08X", amiga_get_pc(machine)),
            "sr": String(format: "0x%04X", amiga_get_sr(machine)),
            "d": dRegs,
            "a": aRegs,
            "leds": amiga_get_led_state(machine),
            "color0": String(format: "0x%04X", amiga_get_color0(machine)),
            "rtg_enabled": amiga_get_rtg_enabled(machine) != 0,
            "rtg_active": amiga_is_rtg_active(machine) != 0,
            "rtg_card": rtgCardName(cardType),
            "rtg_card_type": cardType,
            "fb_width": amiga_active_fb_width(machine),
            "fb_height": amiga_active_fb_height(machine),
            "fast_ram_mb": amiga_get_fast_ram_mb(machine),
            "chip_ram_size": amiga_get_chip_ram_size(machine),
            "slow_ram_size": amiga_get_slow_ram_size(machine),
            "fast_ram_base": String(format: "0x%08X", amiga_get_fast_ram_base(machine)),
            "fast_ram_size": amiga_get_fast_ram_size(machine),
            "mb_fast_ram_size": amiga_get_mb_fast_ram_size(machine),
            "paused": metalView?.isPaused ?? false,
            "warp": metalView?.warpMode ?? false,
            "floppies": floppies,
            "cdrom_path": cdPath,
            "shared_folder": sharedPath
        ]
    }

    private func saveScreenshot(path: String) -> [String: Any] {
        let w = max(1, Int(amiga_active_fb_width(machine)))
        let h = max(1, Int(amiga_active_fb_height(machine)))
        guard let fb = amiga_framebuffer(machine) else {
            return ["ok": false, "error": "Framebuffer unavailable"]
        }
        let byteCount = w * h * 4
        var rgba = [UInt8](repeating: 0, count: byteCount)
        fb.withMemoryRebound(to: UInt8.self, capacity: byteCount) { src in
            for i in stride(from: 0, to: byteCount, by: 4) {
                rgba[i + 0] = src[i + 2]  // R
                rgba[i + 1] = src[i + 1]  // G
                rgba[i + 2] = src[i + 0]  // B
                rgba[i + 3] = 255         // A
            }
        }
        guard let provider = CGDataProvider(data: Data(rgba) as CFData),
              let cgImage = CGImage(
                  width: w,
                  height: h,
                  bitsPerComponent: 8,
                  bitsPerPixel: 32,
                  bytesPerRow: w * 4,
                  space: CGColorSpaceCreateDeviceRGB(),
                  bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.premultipliedLast.rawValue),
                  provider: provider,
                  decode: nil,
                  shouldInterpolate: false,
                  intent: .defaultIntent
              ) else {
            return ["ok": false, "error": "Failed to build CGImage"]
        }
        let url = URL(fileURLWithPath: path)
        guard let dest = CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil) else {
            return ["ok": false, "error": "Failed to open PNG destination"]
        }
        CGImageDestinationAddImage(dest, cgImage, nil)
        guard CGImageDestinationFinalize(dest) else {
            return ["ok": false, "error": "Failed to finalize PNG"]
        }
        return [
            "ok": true,
            "mode": "live",
            "path": path,
            "width": w,
            "height": h,
            "rtg_active": amiga_is_rtg_active(machine) != 0
        ]
    }

    private func parseHexBytes(_ hex: String) -> [UInt8]? {
        var cleaned = ""
        for ch in hex {
            if ch.isHexDigit { cleaned.append(ch) }
        }
        guard !cleaned.isEmpty, cleaned.count % 2 == 0 else { return nil }
        var out: [UInt8] = []
        out.reserveCapacity(cleaned.count / 2)
        var idx = cleaned.startIndex
        while idx < cleaned.endIndex {
            let next = cleaned.index(idx, offsetBy: 2)
            guard let b = UInt8(cleaned[idx..<next], radix: 16) else { return nil }
            out.append(b)
            idx = next
        }
        return out
    }

    private func parseRawKeyName(_ name: String) -> UInt8? {
        switch name.lowercased() {
        case "lshift", "shift": return 0x60
        case "rshift": return 0x61
        case "capslock": return 0x62
        case "ctrl", "control": return 0x63
        case "lalt", "alt", "option", "loption": return 0x64
        case "ralt", "roption": return 0x65
        case "lamiga", "lcmd", "lcommand": return 0x66
        case "ramiga", "rcmd", "rcommand", "amiga": return 0x67
        case "space": return 0x40
        case "backspace", "bs": return 0x41
        case "tab": return 0x42
        case "return", "enter": return 0x44
        case "esc", "escape": return 0x45
        case "del", "delete": return 0x46
        case "up": return 0x4C
        case "down": return 0x4D
        case "right": return 0x4E
        case "left": return 0x4F
        case "help": return 0x5F
        case "f1": return 0x50
        case "f2": return 0x51
        case "f3": return 0x52
        case "f4": return 0x53
        case "f5": return 0x54
        case "f6": return 0x55
        case "f7": return 0x56
        case "f8": return 0x57
        case "f9": return 0x58
        case "f10": return 0x59
        case "1": return 0x01; case "2": return 0x02; case "3": return 0x03; case "4": return 0x04
        case "5": return 0x05; case "6": return 0x06; case "7": return 0x07; case "8": return 0x08
        case "9": return 0x09; case "0": return 0x0A
        case "q": return 0x10; case "w": return 0x11; case "e": return 0x12; case "r": return 0x13
        case "t": return 0x14; case "y": return 0x15; case "u": return 0x16; case "i": return 0x17
        case "o": return 0x18; case "p": return 0x19
        case "a": return 0x20; case "s": return 0x21; case "d": return 0x22; case "f": return 0x23
        case "g": return 0x24; case "h": return 0x25; case "j": return 0x26; case "k": return 0x27
        case "l": return 0x28
        case "z": return 0x31; case "x": return 0x32; case "c": return 0x33; case "v": return 0x34
        case "b": return 0x35; case "n": return 0x36; case "m": return 0x37
        default:
            if name.lowercased().hasPrefix("0x"), let v = UInt8(name.dropFirst(2), radix: 16) {
                return v & 0x7F
            }
            if let v = UInt8(name) {
                return v & 0x7F
            }
            return nil
        }
    }

    private func executeOnMain(cmd: String, args: [String: Any]) -> [String: Any] {
        switch cmd {
        case "ping", "status":
            return readStatus()

        case "screenshot":
            let path = (args["path"] as? String).flatMap { $0.isEmpty ? nil : $0 } ?? "/tmp/amiga-emu-live-screenshot.png"
            return saveScreenshot(path: path)

        case "control":
            guard let action = args["action"] as? String else {
                return ["ok": false, "error": "Missing action"]
            }
            switch action {
            case "reset":
                amiga_reset(machine)
            case "pause":
                metalView?.isPaused = true
            case "resume":
                metalView?.isPaused = false
            case "warp":
                let enabled = (args["enabled"] as? Bool) ?? !(metalView?.warpMode ?? false)
                metalView?.warpMode = enabled
            case "step_frames":
                let count = min(max((args["count"] as? Int) ?? 1, 1), 300)
                for _ in 0..<count {
                    amiga_step_frame(machine)
                }
            default:
                return ["ok": false, "error": "Unknown control action: \(action)"]
            }
            return readStatus()

        case "boot":
            if let modelStr = args["model"] as? String, let code = parseModelCode(modelStr) {
                amiga_set_model(machine, code)
            }
            if let mb = args["fast_ram_mb"] as? Int {
                amiga_set_fast_ram_mb(machine, UInt32(max(0, mb)))
            }
            if let rtg = args["rtg_card"] as? String {
                switch rtg.lowercased() {
                case "none", "off":
                    amiga_set_rtg_enabled(machine, 0)
                case "picasso2", "p2", "ii":
                    amiga_set_rtg_card_type(machine, 1)
                    amiga_set_rtg_enabled(machine, 1)
                case "picasso4", "p4", "iv":
                    amiga_set_rtg_card_type(machine, 2)
                    amiga_set_rtg_enabled(machine, 1)
                default:
                    return ["ok": false, "error": "Invalid rtg_card: \(rtg)"]
                }
            }
            if let p4Rom = args["p4_rom_path"] as? String, !p4Rom.isEmpty {
                if amiga_load_picasso_iv_rom_path(machine, p4Rom) == 0 {
                    return ["ok": false, "error": "Failed to load Picasso IV ROM: \(p4Rom)"]
                }
            }
            if let romPath = args["rom_path"] as? String, !romPath.isEmpty {
                if amiga_load_kickstart_path(machine, romPath) == 0 {
                    return ["ok": false, "error": "Failed to load Kickstart: \(romPath)"]
                }
            }
            if let hdfPath = args["hdf_path"] as? String {
                amiga_clear_hdfs(machine)
                if !hdfPath.isEmpty && amiga_add_hdf_path(machine, hdfPath) == 0 {
                    return ["ok": false, "error": "Failed to attach HDF: \(hdfPath)"]
                }
            }
            if let floppy0 = args["floppy0"] as? String {
                if floppy0.isEmpty {
                    amiga_eject_adf_unit(machine, 0)
                } else if amiga_insert_adf_unit(machine, 0, floppy0) == 0 {
                    return ["ok": false, "error": "Failed to insert ADF: \(floppy0)"]
                }
            }
            if let cdPath = args["cd_path"] as? String {
                if cdPath.isEmpty {
                    amiga_detach_cdrom(machine)
                } else if amiga_attach_cdrom_path(machine, cdPath) == 0 {
                    return ["ok": false, "error": "Failed to attach CD: \(cdPath)"]
                }
            }
            if let shared = args["shared_folder"] as? String {
                let vol = (args["shared_volume"] as? String) ?? "Mac"
                amiga_set_shared_folder_path(machine, shared.isEmpty ? nil : shared, vol)
            }
            if (args["reset"] as? Bool) ?? true {
                amiga_reset(machine)
            }
            if let frames = args["step_frames"] as? Int, frames > 0 {
                let clamped = min(frames, 300)
                for _ in 0..<clamped {
                    amiga_step_frame(machine)
                }
            }
            return readStatus()

        case "media":
            guard let action = args["action"] as? String else {
                return ["ok": false, "error": "Missing media action"]
            }
            let unit = Int32(min(max((args["unit"] as? Int) ?? 0, 0), 3))
            switch action {
            case "insert_floppy":
                guard let path = args["path"] as? String, !path.isEmpty else {
                    return ["ok": false, "error": "Missing floppy path"]
                }
                let ok = amiga_insert_adf_unit(machine, unit, path) != 0
                return ["ok": ok, "action": action, "unit": unit, "path": path]
            case "eject_floppy":
                amiga_eject_adf_unit(machine, unit)
                return ["ok": true, "action": action, "unit": unit]
            case "attach_cd":
                guard let path = args["path"] as? String, !path.isEmpty else {
                    return ["ok": false, "error": "Missing CD path"]
                }
                let ok = amiga_attach_cdrom_path(machine, path) != 0
                return ["ok": ok, "action": action, "path": path]
            case "detach_cd":
                amiga_detach_cdrom(machine)
                return ["ok": true, "action": action]
            default:
                return ["ok": false, "error": "Unknown media action: \(action)"]
            }

        case "input":
            if let combo = args["key_combo"] as? [Any], !combo.isEmpty {
                var keys: [UInt8] = []
                for item in combo {
                    if let s = item as? String, let code = parseRawKeyName(s) {
                        keys.append(code)
                    } else if let n = item as? Int {
                        keys.append(UInt8(n & 0x7F))
                    } else {
                        return ["ok": false, "error": "Invalid key_combo entry: \(item)"]
                    }
                }
                for code in keys {
                    amiga_key_event(machine, code, 1)
                }
                let holdFrames = min(max((args["key_combo_hold_frames"] as? Int) ?? 1, 0), 10)
                if holdFrames > 0 {
                    for _ in 0..<holdFrames {
                        amiga_step_frame(machine)
                    }
                }
                for code in keys.reversed() {
                    amiga_key_event(machine, code, 0)
                }
            }
            if let text = args["type_text"] as? String, !text.isEmpty {
                amiga_type_text(machine, text)
            }
            if let raw = args["rawkey"] as? Int {
                let pressed = (args["pressed"] as? Bool) ?? true
                amiga_key_event(machine, UInt8(raw & 0x7F), pressed ? 1 : 0)
            }
            if let dx = args["dx"] as? Int, let dy = args["dy"] as? Int {
                amiga_mouse_move(machine, Int32(dx), Int32(dy))
            }
            if args["left"] != nil || args["right"] != nil {
                let l = (args["left"] as? Bool) ?? false
                let r = (args["right"] as? Bool) ?? false
                amiga_mouse_buttons(machine, l ? 1 : 0, r ? 1 : 0)
            }
            if let joy = args["joystick"] as? [String: Any] {
                let port = Int32(min(max((joy["port"] as? Int) ?? 1, 0), 1))
                let up = ((joy["up"] as? Bool) ?? false) ? 1 : 0
                let down = ((joy["down"] as? Bool) ?? false) ? 1 : 0
                let left = ((joy["left"] as? Bool) ?? false) ? 1 : 0
                let right = ((joy["right"] as? Bool) ?? false) ? 1 : 0
                let fire = ((joy["fire"] as? Bool) ?? false) ? 1 : 0
                let fire2 = ((joy["fire2"] as? Bool) ?? false) ? 1 : 0
                amiga_set_joystick_port(machine, port, Int32(up), Int32(down), Int32(left), Int32(right), Int32(fire), Int32(fire2))
            }
            if let pad = args["cd32_pad"] as? [String: Any] {
                let port = Int32(min(max((pad["port"] as? Int) ?? 1, 0), 1))
                let buttons = UInt16((pad["buttons"] as? Int ?? 0) & 0xFFFF)
                amiga_set_cd32_pad(machine, port, buttons)
            }
            return ["ok": true, "mode": "live"]

        case "cpu":
            if let pc = args["pc"] as? Int {
                amiga_set_pc(machine, UInt32(truncatingIfNeeded: pc))
            }
            if let dArr = args["d"] as? [Int] {
                for i in 0..<min(8, dArr.count) {
                    amiga_set_d_reg(machine, Int32(i), UInt32(truncatingIfNeeded: dArr[i]))
                }
            }
            if let aArr = args["a"] as? [Int] {
                for i in 0..<min(8, aArr.count) {
                    amiga_set_a_reg(machine, Int32(i), UInt32(truncatingIfNeeded: aArr[i]))
                }
            }
            if let dSet = args["set_d"] as? [String: Int] {
                for (k, v) in dSet {
                    if let idx = Int(k), idx >= 0, idx < 8 {
                        amiga_set_d_reg(machine, Int32(idx), UInt32(truncatingIfNeeded: v))
                    }
                }
            }
            if let aSet = args["set_a"] as? [String: Int] {
                for (k, v) in aSet {
                    if let idx = Int(k), idx >= 0, idx < 8 {
                        amiga_set_a_reg(machine, Int32(idx), UInt32(truncatingIfNeeded: v))
                    }
                }
            }
            return [
                "ok": true,
                "mode": "live",
                "pc": String(format: "0x%08X", amiga_get_pc(machine)),
                "sr": String(format: "0x%04X", amiga_get_sr(machine)),
                "d": (0..<8).map { String(format: "0x%08X", amiga_get_d_reg(machine, Int32($0))) },
                "a": (0..<8).map { String(format: "0x%08X", amiga_get_a_reg(machine, Int32($0))) }
            ]

        case "memory":
            let op = (args["op"] as? String) ?? "read"
            switch op {
            case "read":
                let addr = UInt32(truncatingIfNeeded: (args["addr"] as? Int) ?? 0)
                let len = min(max((args["length"] as? Int) ?? 64, 1), 4096)
                var hex = ""
                hex.reserveCapacity(len * 2)
                var ascii = ""
                ascii.reserveCapacity(len)
                for i in 0..<len {
                    let b = amiga_peek_ram8(machine, addr &+ UInt32(i))
                    hex += String(format: "%02X", b)
                    if b >= 0x20 && b <= 0x7E {
                        ascii.append(Character(UnicodeScalar(b)))
                    } else {
                        ascii.append(".")
                    }
                }
                return [
                    "ok": true,
                    "mode": "live",
                    "addr": String(format: "0x%08X", addr),
                    "length": len,
                    "hex": hex,
                    "ascii": ascii
                ]
            case "write":
                let addr = UInt32(truncatingIfNeeded: (args["addr"] as? Int) ?? 0)
                guard let hex = args["hex"] as? String, let bytes = parseHexBytes(hex) else {
                    return ["ok": false, "error": "Invalid hex string"]
                }
                for (i, b) in bytes.enumerated() {
                    amiga_poke_ram8(machine, addr &+ UInt32(i), b)
                }
                return [
                    "ok": true,
                    "mode": "live",
                    "addr": String(format: "0x%08X", addr),
                    "written": bytes.count
                ]
            case "search":
                var pattern: [UInt8] = []
                if let hex = args["hex"] as? String, let bytes = parseHexBytes(hex) {
                    pattern = bytes
                } else if let text = args["ascii"] as? String, !text.isEmpty {
                    pattern = Array(text.utf8)
                }
                guard !pattern.isEmpty else {
                    return ["ok": false, "error": "Provide non-empty hex or ascii pattern"]
                }
                var regions: [(UInt32, UInt32)] = []
                let chipSz = amiga_get_chip_ram_size(machine)
                if chipSz > 0 { regions.append((0, chipSz)) }
                let slowSz = amiga_get_slow_ram_size(machine)
                if slowSz > 0 { regions.append((0x00C00000, slowSz)) }
                let fastBase = amiga_get_fast_ram_base(machine)
                let fastSz = amiga_get_fast_ram_size(machine)
                if fastSz > 0 { regions.append((fastBase, fastSz)) }
                var matches: [String] = []
                for (base, size) in regions {
                    if size < UInt32(pattern.count) { continue }
                    let limit = size - UInt32(pattern.count)
                    var off: UInt32 = 0
                    while off <= limit && matches.count < 64 {
                        if amiga_peek_ram8(machine, base &+ off) == pattern[0] {
                            var matched = true
                            for j in 1..<pattern.count {
                                if amiga_peek_ram8(machine, base &+ off &+ UInt32(j)) != pattern[j] {
                                    matched = false
                                    break
                                }
                            }
                            if matched {
                                matches.append(String(format: "0x%08X", base &+ off))
                            }
                        }
                        off += 1
                    }
                }
                return [
                    "ok": true,
                    "mode": "live",
                    "matches": matches,
                    "truncated": matches.count >= 64
                ]
            default:
                return ["ok": false, "error": "Unknown memory op: \(op)"]
            }

        case "inspect_hardware":
            let cardType = amiga_get_rtg_card_type(machine)
            return [
                "ok": true,
                "mode": "live",
                "model": modelName(amiga_get_model(machine)),
                "color0": String(format: "0x%04X", amiga_get_color0(machine)),
                "leds": amiga_get_led_state(machine),
                "rtg": [
                    "enabled": amiga_get_rtg_enabled(machine) != 0,
                    "active": amiga_is_rtg_active(machine) != 0,
                    "card": rtgCardName(cardType),
                    "card_type": cardType,
                    "width": amiga_active_fb_width(machine),
                    "height": amiga_active_fb_height(machine)
                ],
                "ram": [
                    "chip_size": amiga_get_chip_ram_size(machine),
                    "slow_size": amiga_get_slow_ram_size(machine),
                    "fast_base": String(format: "0x%08X", amiga_get_fast_ram_base(machine)),
                    "fast_size": amiga_get_fast_ram_size(machine),
                    "mb_fast_size": amiga_get_mb_fast_ram_size(machine)
                ],
                "note": "Raw Picasso II/IV aperture/IRQ and RTC $DC0000 register dumps are available in headless mode."
            ]

        case "snapshot":
            guard let action = args["action"] as? String,
                  let path = args["path"] as? String, !path.isEmpty else {
                return ["ok": false, "error": "Missing snapshot action or path"]
            }
            if action == "save" {
                let ok = amiga_save_arf_path(machine, path) != 0
                return ["ok": ok, "mode": "live", "action": "save", "path": path]
            } else if action == "load" {
                let ok = amiga_load_arf_path(machine, path) != 0
                return ["ok": ok, "mode": "live", "action": "load", "path": path]
            }
            return ["ok": false, "error": "Unknown snapshot action: \(action)"]

        case "io_output":
            var serBuf = [UInt8](repeating: 0, count: 4096)
            let serN = amiga_read_serial_output(machine, &serBuf, serBuf.count)
            let serialStr = String(decoding: serBuf.prefix(serN), as: UTF8.self)
            var parBuf = [UInt8](repeating: 0, count: 4096)
            let parN = amiga_read_parallel_output(machine, &parBuf, parBuf.count)
            let parallelStr = String(decoding: parBuf.prefix(parN), as: UTF8.self)
            var clipBuf = [CChar](repeating: 0, count: 4096)
            let clipN = amiga_read_clipboard_text(machine, &clipBuf, clipBuf.count)
            let clipStr = String(decoding: clipBuf.prefix(clipN).map { UInt8(bitPattern: $0) }, as: UTF8.self)
            return [
                "ok": true,
                "mode": "live",
                "serial": serialStr,
                "parallel": parallelStr,
                "clipboard": clipStr
            ]

        default:
            return ["ok": false, "error": "Unknown command: \(cmd)"]
        }
    }
}
