import Foundation
import AmigaCore

struct WHDLoadPackage {
    let lhaPath: String
    let gameDirPath: String
    let slaveName: String?
    let hasWHDLoadBinary: Bool
}

enum WHDLoadError: LocalizedError {
    case extractionFailed(String)
    case noSlaveFound(String)

    var errorDescription: String? {
        switch self {
        case .extractionFailed(let msg), .noSlaveFound(let msg):
            return msg
        }
    }
}

enum WHDLoadManager {
    static var tempRootPath: String {
        (NSTemporaryDirectory() as NSString).appendingPathComponent("AmigaEmuWHDLoad")
    }

    static func prepareBootablePackage(lhaPath: String) throws -> WHDLoadPackage {
        let fm = FileManager.default
        let lhaURL = URL(fileURLWithPath: lhaPath)
        let pkgName = lhaURL.deletingPathExtension().lastPathComponent
        var pathHash: UInt64 = 14695981039346656037
        for b in lhaPath.utf8 {
            pathHash ^= UInt64(b)
            pathHash &*= 1099511628211
        }
        let cacheKey = "\(pkgName)_\(String(pathHash, radix: 16))"
        let destRoot = URL(fileURLWithPath: tempRootPath, isDirectory: true)
            .appendingPathComponent(cacheKey, isDirectory: true)

        try? fm.createDirectory(at: destRoot.deletingLastPathComponent(), withIntermediateDirectories: true)

        let markerURL = destRoot.appendingPathComponent(".whdload_ok")
        let lhaAttrs = try? fm.attributesOfItem(atPath: lhaPath)
        let lhaSize = (lhaAttrs?[.size] as? NSNumber)?.uint64Value ?? 0
        let lhaMtime = (lhaAttrs?[.modificationDate] as? Date)?.timeIntervalSince1970 ?? 0
        let expectedMeta = "\(lhaPath)\n\(lhaSize):\(lhaMtime)"
        let existingMeta = try? String(contentsOf: markerURL, encoding: .utf8)
        let needsExtract = (existingMeta != expectedMeta)

        if needsExtract {
            if fm.fileExists(atPath: destRoot.path) {
                try? fm.removeItem(at: destRoot)
            }
            try fm.createDirectory(at: destRoot, withIntermediateDirectories: true)
            try extractArchive(lhaPath: lhaPath, into: destRoot.path)
            try? expectedMeta.write(to: markerURL, atomically: true, encoding: .utf8)
        }

        let gameDir = resolveGameDirectory(root: destRoot)
        let slaveName = findSlaveName(in: gameDir)
        guard let slave = slaveName else {
            return WHDLoadPackage(
                lhaPath: lhaPath,
                gameDirPath: gameDir.path,
                slaveName: nil,
                hasWHDLoadBinary: true
            )
        }

        // Ensure C/WHDLoad and C/Installer binaries are available in the bootable Mac: directory
        let cDir = gameDir.appendingPathComponent("C", isDirectory: true)
        try? fm.createDirectory(at: cDir, withIntermediateDirectories: true)
        let whdBinURL = cDir.appendingPathComponent("WHDLoad")
        if !fm.fileExists(atPath: whdBinURL.path) {
            if let cachedBin = ensureCachedWHDLoadBinary() {
                try? fm.copyItem(at: cachedBin, to: whdBinURL)
            }
        }
        let installerBinURL = cDir.appendingPathComponent("Installer")
        if !fm.fileExists(atPath: installerBinURL.path) {
            if let cachedInst = ensureCachedInstallerBinary() {
                try? fm.copyItem(at: cachedInst, to: installerBinURL)
            }
        }

        // Populate Devs/Kickstarts/ with plain Kickstart ROMs expected by WHDLoad slaves
        populateKickstarts(into: gameDir)

        // Create S/Startup-Sequence so Amiga boots straight into the WHDLoad slave
        let sDir = gameDir.appendingPathComponent("S", isDirectory: true)
        try? fm.createDirectory(at: sDir, withIntermediateDirectories: true)
        let startupURL = sDir.appendingPathComponent("Startup-Sequence")
        let slaveNS = slave as NSString
        let slaveSubdir = slaveNS.deletingLastPathComponent
        let slaveFile = slaveNS.lastPathComponent
        let startup: String
        if !slaveSubdir.isEmpty && slaveSubdir != "." {
            startup = "CD \"\(slaveSubdir)\"\nC:WHDLoad SLAVE=\"\(slaveFile)\" PRELOAD\n"
        } else {
            startup = "C:WHDLoad SLAVE=\"\(slaveFile)\" PRELOAD\n"
        }
        try? startup.write(to: startupURL, atomically: true, encoding: .utf8)

        return WHDLoadPackage(
            lhaPath: lhaPath,
            gameDirPath: gameDir.path,
            slaveName: slave,
            hasWHDLoadBinary: fm.fileExists(atPath: whdBinURL.path)
        )
    }

