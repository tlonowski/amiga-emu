import AppKit
import AVFoundation
import CoreMedia
import CoreVideo
import Foundation
import os
import AmigaCore

enum AmigaMediaCapture {
    private static func desktopOutputURL(ext: String) -> URL {
        let df = DateFormatter()
        df.dateFormat = "yyyy-MM-dd_HH-mm-ss"
        let stamp = df.string(from: Date())
        let desktop = FileManager.default.urls(for: .desktopDirectory, in: .userDomainMask).first
            ?? URL(fileURLWithPath: NSHomeDirectory()).appendingPathComponent("Desktop")
        return desktop.appendingPathComponent("AmiTheEmu_\(stamp).\(ext)")
    }

    @discardableResult
    static func savePngScreenshot(machine: OpaquePointer) -> URL? {
        let w = max(1, Int(amiga_active_fb_width(machine)))
        let h = max(1, Int(amiga_active_fb_height(machine)))
        guard let fb = amiga_framebuffer(machine) else { return nil }

        let byteCount = w * h * 4
        var copy = [UInt8](repeating: 0, count: byteCount)
        fb.withMemoryRebound(to: UInt8.self, capacity: byteCount) { src in
            for i in stride(from: 0, to: byteCount, by: 4) {
                copy[i] = src[i]
                copy[i + 1] = src[i + 1]
                copy[i + 2] = src[i + 2]
                copy[i + 3] = 0xFF
            }
        }

        let data = Data(copy)
        guard let provider = CGDataProvider(data: data as CFData),
              let cg = CGImage(
                  width: w,
                  height: h,
                  bitsPerComponent: 8,
                  bitsPerPixel: 32,
                  bytesPerRow: w * 4,
                  space: CGColorSpaceCreateDeviceRGB(),
                  bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue),
                  provider: provider,
                  decode: nil,
                  shouldInterpolate: false,
                  intent: .defaultIntent
              ) else {
            return nil
        }

        let rep = NSBitmapImageRep(cgImage: cg)
        guard let png = rep.representation(using: .png, properties: [:]) else { return nil }
        let outURL = desktopOutputURL(ext: "png")
        do {
            try png.write(to: outURL)
            return outURL
        } catch {
            return nil
        }
    }

    static func newMp4URL() -> URL {
        desktopOutputURL(ext: "mp4")
    }
}

final class AmigaVideoRecorder {
    private let queue = DispatchQueue(label: "amiga.video.recorder")
    private var writer: AVAssetWriter?
    private var videoInput: AVAssetWriterInput?
    private var audioInput: AVAssetWriterInput?
    private var pixelAdaptor: AVAssetWriterInputPixelBufferAdaptor?

    private var width: Int = 0
    private var height: Int = 0
    private var outputURL: URL?
    private var isWriting = false
    // Checked from real-time video/audio callbacks to avoid hopping onto `queue` when idle.
    private let activeLock = OSAllocatedUnfairLock(initialState: false)
    private var sessionStarted = false
    private var videoFrameIndex: Int64 = 0
    private var audioSampleOffset: Int64 = 0
    private let fps: Int32 = 50
    private let sampleRate: Double = 48000.0

    var recording: Bool {
        queue.sync { isWriting }
    }

    func start(width: Int, height: Int) -> URL? {
        let w = max(2, width & ~1)
        let h = max(2, height & ~1)
        let url = AmigaMediaCapture.newMp4URL()

        return queue.sync {
            guard !isWriting else { return nil }
            try? FileManager.default.removeItem(at: url)
            guard let assetWriter = try? AVAssetWriter(outputURL: url, fileType: .mp4) else {
                return nil
            }

            let videoSettings: [String: Any] = [
                AVVideoCodecKey: AVVideoCodecType.h264,
                AVVideoWidthKey: w,
                AVVideoHeightKey: h,
                AVVideoCompressionPropertiesKey: [
                    AVVideoAverageBitRateKey: 6_000_000,
                    AVVideoProfileLevelKey: AVVideoProfileLevelH264HighAutoLevel
                ]
            ]
            let vInput = AVAssetWriterInput(mediaType: .video, outputSettings: videoSettings)
            vInput.expectsMediaDataInRealTime = true

            let srcAttrs: [String: Any] = [
                kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_32BGRA,
                kCVPixelBufferWidthKey as String: w,
                kCVPixelBufferHeightKey as String: h
            ]
            let adaptor = AVAssetWriterInputPixelBufferAdaptor(
                assetWriterInput: vInput,
                sourcePixelBufferAttributes: srcAttrs
            )

            let audioSettings: [String: Any] = [
                AVFormatIDKey: kAudioFormatMPEG4AAC,
                AVSampleRateKey: sampleRate,
                AVNumberOfChannelsKey: 2,
                AVEncoderBitRateKey: 192_000
            ]
            let aInput = AVAssetWriterInput(mediaType: .audio, outputSettings: audioSettings)
            aInput.expectsMediaDataInRealTime = true

            guard assetWriter.canAdd(vInput), assetWriter.canAdd(aInput) else { return nil }
            assetWriter.add(vInput)
            assetWriter.add(aInput)
            guard assetWriter.startWriting() else { return nil }

            self.writer = assetWriter
            self.videoInput = vInput
            self.audioInput = aInput
            self.pixelAdaptor = adaptor
            self.width = w
            self.height = h
            self.outputURL = url
            self.isWriting = true
            self.activeLock.withLock { $0 = true }
            self.sessionStarted = false
            self.videoFrameIndex = 0
            self.audioSampleOffset = 0
            return url
        }
    }

