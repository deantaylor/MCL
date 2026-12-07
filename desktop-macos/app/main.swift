import AppKit
import WebKit

final class App: NSObject, NSApplicationDelegate, WKNavigationDelegate, NSWindowDelegate {
    private var window: NSWindow!
    private var web: WKWebView!
    private var host: Process?
    private var stdout: Pipe?
    private var stderr: Pipe?
    private var origin: URL?
    private var pending = Data()
    private var generation = 0
    private var quitting = false
    private var lastError = ""
    private let resources = Bundle.main.resourceURL!

    func applicationDidFinishLaunching(_ notification: Notification) {
        NSApp.setActivationPolicy(.regular)
        let menu = NSMenu()
        let appItem = NSMenuItem()
        menu.addItem(appItem)
        let appMenu = NSMenu()
        appMenu.addItem(withTitle: "Restart MCL Engine", action: #selector(restart), keyEquivalent: "r").target = self
        let controller = NSMenuItem(title: "Enable Komplete Kontrol", action: #selector(toggleController(_:)), keyEquivalent: "")
        controller.target = self
        controller.state = controllerEnabled ? .on : .off
        appMenu.addItem(controller)
        appMenu.addItem(.separator())
        appMenu.addItem(withTitle: "Quit MCL", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        appItem.submenu = appMenu
        NSApp.mainMenu = menu

        web = WKWebView(frame: .zero)
        web.navigationDelegate = self
        window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 800, height: 900),
                          styleMask: [.titled, .closable, .miniaturizable, .resizable],
                          backing: .buffered, defer: false)
        window.title = "MCL Desktop"
        window.minSize = NSSize(width: 420, height: 500)
        window.contentView = web
        window.delegate = self
        window.center()
        window.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
        start()
    }
    private var controllerEnabled: Bool {
        UserDefaults.standard.object(forKey: "encdrEnabled") == nil
            ? FileManager.default.isExecutableFile(atPath: resources.appendingPathComponent("host/encdr/target/release/mcl-encdr").path)
            : UserDefaults.standard.bool(forKey: "encdrEnabled")
    }
    @objc private func toggleController(_ item: NSMenuItem) {
        let enabled = !controllerEnabled
        UserDefaults.standard.set(enabled, forKey: "encdrEnabled")
        item.state = enabled ? .on : .off
        restart()
    }
    @objc private func restart() {
        let alert = NSAlert()
        alert.messageText = "Restart MCL engine?"
        alert.informativeText = "Stop Machinedrum playback and save your project before restarting. Unsaved changes may be lost."
        alert.addButton(withTitle: "Restart")
        alert.addButton(withTitle: "Cancel")
        guard alert.runModal() == .alertFirstButtonReturn else { return }
        stop()
        start()
    }
    private func start() {
        generation += 1
        let current = generation
        pending = Data()
        lastError = ""
        origin = nil
        web.loadHTMLString("<h2>Starting MCL…</h2>", baseURL: nil)
        let p = Process()
        let out = Pipe(), err = Pipe()
        p.executableURL = resources.appendingPathComponent("node")
        p.arguments = [resources.appendingPathComponent("host/server.mjs").path,
                       resources.appendingPathComponent("mcl.wasm").path]
        p.currentDirectoryURL = resources
        var env = ProcessInfo.processInfo.environment
        env["MCL_COREMIDI"] = "auto"
        env["MCL_ENCDR"] = controllerEnabled ? "1" : "0"
        p.environment = env
        p.standardOutput = out
        p.standardError = err
        p.standardInput = FileHandle.nullDevice
        host = p
        stdout = out
        stderr = err
        out.fileHandleForReading.readabilityHandler = { [weak self] handle in
            let data = handle.availableData
            if data.isEmpty { handle.readabilityHandler = nil; return }
            DispatchQueue.main.async { self?.consume(data, generation: current) }
        }
        err.fileHandleForReading.readabilityHandler = { [weak self] handle in
            let data = handle.availableData
            if data.isEmpty { handle.readabilityHandler = nil; return }
            let message = String(decoding: data, as: UTF8.self)
            DispatchQueue.main.async {
                guard let self = self, self.generation == current else { return }
                self.lastError = String((self.lastError + message).suffix(6000))
                NSLog("%@", message)
            }
        }
        p.terminationHandler = { [weak self] process in
            DispatchQueue.main.async {
                guard let self = self, self.generation == current, !self.quitting else { return }
                self.showError("MCL engine exited (\(process.terminationStatus)).\n" + self.lastError)
            }
        }
        do { try p.run() } catch { showError("Could not launch engine: \(error)") }
    }
    private func consume(_ data: Data, generation current: Int) {
        guard generation == current else { return }
        pending.append(data)
        while let end = pending.firstIndex(of: 10) {
            let line = String(decoding: pending[..<end], as: UTF8.self)
            pending.removeSubrange(...end)
            if origin == nil, line.hasPrefix("Open "),
               let url = URL(string: String(line.dropFirst(5))),
               url.scheme == "http", url.host == "127.0.0.1", url.port != nil {
                origin = url
                web.load(URLRequest(url: url))
            }
        }
        if pending.count > 65536 { pending.removeAll() }
    }
    private func showError(_ message: String) {
        let escaped = message.replacingOccurrences(of: "&", with: "&amp;").replacingOccurrences(of: "<", with: "&lt;").replacingOccurrences(of: ">", with: "&gt;")
        web.loadHTMLString("<h2>MCL could not start</h2><pre>\(escaped)</pre><p>Use MCL → Restart MCL Engine to retry.</p>", baseURL: nil)
    }
    func webView(_ webView: WKWebView, decidePolicyFor action: WKNavigationAction, decisionHandler: @escaping (WKNavigationActionPolicy) -> Void) {
        guard let url = action.request.url else { decisionHandler(.cancel); return }
        if url.scheme == "about" || (url.scheme == "http" && url.host == origin?.host && url.port == origin?.port) {
            decisionHandler(.allow)
        } else { decisionHandler(.cancel) }
    }
    private func stop() {
        generation += 1
        stdout?.fileHandleForReading.readabilityHandler = nil
        stderr?.fileHandleForReading.readabilityHandler = nil
        if let p = host, p.isRunning {
            p.interrupt()
            p.waitUntilExit()
        }
        host = nil
        stdout = nil
        stderr = nil
    }
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
    func applicationWillTerminate(_ notification: Notification) { quitting = true; stop() }
}
let app = NSApplication.shared
let delegate = App()
app.delegate = delegate
app.run()
