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
        appMenu.addItem(withTitle: "MIDI Setup…", action: #selector(changeMIDI), keyEquivalent: "m").target = self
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
        configureMIDI()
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
    private struct Endpoint {
        let id: Int32
        let name: String
        let output: Bool
    }
    private var prefsURL: URL {
        FileManager.default.homeDirectoryForCurrentUser
            .appendingPathComponent("Library/Application Support/MCL Desktop/midi-preferences.json")
    }
    private func endpoints() throws -> [Endpoint] {
        let p = Process()
        let pipe = Pipe()
        p.executableURL = resources.appendingPathComponent("host/coremidi-bridge")
        p.arguments = ["--list-ids"]
        p.standardOutput = pipe
        p.standardError = FileHandle.standardError
        try p.run()
        let data = pipe.fileHandleForReading.readDataToEndOfFile()
        p.waitUntilExit()
        guard p.terminationStatus == 0 else {
            throw NSError(domain: "MCL MIDI", code: Int(p.terminationStatus), userInfo: [NSLocalizedDescriptionKey: "CoreMIDI device discovery failed."])
        }
        return String(decoding: data, as: UTF8.self).split(separator: "\n").compactMap { line in
            let parts = line.split(separator: " ", maxSplits: 2, omittingEmptySubsequences: false)
            guard parts.count == 3, let id = Int32(parts[1]), parts[0] == "IN" || parts[0] == "OUT" else { return nil }
            let hex = Array(parts[2].utf8)
            guard hex.count % 2 == 0 else { return nil }
            var bytes = [UInt8]()
            for i in stride(from: 0, to: hex.count, by: 2) {
                guard let byte = UInt8(String(decoding: hex[i..<i+2], as: UTF8.self), radix: 16) else { return nil }
                bytes.append(byte)
            }
            let name = String(decoding: bytes, as: UTF8.self)
            return Endpoint(id: id, name: name.isEmpty ? "MIDI endpoint \(id)" : name, output: parts[0] == "OUT")
        }
    }
    @objc private func changeMIDI() {
        let alert = NSAlert()
        alert.messageText = "Change MIDI ports?"
        alert.informativeText = "Stop playback and save your project first. The engine will restart."
        alert.addButton(withTitle: "Continue")
        alert.addButton(withTitle: "Cancel")
        guard alert.runModal() == .alertFirstButtonReturn else { return }
        stop()
        configureMIDI()
    }
    private func configureMIDI() {
        web.loadHTMLString("<h2>MCL MIDI setup</h2><p>Select the Machinedrum input and output before starting.</p>", baseURL: nil)
        while true {
            var devices: [Endpoint] = []
            var errorText: String?
            do { devices = try endpoints() } catch { errorText = error.localizedDescription }
            let inputs = devices.filter { !$0.output }
            let outputs = devices.filter { $0.output }
            let saved = (try? JSONSerialization.jsonObject(with: Data(contentsOf: prefsURL))) as? [String: Any]
            let previous = saved?["ports"] as? [[String: Any]] ?? [saved ?? [:], [:], [:]]
            let view = NSView(frame: NSRect(x: 0, y: 0, width: 440, height: 330))
            var inputMenus = [NSPopUpButton]()
            var outputMenus = [NSPopUpButton]()
            let names = ["Port 1 — DIN A", "Port 2 — DIN B", "Port 3 — USB"]
            for port in 0..<3 {
                let y = CGFloat(220 - port * 110)
                let title = NSTextField(labelWithString: names[port] + (port == 0 ? " (required)" : " (optional)"))
                title.font = NSFont.boldSystemFont(ofSize: 13)
                title.frame = NSRect(x: 0, y: y+86, width: 440, height: 20)
                view.addSubview(title)
                for (key, list, offset) in [("input", inputs, 48), ("output", outputs, 12)] {
                    let label = NSTextField(labelWithString: key == "input" ? "Input" : "Output")
                    label.frame = NSRect(x: 0, y: y+CGFloat(offset)+4, width: 65, height: 20)
                    let popup = NSPopUpButton(frame: NSRect(x: 68, y: y+CGFloat(offset), width: 372, height: 28))
                    popup.addItem(withTitle: port == 0 ? "Choose MIDI " + key : "Not connected")
                    for ep in list { popup.addItem(withTitle: ep.name + " [\(ep.id)]") }
                    if port < previous.count, let uid = previous[port][key] as? Int,
                       let i = list.firstIndex(where: { Int($0.id) == uid }) { popup.selectItem(at: i+1) }
                    view.addSubview(label)
                    view.addSubview(popup)
                    if key == "input" { inputMenus.append(popup) } else { outputMenus.append(popup) }
                }
            }
            let alert = NSAlert()
            alert.messageText = "MCL MIDI setup"
            alert.informativeText = errorText ?? (inputs.isEmpty || outputs.isEmpty ? "No usable MIDI input/output pair found. Connect your interface and refresh." : "Choose the primary Machinedrum connection and any additional MIDI ports.")
            alert.accessoryView = view
            alert.addButton(withTitle: "Start MCL")
            alert.addButton(withTitle: "Refresh Devices")
            alert.addButton(withTitle: "Quit")
            alert.buttons[0].isEnabled = !inputs.isEmpty && !outputs.isEmpty
            let result = alert.runModal()
            if result == .alertThirdButtonReturn { NSApp.terminate(nil); return }
            if result != .alertFirstButtonReturn { continue }
            guard inputMenus[0].indexOfSelectedItem > 0, outputMenus[0].indexOfSelectedItem > 0 else {
                let warning = NSAlert(); warning.messageText = "Select both MIDI ports"; warning.runModal(); continue
            }
            do {
                var ports = [[String: Any]]()
                var usedInputs = Set<Int>(), usedOutputs = Set<Int>()
                for port in 0..<3 {
                    let i = inputMenus[port].indexOfSelectedItem
                    let o = outputMenus[port].indexOfSelectedItem
                    var pair: [String: Any] = ["input": NSNull(), "output": NSNull()]
                    if i > 0 {
                        let uid = Int(inputs[i-1].id)
                        guard usedInputs.insert(uid).inserted else { throw NSError(domain: "MCL MIDI", code: 1, userInfo: [NSLocalizedDescriptionKey: "The same MIDI input cannot be assigned twice."]) }
                        pair["input"] = uid
                    }
                    if o > 0 {
                        let uid = Int(outputs[o-1].id)
                        guard usedOutputs.insert(uid).inserted else { throw NSError(domain: "MCL MIDI", code: 2, userInfo: [NSLocalizedDescriptionKey: "The same MIDI output cannot be assigned twice."]) }
                        pair["output"] = uid
                    }
                    ports.append(pair)
                }
                let prefs = ["ports": ports]
                try FileManager.default.createDirectory(at: prefsURL.deletingLastPathComponent(), withIntermediateDirectories: true)
                try JSONSerialization.data(withJSONObject: prefs).write(to: prefsURL, options: .atomic)
                start()
                return
            } catch {
                let warning = NSAlert(); warning.messageText = "Could not save MIDI preferences"; warning.informativeText = error.localizedDescription; warning.runModal()
            }
        }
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
