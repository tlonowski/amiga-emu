import AmigaCore
import CoreMIDI
import Foundation

/// Bridges Amiga Paula UART MIDI (31,250 bps) to macOS CoreMIDI virtual ports
/// and all connected USB-MIDI hardware interfaces (hot-plugged automatically).
final class AmigaMidiBridge {
    private let machine: OpaquePointer
    private var client = MIDIClientRef()
    private var outPort = MIDIPortRef()
    private var inPort = MIDIPortRef()
    private var virtualSrc = MIDIEndpointRef()
    private var virtualDst = MIDIEndpointRef()
    private var connectedSources = Set<MIDIEndpointRef>()

    // MIDI TX byte-stream parser (builds complete MIDI packets from raw UART bytes)
    private var txMsg = [UInt8]()
    private var txExpectedLen = 0
    private var txRunningStatus: UInt8 = 0
    private var txInSysEx = false

    init(machine: OpaquePointer) {
        self.machine = machine
        setupCoreMidi()
    }

    deinit {
        stop()
    }

    func stop() {
        if virtualSrc != 0 { MIDIEndpointDispose(virtualSrc); virtualSrc = 0 }
        if virtualDst != 0 { MIDIEndpointDispose(virtualDst); virtualDst = 0 }
        if outPort != 0 { MIDIPortDispose(outPort); outPort = 0 }
        if inPort != 0 { MIDIPortDispose(inPort); inPort = 0 }
        if client != 0 { MIDIClientDispose(client); client = 0 }
        connectedSources.removeAll()
    }

    private func setupCoreMidi() {
        let status = MIDIClientCreateWithBlock("AmiTheEmuMIDI" as CFString, &client) { [weak self] notification in
            let msgID = notification.pointee.messageID
            if msgID == .msgObjectAdded || msgID == .msgObjectRemoved || msgID == .msgSetupChanged {
                DispatchQueue.main.async {
                    self?.refreshUsbSources()
                }
            }
        }
        guard status == noErr else { return }

        MIDIOutputPortCreate(client, "AmiTheEmuOutPort" as CFString, &outPort)

        let selfPtr = Unmanaged.passUnretained(self).toOpaque()
        MIDIInputPortCreate(client, "AmiTheEmuInPort" as CFString, { pktList, readProcRefCon, _ in
            guard let refCon = readProcRefCon else { return }
            let bridge = Unmanaged<AmigaMidiBridge>.fromOpaque(refCon).takeUnretainedValue()
            bridge.handleIncomingPacketList(pktList)
        }, selfPtr, &inPort)

        MIDISourceCreate(client, "Ami the Emu MIDI Out" as CFString, &virtualSrc)
        MIDIDestinationCreate(client, "Ami the Emu MIDI In" as CFString, { pktList, readProcRefCon, _ in
            guard let refCon = readProcRefCon else { return }
            let bridge = Unmanaged<AmigaMidiBridge>.fromOpaque(refCon).takeUnretainedValue()
            bridge.handleIncomingPacketList(pktList)
        }, selfPtr, &virtualDst)

        refreshUsbSources()
    }

    private func refreshUsbSources() {
        guard inPort != 0 else { return }
        let count = MIDIGetNumberOfSources()
        var current = Set<MIDIEndpointRef>()
        for i in 0..<count {
            let src = MIDIGetSource(i)
            if src == 0 || src == virtualSrc { continue }
            current.insert(src)
            if !connectedSources.contains(src) {
                MIDIPortConnectSource(inPort, src, nil)
            }
        }
        for old in connectedSources where !current.contains(old) {
            MIDIPortDisconnectSource(inPort, old)
        }
        connectedSources = current
    }

    private func handleIncomingPacketList(_ pktList: UnsafePointer<MIDIPacketList>) {
        let numPackets = pktList.pointee.numPackets
        guard numPackets > 0,
              let packetOffset = MemoryLayout<MIDIPacketList>.offset(of: \.packet),
              let dataOffset = MemoryLayout<MIDIPacket>.offset(of: \.data) else { return }
        var pktPtr = UnsafeMutablePointer<MIDIPacket>(
            mutating: UnsafeRawPointer(pktList).advanced(by: packetOffset).assumingMemoryBound(to: MIDIPacket.self)
        )
        for _ in 0..<numPackets {
            let len = Int(pktPtr.pointee.length)
            let bytes = UnsafeRawPointer(pktPtr).advanced(by: dataOffset).assumingMemoryBound(to: UInt8.self)
            for i in 0..<len {
                amiga_push_midi_rx(machine, bytes[i])
            }
            pktPtr = MIDIPacketNext(pktPtr)
        }
    }

    func pollTx() {
        var buf = [UInt8](repeating: 0, count: 256)
        while true {
            let n = amiga_consume_midi_tx(machine, &buf, buf.count)
            if n == 0 { break }
            for i in 0..<Int(n) {
                feedTxByte(buf[i])
            }
        }
    }

    private func feedTxByte(_ b: UInt8) {
        // Real-time messages (0xF8..0xFF) can appear anywhere
        if b >= 0xF8 {
            emitMidiPacket([b])
            return
        }
        if b == 0xF0 {
            txInSysEx = true
            txMsg = [b]
            txExpectedLen = 0
            return
        }
        if txInSysEx {
            txMsg.append(b)
            if b == 0xF7 || txMsg.count >= 512 {
                emitMidiPacket(txMsg)
                txMsg.removeAll(keepingCapacity: true)
                txInSysEx = false
            }
            return
        }
        if (b & 0x80) != 0 {
            txMsg.removeAll(keepingCapacity: true)
            txMsg.append(b)
            if b < 0xF0 {
                txRunningStatus = b
            } else {
                txRunningStatus = 0
            }
            switch b & 0xF0 {
            case 0xC0, 0xD0: txExpectedLen = 2
            case 0x80, 0x90, 0xA0, 0xB0, 0xE0: txExpectedLen = 3
            case 0xF0:
                switch b {
                case 0xF1, 0xF3: txExpectedLen = 2
                case 0xF2: txExpectedLen = 3
                default: txExpectedLen = 1
                }
            default: txExpectedLen = 1
            }
            if txMsg.count >= txExpectedLen {
                emitMidiPacket(txMsg)
                txMsg.removeAll(keepingCapacity: true)
            }
            return
        }
        // Data byte
        if txMsg.isEmpty {
            guard txRunningStatus != 0 else { return }
            txMsg.append(txRunningStatus)
            let hi = txRunningStatus & 0xF0
            txExpectedLen = (hi == 0xC0 || hi == 0xD0) ? 2 : 3
        }
        txMsg.append(b)
        if txMsg.count >= txExpectedLen {
            emitMidiPacket(txMsg)
            txMsg.removeAll(keepingCapacity: true)
        }
    }

    private func emitMidiPacket(_ bytes: [UInt8]) {
        guard !bytes.isEmpty, bytes.count <= 256 else { return }
        var packetList = MIDIPacketList()
        let pktPtr = MIDIPacketListInit(&packetList)
        _ = bytes.withUnsafeBufferPointer { buf in
            MIDIPacketListAdd(&packetList, MemoryLayout<MIDIPacketList>.size, pktPtr, 0, buf.count, buf.baseAddress!)
        }
        if virtualSrc != 0 {
            MIDIReceived(virtualSrc, &packetList)
        }
        if outPort != 0 {
            let destCount = MIDIGetNumberOfDestinations()
            for i in 0..<destCount {
                let dst = MIDIGetDestination(i)
                if dst != 0 && dst != virtualDst {
                    MIDISend(outPort, dst, &packetList)
                }
            }
        }
    }
}
