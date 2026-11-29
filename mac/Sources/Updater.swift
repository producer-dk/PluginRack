import AppKit
import Foundation
import Security

/// Dialogs, messages and tooltips follow the system language (Korean on a Korean Mac, else English). Panel labels
/// (BYPASS, OUTPUT, EDIT…) stay English everywhere as part of the hardware look.
let rackKorean: Bool = Locale.preferredLanguages.first?.hasPrefix("ko") ?? false
func tr(_ en: String, _ ko: String) -> String { rackKorean ? ko : en }

/// This build's version ("1.1.3"), shown small in the footer.
let rackVersion: String = {
    #if !APP_STORE
    if let v = ProcessInfo.processInfo.environment["PR_UPDATE_CURRENT"], !v.isEmpty { return v }
    #endif
    return Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0.0.0"
}()

#if !APP_STORE
/// In-app updates for the directly distributed (Developer ID) build. The Mac App Store build is compiled with
/// -D APP_STORE and leaves all of this out: the App Store updates it.
///
/// Check: GET the latest GitHub release at launch and then daily. Install: download the release's -mac.dmg, mount
/// it, accept the app inside only if it is signed by our Developer ID team, notarized and has this bundle id, copy
/// it next to the running app, quit, swap the bundles and open the new one.
///
/// Test hooks: PR_UPDATE_FEED=<url of a release JSON> replaces the GitHub API URL, PR_UPDATE_CURRENT=<x.y.z>.
@MainActor
final class Updater: ObservableObject {
    static let shared = Updater()
    nonisolated static let teamID = "7BYE47NT84"
    nonisolated private static let latestAPI = URL(string: "https://api.github.com/repos/producer-dk/PluginRack/releases/latest")!

    struct Release {
        let version: String
        let page: URL
        let dmg: URL?
    }

    enum State: Equatable {
        case idle
        case available(String)
        case busy(String) // "Downloading 40%", "Installing…"
    }

    @Published private(set) var state: State = .idle
    private(set) var release: Release?
    private var timer: Timer?

    /// Label of the footer pill, or nil when there is nothing to show.
    var pillText: String? {
        switch state {
        case .idle: return nil
        case .available(let v): return "Update \(v)"  // panel label: English like the rest of the face
        case .busy(let t): return t
        }
    }

    func start() {
        guard timer == nil, !RackModel.sandboxed else { return }
        check()
        timer = Timer.scheduledTimer(withTimeInterval: 24 * 60 * 60, repeats: true) { _ in
            Task { @MainActor in Updater.shared.check() }
        }
    }