    private static func ensureCachedWHDLoadBinary() -> URL? {
        let fm = FileManager.default
        let cacheBin = URL(fileURLWithPath: tempRootPath, isDirectory: true)
            .appendingPathComponent("Runtime/WHDLoad/C/WHDLoad")
        if fm.fileExists(atPath: cacheBin.path) {
            return cacheBin
        }
        let runtimeDir = URL(fileURLWithPath: tempRootPath, isDirectory: true)
            .appendingPathComponent("Runtime", isDirectory: true)
        let candidates = [
            AmigaPaths.whdloadDirectoryPath + "/WHDLoad_usr_small.lha",
            AmigaPaths.whdloadDirectoryPath + "/WHDLoad_usr.lha"
        ]
        for arch in candidates where fm.fileExists(atPath: arch) {
            try? fm.createDirectory(at: runtimeDir, withIntermediateDirectories: true)
            if (try? extractArchive(lhaPath: arch, into: runtimeDir.path)) != nil,
               fm.fileExists(atPath: cacheBin.path) {
                return cacheBin
            }
        }
        return nil
    }

    private static func ensureCachedInstallerBinary() -> URL? {
        let fm = FileManager.default
        let cacheBin = URL(fileURLWithPath: tempRootPath, isDirectory: true)
            .appendingPathComponent("InstallerRuntime/Installer/Installer")
        if fm.fileExists(atPath: cacheBin.path) {
            return cacheBin
        }
        guard let whdItems = try? fm.contentsOfDirectory(atPath: AmigaPaths.whdloadDirectoryPath) else {
            return nil
        }
        guard let instArchive = whdItems.sorted().first(where: {
            $0.lowercased().hasPrefix("installer") &&
            ($0.lowercased().hasSuffix(".lha") || $0.lowercased().hasSuffix(".lzh"))
        }) else {
            return nil
        }
        let archivePath = (AmigaPaths.whdloadDirectoryPath as NSString).appendingPathComponent(instArchive)
        let runtimeDir = URL(fileURLWithPath: tempRootPath, isDirectory: true)
            .appendingPathComponent("InstallerRuntime", isDirectory: true)
        try? fm.createDirectory(at: runtimeDir, withIntermediateDirectories: true)
        guard (try? extractArchive(lhaPath: archivePath, into: runtimeDir.path)) != nil else {
            return nil
        }
        if fm.fileExists(atPath: cacheBin.path) {
            return cacheBin
        }
        if let enumerator = fm.enumerator(at: runtimeDir, includingPropertiesForKeys: nil, options: [.skipsHiddenFiles]) {
            for case let url as URL in enumerator {
                if url.lastPathComponent == "Installer" {
                    return url
                }
            }
        }
        return nil
    }

    private static func populateKickstarts(into gameDir: URL) {
        let fm = FileManager.default
        let devsKick = gameDir.appendingPathComponent("Devs/Kickstarts", isDirectory: true)
        try? fm.createDirectory(at: devsKick, withIntermediateDirectories: true)
        let kickDir = AmigaPaths.appRoot + "/Kickstart"
        guard let items = try? fm.contentsOfDirectory(atPath: kickDir) else { return }

        let crcMap: [UInt32: String] = [
            0xA6CE1636: "kick33180.A500",
            0xC4F0F55F: "kick34005.A500",
            0xC3BDB240: "kick37175.A500",
            0xFC24AE0D: "kick40063.A600",
            0x6C9B07D2: "kick39106.A1200",
            0x1483A091: "kick40068.A1200",
            0xD6BAE334: "kick40068.A4000",
        ]
        for item in items {
            let srcPath = (kickDir as NSString).appendingPathComponent(item)
            let scan = KickstartScanner.identify(path: srcPath)
            guard scan.valid, let targetName = crcMap[scan.crc32] else { continue }
            let dstURL = devsKick.appendingPathComponent(targetName)
            if !fm.fileExists(atPath: dstURL.path) {
                _ = amiga_export_plain_kickstart(srcPath, dstURL.path)
            }
        }

        // Also copy .RTB / .PAT relocation tables from skick346.lha if present
        if let rtbDir = ensureCachedSkickKickstarts(),
           let rtbItems = try? fm.contentsOfDirectory(atPath: rtbDir.path) {
            for item in rtbItems {
                let ext = (item as NSString).pathExtension.lowercased()
                guard ext == "rtb" || ext == "pat" else { continue }
                let srcURL = rtbDir.appendingPathComponent(item)
                let dstURL = devsKick.appendingPathComponent(item)
                if !fm.fileExists(atPath: dstURL.path) {
                    try? fm.copyItem(at: srcURL, to: dstURL)
                }
            }
        }
    }

