import AppKit
import Foundation

final class UpdateChecker {
    static let shared = UpdateChecker()

    private let repoSlug = "tlonowski/amiga-emu"
    private let lastCheckKey = "lastUpdateCheckDate"
    private let skippedTagKey = "skippedUpdateTag"
    private let checkInterval: TimeInterval = 24 * 60 * 60
    private var inFlight = false

    private struct GitHubRelease: Decodable {
        struct Asset: Decodable {
            let name: String
            let browserDownloadURL: URL
            enum CodingKeys: String, CodingKey {
                case name
                case browserDownloadURL = "browser_download_url"
            }
        }
        let tagName: String
        let name: String?
        let body: String?
        let htmlURL: URL
        let assets: [Asset]
        enum CodingKeys: String, CodingKey {
            case tagName = "tag_name"
            case name
            case body
            case htmlURL = "html_url"
            case assets
        }
    }

    var currentVersion: String {
        Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0.0.0"
    }

    var currentBuild: String {
        Bundle.main.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? "0"
    }

    func scheduleBackgroundCheckIfNeeded() {
        let last = UserDefaults.standard.object(forKey: lastCheckKey) as? Date
        if let last, Date().timeIntervalSince(last) < checkInterval {
            return
        }
        DispatchQueue.main.asyncAfter(deadline: .now() + 3.0) { [weak self] in
            self?.checkForUpdates(interactive: false)
        }
    }

    func checkForUpdates(interactive: Bool) {
        guard !inFlight else { return }
        guard let url = URL(string: "https://api.github.com/repos/\(repoSlug)/releases/latest") else {
            return
        }
        inFlight = true

        var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 12.0)
        request.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        request.setValue("AmiTheEmu/\(currentVersion)", forHTTPHeaderField: "User-Agent")