    func appendVideoFrame(bytes: UnsafePointer<UInt32>, srcWidth: Int, srcHeight: Int) {
        guard activeLock.withLock({ $0 }) else { return }
        let byteCount = srcWidth * srcHeight * 4
        var frameData = Data(count: byteCount)
        frameData.withUnsafeMutableBytes { dstRaw in
            if let dst = dstRaw.baseAddress {
                memcpy(dst, bytes, byteCount)
            }
        }

        queue.async { [weak self] in
            guard let self = self,
                  self.isWriting,
                  let writer = self.writer,
                  let vInput = self.videoInput,
                  let adaptor = self.pixelAdaptor,
                  writer.status == .writing else { return }

            let pts = CMTime(value: self.videoFrameIndex, timescale: self.fps)
            if !self.sessionStarted {
                writer.startSession(atSourceTime: .zero)
                self.sessionStarted = true
            }
            guard vInput.isReadyForMoreMediaData, let pool = adaptor.pixelBufferPool else { return }

            var pbOut: CVPixelBuffer?
            guard CVPixelBufferPoolCreatePixelBuffer(nil, pool, &pbOut) == kCVReturnSuccess,
                  let pb = pbOut else { return }

            CVPixelBufferLockBaseAddress(pb, [])
            if let dstBase = CVPixelBufferGetBaseAddress(pb) {
                let dstStride = CVPixelBufferGetBytesPerRow(pb)
                let copyW = min(srcWidth, self.width)
                let copyH = min(srcHeight, self.height)
                frameData.withUnsafeBytes { srcRaw in
                    guard let srcBase = srcRaw.baseAddress else { return }
                    let srcStride = srcWidth * 4
                    for y in 0..<copyH {
                        memcpy(dstBase.advanced(by: y * dstStride), srcBase.advanced(by: y * srcStride), copyW * 4)
                    }
                }
            }
            CVPixelBufferUnlockBaseAddress(pb, [])

            if adaptor.append(pb, withPresentationTime: pts) {
                self.videoFrameIndex += 1
            }
        }
    }

    func appendAudioSamples(_ interleaved: UnsafePointer<Float>, frameCount: Int) {
        guard frameCount > 0, activeLock.withLock({ $0 }) else { return }
        let byteCount = frameCount * 2 * MemoryLayout<Float>.size
        var data = Data(count: byteCount)
        data.withUnsafeMutableBytes { raw in
            if let dst = raw.baseAddress {
                memcpy(dst, interleaved, byteCount)
            }
        }

        queue.async { [weak self] in
            guard let self = self,
                  self.isWriting,
                  self.sessionStarted,
                  let writer = self.writer,
                  let aInput = self.audioInput,
                  writer.status == .writing,
                  aInput.isReadyForMoreMediaData else { return }

            var asbd = AudioStreamBasicDescription(
                mSampleRate: self.sampleRate,
                mFormatID: kAudioFormatLinearPCM,
                mFormatFlags: kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked,
                mBytesPerPacket: 8,
                mFramesPerPacket: 1,
                mBytesPerFrame: 8,
                mChannelsPerFrame: 2,
                mBitsPerChannel: 32,
                mReserved: 0
            )
            var fmtDesc: CMAudioFormatDescription?
            guard CMAudioFormatDescriptionCreate(
                allocator: kCFAllocatorDefault,
                asbd: &asbd,
                layoutSize: 0,
                layout: nil,
                magicCookieSize: 0,
                magicCookie: nil,
                extensions: nil,
                formatDescriptionOut: &fmtDesc
            ) == noErr, let formatDesc = fmtDesc else { return }

            let pts = CMTime(value: self.audioSampleOffset, timescale: Int32(self.sampleRate))
            var blockBuf: CMBlockBuffer?
            guard CMBlockBufferCreateWithMemoryBlock(
                allocator: kCFAllocatorDefault,
                memoryBlock: nil,
                blockLength: byteCount,
                blockAllocator: kCFAllocatorDefault,
                customBlockSource: nil,
                offsetToData: 0,
                dataLength: byteCount,
                flags: 0,
                blockBufferOut: &blockBuf
            ) == noErr, let bbuf = blockBuf else { return }

            _ = data.withUnsafeBytes { raw in
                CMBlockBufferReplaceDataBytes(with: raw.baseAddress!, blockBuffer: bbuf, offsetIntoDestination: 0, dataLength: byteCount)
            }

            var sbuf: CMSampleBuffer?
            guard CMAudioSampleBufferCreateReadyWithPacketDescriptions(
                allocator: kCFAllocatorDefault,
                dataBuffer: bbuf,
                formatDescription: formatDesc,
                sampleCount: frameCount,
                presentationTimeStamp: pts,
                packetDescriptions: nil,
                sampleBufferOut: &sbuf
            ) == noErr, let sampleBuffer = sbuf else { return }

            if aInput.append(sampleBuffer) {
                self.audioSampleOffset += Int64(frameCount)
            }
        }
    }

    func stop(completion: @escaping (URL?) -> Void) {
        queue.async { [weak self] in
            guard let self = self, self.isWriting, let writer = self.writer else {
                DispatchQueue.main.async { completion(nil) }
                return
            }
            self.isWriting = false
            self.activeLock.withLock { $0 = false }
            let url = self.outputURL
            self.videoInput?.markAsFinished()
            self.audioInput?.markAsFinished()
            writer.finishWriting { [weak self] in
                let ok = (writer.status == .completed)
                self?.queue.async {
                    guard let self = self else { return }
                    // Don't clobber state if a new recording started before finishWriting returned.
                    if self.writer === writer {
                        self.writer = nil
                        self.videoInput = nil
                        self.audioInput = nil
                        self.pixelAdaptor = nil
                        self.outputURL = nil
                    }
                    DispatchQueue.main.async {
                        completion(ok ? url : nil)
                    }
                }
            }
        }
    }
}