    private static func ensureCachedSkickKickstarts() -> URL? {
        let fm = FileManager.default
        let skickDir = URL(fileURLWithPath: tempRootPath, isDirectory: true)
            .appendingPathComponent("Skick", isDirectory: true)
        let kickSub = skickDir.appendingPathComponent("Kickstarts", isDirectory: true)
        if fm.fileExists(atPath: kickSub.path) {
            return kickSub
        }
        guard let whdItems = try? fm.contentsOfDirectory(atPath: AmigaPaths.whdloadDirectoryPath) else {
            return nil
        }
        let skickArchive = whdItems
            .sorted()
            .first { $0.lowercased().hasPrefix("skick") && ($0.lowercased().hasSuffix(".lha") || $0.lowercased().hasSuffix(".lzh")) }
        guard let archiveName = skickArchive else { return nil }
        let archivePath = (AmigaPaths.whdloadDirectoryPath as NSString).appendingPathComponent(archiveName)
        try? fm.createDirectory(at: skickDir, withIntermediateDirectories: true)
        if (try? extractArchive(lhaPath: archivePath, into: skickDir.path)) != nil,
           fm.fileExists(atPath: kickSub.path) {
            return kickSub
        }
        return nil
    }

    private static func extractArchive(lhaPath: String, into destDir: String) throws {
        if runExtractor("/usr/bin/bsdtar", args: ["-xf", lhaPath, "-C", destDir]) {
            return
        }
        if FileManager.default.isExecutableFile(atPath: "/opt/homebrew/bin/lha"),
           runExtractor("/opt/homebrew/bin/lha", args: ["xw=\(destDir)", lhaPath]) {
            return
        }
        if FileManager.default.isExecutableFile(atPath: "/opt/homebrew/bin/unar"),
           runExtractor("/opt/homebrew/bin/unar", args: ["-f", "-o", destDir, lhaPath]) {
            return
        }
        throw WHDLoadError.extractionFailed(
            L10n.t(
                "Nie udało się rozpakować archiwum .lha: \(URL(fileURLWithPath: lhaPath).lastPathComponent)",
                "Failed to extract .lha archive: \(URL(fileURLWithPath: lhaPath).lastPathComponent)"
            )
        )
    }

    private static func runExtractor(_ exe: String, args: [String]) -> Bool {
        let proc = Process()
        proc.executableURL = URL(fileURLWithPath: exe)
        proc.arguments = args
        proc.standardOutput = FileHandle.nullDevice
        proc.standardError = FileHandle.nullDevice
        do {
            try proc.run()
            proc.waitUntilExit()
            return proc.terminationStatus == 0
        } catch {
            return false
        }
    }

    private static func resolveGameDirectory(root: URL) -> URL {
        let fm = FileManager.default
        guard let items = try? fm.contentsOfDirectory(
            at: root,
            includingPropertiesForKeys: [.isDirectoryKey],
            options: [.skipsHiddenFiles]
        ) else {
            return root
        }
        let subdirs = items.filter {
            (try? $0.resourceValues(forKeys: [.isDirectoryKey]).isDirectory) == true
        }
        let hasRootSlave = items.contains { $0.pathExtension.lowercased() == "slave" }
        if !hasRootSlave && subdirs.count == 1 {
            return subdirs[0]
        }
        return root
    }

    private static func findSlaveName(in dir: URL) -> String? {
        let fm = FileManager.default
        guard let items = try? fm.contentsOfDirectory(
            at: dir,
            includingPropertiesForKeys: nil,
            options: [.skipsHiddenFiles]
        ) else {
            return nil
        }
        if let slave = items.first(where: { $0.pathExtension.lowercased() == "slave" }) {
            return slave.lastPathComponent
        }
        if let enumerator = fm.enumerator(at: dir, includingPropertiesForKeys: nil, options: [.skipsHiddenFiles]) {
            for case let url as URL in enumerator {
                if url.pathExtension.lowercased() == "slave" {
                    return url.path.replacingOccurrences(of: dir.path + "/", with: "")
                }
            }
        }
        return nil
    }
}