        URLSession.shared.dataTask(with: request) { [weak self] data, response, error in
            DispatchQueue.main.async {
                guard let self else { return }
                self.inFlight = false
                UserDefaults.standard.set(Date(), forKey: self.lastCheckKey)

                if let error {
                    if interactive {
                        self.showError(error.localizedDescription)
                    }
                    return
                }
                if let http = response as? HTTPURLResponse, !(200...299).contains(http.statusCode) {
                    if interactive {
                        self.showError("GitHub HTTP \(http.statusCode)")
                    }
                    return
                }
                guard let data else {
                    if interactive {
                        self.showError(L10n.t("Brak odpowiedzi z serwera GitHub.", "Empty response from GitHub."))
                    }
                    return
                }

                let release: GitHubRelease
                do {
                    release = try JSONDecoder().decode(GitHubRelease.self, from: data)
                } catch {
                    if interactive {
                        self.showError(error.localizedDescription)
                    }
                    return
                }

                let remoteVer = Self.normalizeVersion(release.tagName)
                if Self.compareVersions(remoteVer, self.currentVersion) == .orderedDescending {
                    let skipped = UserDefaults.standard.string(forKey: self.skippedTagKey)
                    if !interactive && skipped == release.tagName {
                        return
                    }
                    self.presentUpdateAvailable(release: release, remoteVersion: remoteVer, interactive: interactive)
                } else if interactive {
                    self.presentUpToDate()
                }
            }
        }.resume()
    }

    private func presentUpToDate() {
        let alert = NSAlert()
        alert.alertStyle = .informational
        alert.messageText = L10n.t("Masz najnowszą wersję", "You're up to date")
        alert.informativeText = L10n.t(
            "Ami the Emu \(currentVersion) (kompilacja \(currentBuild)) jest aktualna.",
            "Ami the Emu \(currentVersion) (build \(currentBuild)) is the latest version."
        )
        alert.addButton(withTitle: "OK")
        alert.runModal()
    }

    private func showError(_ detail: String) {
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = L10n.t("Nie udało się sprawdzić aktualizacji", "Could not check for updates")
        alert.informativeText = detail
        alert.addButton(withTitle: "OK")
        alert.addButton(withTitle: L10n.t("Otwórz GitHub", "Open GitHub"))
        if alert.runModal() == .alertSecondButtonReturn,
           let url = URL(string: "https://github.com/\(repoSlug)/releases") {
            NSWorkspace.shared.open(url)
        }
    }

    private func presentUpdateAvailable(release: GitHubRelease, remoteVersion: String, interactive: Bool) {
        let dmgAsset = release.assets.first(where: { $0.name.lowercased().hasSuffix(".dmg") })
        let alert = NSAlert()
        alert.alertStyle = .informational
        alert.messageText = L10n.t(
            "Dostępna nowa wersja: \(remoteVersion)",
            "New version available: \(remoteVersion)"
        )
        let notesPreview = Self.formatNotesPreview(release.body)
        var info = L10n.t(
            "Twoja wersja: \(currentVersion) (kompilacja \(currentBuild)).",
            "Current version: \(currentVersion) (build \(currentBuild))."
        )
        if !notesPreview.isEmpty {
            info += "\n\n" + notesPreview
        }
        alert.informativeText = info

        if dmgAsset != nil {
            alert.addButton(withTitle: L10n.t("Pobierz DMG", "Download DMG"))
        }
        alert.addButton(withTitle: L10n.t("Strona release’u", "Release Page"))
        alert.addButton(withTitle: interactive
            ? L10n.t("Później", "Later")
            : L10n.t("Pomiń tę wersję", "Skip This Version"))

        let response = alert.runModal()
        if dmgAsset != nil {
            switch response {
            case .alertFirstButtonReturn:
                if let asset = dmgAsset {
                    downloadAndOpenDMG(asset: asset)
                }
            case .alertSecondButtonReturn:
                NSWorkspace.shared.open(release.htmlURL)
            default:
                if !interactive {
                    UserDefaults.standard.set(release.tagName, forKey: skippedTagKey)
                }
            }
        } else {
            switch response {
            case .alertFirstButtonReturn:
                NSWorkspace.shared.open(release.htmlURL)
            default:
                if !interactive {
                    UserDefaults.standard.set(release.tagName, forKey: skippedTagKey)
                }
            }
        }
    }

    private func downloadAndOpenDMG(asset: GitHubRelease.Asset) {
        let downloadsDir = FileManager.default.urls(for: .downloadsDirectory, in: .userDomainMask).first
            ?? URL(fileURLWithPath: NSHomeDirectory()).appendingPathComponent("Downloads")
        let destURL = downloadsDir.appendingPathComponent(asset.name)

        URLSession.shared.downloadTask(with: asset.browserDownloadURL) { [weak self] tmpURL, _, error in
            DispatchQueue.main.async {
                guard let self else { return }
                if let error {
                    self.showError(error.localizedDescription)
                    return
                }
                guard let tmpURL else {
                    self.showError(L10n.t("Nie udało się pobrać pliku DMG.", "Failed to download DMG file."))
                    return
                }
                do {
                    if FileManager.default.fileExists(atPath: destURL.path) {
                        try FileManager.default.removeItem(at: destURL)
                    }
                    try FileManager.default.moveItem(at: tmpURL, to: destURL)
                    NSWorkspace.shared.activateFileViewerSelecting([destURL])
                    NSWorkspace.shared.open(destURL)
                } catch {
                    self.showError(error.localizedDescription)
                }
            }
        }.resume()
    }

    private static func normalizeVersion(_ raw: String) -> String {
        var s = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        if s.hasPrefix("v") || s.hasPrefix("V") {
            s.removeFirst()
        }
        return s
    }

    private static func compareVersions(_ a: String, _ b: String) -> ComparisonResult {
        let pa = a.split(separator: ".").map { Int($0) ?? 0 }
        let pb = b.split(separator: ".").map { Int($0) ?? 0 }
        let count = max(pa.count, pb.count)
        for i in 0..<count {
            let va = i < pa.count ? pa[i] : 0
            let vb = i < pb.count ? pb[i] : 0
            if va < vb { return .orderedAscending }
            if va > vb { return .orderedDescending }
        }
        return .orderedSame
    }

    private static func formatNotesPreview(_ body: String?) -> String {
        guard let body else { return "" }
        let lines = body
            .split(separator: "\n", omittingEmptySubsequences: false)
            .map { $0.trimmingCharacters(in: .whitespaces) }
            .filter { !$0.isEmpty }
            .prefix(10)
        return lines.joined(separator: "\n")
    }
}
