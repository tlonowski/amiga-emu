import Foundation

struct WHDLoadPackage {
    let lhaPath: String
    let gameDirPath: String
    let slaveName: String?
    let scriptName: String
}

enum WHDLoadError: LocalizedError {
    case extractionFailed(String)

    var errorDescription: String? {
        switch self {
        case .extractionFailed(let msg):
            return msg
        }
    }
}

enum WHDLoadManager {
    static var extractedRootPath: String {
        AmigaPaths.whdloadDirectoryPath + "/_Extracted"
    }

    static func preparePackage(lhaPath: String) throws -> WHDLoadPackage {
        let fm = FileManager.default
        let lhaURL = URL(fileURLWithPath: lhaPath)
        let pkgName = lhaURL.deletingPathExtension().lastPathComponent
        let destRoot = URL(fileURLWithPath: extractedRootPath, isDirectory: true)
            .appendingPathComponent(pkgName, isDirectory: true)

        try? fm.createDirectory(at: destRoot.deletingLastPathComponent(), withIntermediateDirectories: true)

        let markerURL = destRoot.appendingPathComponent(".whdload_ok")
        var needsExtract = !fm.fileExists(atPath: markerURL.path)
        if !needsExtract,
           let lhaAttrs = try? fm.attributesOfItem(atPath: lhaPath),
           let lhaDate = lhaAttrs[.modificationDate] as? Date,
           let markAttrs = try? fm.attributesOfItem(atPath: markerURL.path),
           let markDate = markAttrs[.modificationDate] as? Date,
           lhaDate > markDate {
            needsExtract = true
        }

        if needsExtract {
            if fm.fileExists(atPath: destRoot.path) {
                try? fm.removeItem(at: destRoot)
            }
            try fm.createDirectory(at: destRoot, withIntermediateDirectories: true)
            try extractArchive(lhaPath: lhaPath, into: destRoot.path)
            fm.createFile(atPath: markerURL.path, contents: Data())
        }

        let gameDir = resolveGameDirectory(root: destRoot)
        let slaveName = findSlaveName(in: gameDir)
        let scriptName = "RunWHDLoad"

        if let slave = slaveName {
            let script = "CD Mac:\nWHDLoad SLAVE=\"\(slave)\" PRELOAD\n"
            let scriptURL = gameDir.appendingPathComponent(scriptName)
            try? script.write(to: scriptURL, atomically: true, encoding: .utf8)
        }

        return WHDLoadPackage(
            lhaPath: lhaPath,
            gameDirPath: gameDir.path,
            slaveName: slaveName,
            scriptName: scriptName
        )
    }

    private static func extractArchive(lhaPath: String, into destDir: String) throws {
        // 1. Built-in macOS bsdtar (libarchive supports LHA/LZH)
        if runExtractor("/usr/bin/bsdtar", args: ["-xf", lhaPath, "-C", destDir]) {
            return
        }
        // 2. Homebrew lha fallback
        if FileManager.default.isExecutableFile(atPath: "/opt/homebrew/bin/lha"),
           runExtractor("/opt/homebrew/bin/lha", args: ["-x", "-w=\(destDir)", lhaPath]) {
            return
        }
        // 3. Homebrew unar fallback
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
        let files = items.filter {
            (try? $0.resourceValues(forKeys: [.isDirectoryKey]).isDirectory) != true
        }
        if subdirs.count == 1 && files.isEmpty {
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
        // Fallback: search one level deeper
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