    func check() {
        let env = ProcessInfo.processInfo.environment["PR_UPDATE_FEED"]
        let url = env.flatMap(URL.init(string:)) ?? Self.latestAPI
        var req = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 20)
        req.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        req.setValue("dk-PLUG-IN-RACK/\(rackVersion) (macOS)", forHTTPHeaderField: "User-Agent")
        URLSession.shared.dataTask(with: req) { data, response, _ in
            guard let data, (response as? HTTPURLResponse)?.statusCode == 200,
                  let rel = Self.parse(data) else { return }
            Task { @MainActor in
                let u = Updater.shared
                guard Self.isNewer(rel.version, than: rackVersion) else { return }
                if case .busy = u.state { return }
                u.release = rel
                u.state = .available(rel.version)
            }
        }.resume()
    }

    nonisolated static func parse(_ data: Data) -> Release? {
        guard let j = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              var tag = j["tag_name"] as? String else { return nil }
        if tag.hasPrefix("v") || tag.hasPrefix("V") { tag.removeFirst() }
        let page = (j["html_url"] as? String).flatMap(URL.init(string:))
            ?? URL(string: "https://github.com/producer-dk/PluginRack/releases/latest")!
        let assets = j["assets"] as? [[String: Any]] ?? []
        let dmg = assets.compactMap { $0["browser_download_url"] as? String }
            .first { $0.hasSuffix("-\(tag)-mac.dmg") }
            .flatMap(URL.init(string:))
        return Release(version: tag, page: page, dmg: dmg)
    }

    nonisolated static func isNewer(_ a: String, than b: String) -> Bool {
        let x = a.split(separator: ".").map { Int($0) ?? 0 }, y = b.split(separator: ".").map { Int($0) ?? 0 }
        for i in 0..<3 {
            let p = i < x.count ? x[i] : 0, q = i < y.count ? y[i] : 0
            if p != q { return p > q }
        }
        return false
    }

    // MARK: install

    /// Where the running app lives, if this process may replace it there.
    private var replaceableBundle: URL? {
        let app = Bundle.main.bundleURL
        let fm = FileManager.default
        guard app.pathExtension == "app", fm.isWritableFile(atPath: app.deletingLastPathComponent().path),
              fm.isWritableFile(atPath: app.path) else { return nil }
        // never from a mounted disk image or App Translocation
        if app.path.hasPrefix("/Volumes/") || app.path.contains("/AppTranslocation/") { return nil }
        return app
    }

    func pillClicked() {
        guard case .available = state, let rel = release else { return }
        let canInstall = rel.dmg != nil && replaceableBundle != nil
        let alert = NSAlert()
        alert.messageText = tr("\(rackProductName) \(rel.version) is available", "\(rackProductName) \(rel.version) 버전이 나왔어요")
        alert.informativeText = tr("You have \(rackVersion). ", "지금 버전은 \(rackVersion)이에요. ") + (canInstall
            ? tr("The update is downloaded and its Apple signature checked, then \(rackProductName) quits, is replaced and opens again. Your chain and settings are kept.",
                 "업데이트를 받아 Apple 서명을 확인한 뒤, \(rackProductName)이 종료되고 새 버전으로 바뀐 다음 다시 열려요. 체인과 설정은 그대로 유지돼요.")
            : tr("Download the new version from the release page and replace the app in Applications.",
                 "릴리스 페이지에서 새 버전을 받아 응용 프로그램 폴더의 앱을 바꿔 주세요."))
        if canInstall { alert.addButton(withTitle: tr("Install Now", "지금 설치")) }
        alert.addButton(withTitle: tr("Release Page", "릴리스 페이지"))
        alert.addButton(withTitle: tr("Later", "나중에"))
        let r = alert.runModal()
        if canInstall && r == .alertFirstButtonReturn {
            install(rel)
        } else if r == (canInstall ? .alertSecondButtonReturn : .alertFirstButtonReturn) {
            NSWorkspace.shared.open(rel.page)
        }
    }

    private func install(_ rel: Release) {
        guard let dmg = rel.dmg, let app = replaceableBundle else { return }
        state = .busy(tr("Downloading…", "받는 중…"))
        let task = URLSession.shared.downloadTask(with: dmg) { file, response, error in
            var kept: URL?
            if let file, (response as? HTTPURLResponse)?.statusCode == 200 {
                let dst = FileManager.default.temporaryDirectory.appendingPathComponent("dk-plug-in-rack-update-\(UUID().uuidString).dmg")
                if (try? FileManager.default.moveItem(at: file, to: dst)) != nil { kept = dst }
            }
            Task.detached {
                let result: Result<URL, UpdateError>
                if let kept { result = Self.prepare(dmg: kept, replacing: app, expecting: rel.version) }
                else { result = .failure(UpdateError(tr("Download failed", "받기에 실패했어요") + (error.map { ": \($0.localizedDescription)" } ?? "."))) }
                try? FileManager.default.removeItem(at: kept ?? URL(fileURLWithPath: "/nonexistent"))
                await MainActor.run { Updater.shared.finish(result, rel: rel, app: app) }
            }
        }
        downloading = true
        progressObservation = task.progress.observe(\.fractionCompleted) { p, _ in
            let pct = Int(p.fractionCompleted * 100)
            Task { @MainActor in
                if case .busy = Updater.shared.state, Updater.shared.downloading { Updater.shared.state = .busy(tr("Downloading \(pct)%", "받는 중 \(pct)%")) }
            }
        }
        task.resume()
    }

    private var progressObservation: NSKeyValueObservation?
    fileprivate var downloading = false

    struct UpdateError: Error { let text: String; init(_ t: String) { text = t } }

    /// Mounts the disk image, checks the app in it and copies it next to `app` as a hidden staging bundle.
    nonisolated static func prepare(dmg: URL, replacing app: URL, expecting version: String) -> Result<URL, UpdateError> {
        let mount = FileManager.default.temporaryDirectory.appendingPathComponent("dk-plug-in-rack-mnt-\(UUID().uuidString)")
        guard run("/usr/bin/hdiutil", ["attach", "-nobrowse", "-readonly", "-noautoopen", "-quiet", "-mountpoint", mount.path, dmg.path]) == 0 else {
            return .failure(UpdateError(tr("Could not open the downloaded disk image.", "받은 디스크 이미지를 열지 못했어요.")))
        }
        defer { _ = run("/usr/bin/hdiutil", ["detach", "-quiet", "-force", mount.path]) }
        guard let newApp = (try? FileManager.default.contentsOfDirectory(at: mount, includingPropertiesForKeys: nil))?
            .first(where: { $0.pathExtension == "app" }) else {
            return .failure(UpdateError(tr("The disk image holds no app.", "디스크 이미지에 앱이 없어요.")))
        }
        if let e = verify(newApp, version: version) { return .failure(UpdateError(e)) }
        let staged = app.deletingLastPathComponent().appendingPathComponent(".\(app.deletingPathExtension().lastPathComponent)-update.app")
        try? FileManager.default.removeItem(at: staged)
        guard run("/usr/bin/ditto", [newApp.path, staged.path]) == 0 else {
            return .failure(UpdateError(tr("Could not copy the new version next to the app.", "새 버전을 앱 옆에 복사하지 못했어요.")))
        }
        // the copy must still be the same signed app
        if let e = verify(staged, version: version) {
            try? FileManager.default.removeItem(at: staged)
            return .failure(UpdateError(e))
        }
        return .success(staged)
    }

    /// nil when `app` is our Developer ID-signed, notarized app with this bundle id and the expected version.
    nonisolated static func verify(_ app: URL, version: String) -> String? {
        guard let info = Bundle(url: app)?.infoDictionary,
              info["CFBundleIdentifier"] as? String == Bundle.main.bundleIdentifier,
              info["CFBundleShortVersionString"] as? String == version else {
            return tr("The downloaded app is not the expected version of \(rackProductName).", "받은 앱이 예상한 \(rackProductName) 버전이 아니에요.")
        }
        var code: SecStaticCode?
        var req: SecRequirement?
        let id = Bundle.main.bundleIdentifier ?? ""
        let text = "anchor apple generic and identifier \"\(id)\" and certificate leaf[subject.OU] = \"\(teamID)\" and notarized"
        guard SecStaticCodeCreateWithPath(app as CFURL, [], &code) == errSecSuccess, let code,
              SecRequirementCreateWithString(text as CFString, [], &req) == errSecSuccess, let req else {
            return tr("Could not check the downloaded app's signature.", "받은 앱의 서명을 확인하지 못했어요.")
        }
        let flags = SecCSFlags(rawValue: kSecCSCheckAllArchitectures | kSecCSStrictValidate | kSecCSCheckNestedCode)
        guard SecStaticCodeCheckValidity(code, flags, req) == errSecSuccess else {
            return tr("The downloaded app is not signed by Producer dk, so it was not installed.", "받은 앱이 Producer dk의 서명이 아니어서 설치하지 않았어요.")
        }
        return nil
    }

    @discardableResult
    nonisolated static func run(_ tool: String, _ args: [String]) -> Int32 {
        let p = Process()
        p.executableURL = URL(fileURLWithPath: tool)
        p.arguments = args
        p.standardOutput = FileHandle.nullDevice
        p.standardError = FileHandle.nullDevice
        do { try p.run() } catch { return -1 }
        p.waitUntilExit()
        return p.terminationStatus
    }

    private func finish(_ result: Result<URL, UpdateError>, rel: Release, app: URL) {
        progressObservation = nil
        switch result {
        case .failure(let e):
            downloading = false
            state = .available(rel.version)
            let alert = NSAlert()
            alert.messageText = tr("The update was not installed", "업데이트를 설치하지 않았어요")
            alert.informativeText = e.text + tr("\n\nOpen the release page to download it yourself?", "\n\n릴리스 페이지를 열어 직접 받을까요?")
            alert.addButton(withTitle: tr("Release Page", "릴리스 페이지"))
            alert.addButton(withTitle: tr("Cancel", "취소"))
            if alert.runModal() == .alertFirstButtonReturn { NSWorkspace.shared.open(rel.page) }
        case .success(let staged):
            downloading = false
            state = .busy(tr("Installing…", "설치 중…"))
            // Once this process has quit: move the old bundle aside, put the new one in its place, open it.
            let script = """
            while /bin/kill -0 "$1" 2>/dev/null; do /bin/sleep 0.2; done
            old="$2"; new="$3"; aside="$(/usr/bin/mktemp -d)/old.app"
            if /bin/mv "$old" "$aside"; then
              if /bin/mv "$new" "$old"; then /bin/rm -rf "$aside"; else /bin/mv "$aside" "$old"; fi
            fi
            /bin/rm -rf "$new"
            /usr/bin/open "$old"
            """
            let p = Process()
            p.executableURL = URL(fileURLWithPath: "/bin/sh")
            p.arguments = ["-c", script, "sh", String(ProcessInfo.processInfo.processIdentifier), app.path, staged.path]
            do {
                try p.run()
            } catch {
                state = .available(rel.version)
                return
            }
            NSApp.terminate(nil)
        }
    }
}
#endif
