import AppKit
import WebKit
import Darwin

final class App: NSObject, NSApplicationDelegate, WKNavigationDelegate, NSWindowDelegate {
    private var window: NSWindow!
    private var web: WKWebView!
    private var host: Process?
    private var hostLaunched = false
    private var stdout: Pipe?
    private var stderr: Pipe?
    private var origin: URL?
    private var pending = Data()
    private var generation = 0
    private var quitting = false
    private var midiConfirmed = false
    private var lastError = ""
    private let resources = Bundle.main.resourceURL!
    private lazy var projects = ProjectStore(base: prefsURL.deletingLastPathComponent())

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
        let projectItem = NSMenuItem()
        menu.addItem(projectItem)
        let projectMenu = NSMenu(title: "Projects")
        for (title, action, key) in [
            ("Open workspace…", #selector(openWorkspace), "o"),
            ("New workspace…", #selector(newWorkspace), "n"),
            ("Import workspace…", #selector(importWorkspace), ""),
            ("Export workspace…", #selector(exportWorkspace), ""),
            ("Back up workspace now", #selector(backupWorkspace), ""),
            ("Restore backup…", #selector(restoreWorkspace), ""),
            ("Show workspace in Finder", #selector(showWorkspace), "")
        ] {
            projectMenu.addItem(withTitle: title, action: action, keyEquivalent: key).target = self
        }
        projectItem.submenu = projectMenu
        let midiItem = NSMenuItem()
        let midiMenu = NSMenu(title: "MIDI")
        midiMenu.addItem(withTitle: "Configure Ports…", action: #selector(changeMIDI), keyEquivalent: "m").target = self
        midiItem.submenu = midiMenu
        menu.addItem(midiItem)
        NSApp.mainMenu = menu

        window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 620, height: 400),
                          styleMask: [.titled, .closable, .miniaturizable, .fullSizeContentView],
                          backing: .buffered, defer: false)
        window.title = "MCL Desktop"
        window.appearance = NSAppearance(named: .darkAqua)
        window.titlebarAppearsTransparent = true
        window.backgroundColor = NSColor(srgbRed: 36.0/255, green: 39.0/255, blue: 43.0/255, alpha: 1)
        window.contentView?.wantsLayer = true
        window.isReleasedWhenClosed = false
        window.delegate = self
        window.center()
        // Keep the main panel hidden until MIDI setup has been accepted.
        NSApp.activate(ignoringOtherApps: true)
        // Start the modal only once the application launch callback has returned.
        DispatchQueue.main.async { [weak self] in self?.initialSetup() }
    }
    private func initialSetup() {
        trace("Initial setup")
        do { trace("Preparing workspace"); try projects.prepare() }
        catch {
            let alert = NSAlert()
            alert.messageText = "Could not open MCL workspace"
            alert.informativeText = error.localizedDescription
            alert.runModal()
            NSApp.terminate(nil)
            return
        }
        trace("Workspace prepared")
        if hasSavedMIDI() {
            midiConfirmed = true
            start()
        } else {
            configureMIDI()
        }
    }
    private func trace(_ message: String) {
        NSLog("MCL: %@", message)
        let url = prefsURL.deletingLastPathComponent().appendingPathComponent("startup.log")
        let data = Data((Date().description + " " + message + "\n").utf8)
        if let file = try? FileHandle(forWritingTo: url) {
            defer { try? file.close() }
            _ = try? file.seekToEnd()
            try? file.write(contentsOf: data)
        } else { try? data.write(to: url) }
    }
    private func projectError(_ error: Error) {
        let alert = NSAlert(); alert.messageText = "Workspace operation failed"; alert.informativeText = error.localizedDescription; alert.runModal()
    }
    private func confirmedWorkspaceStop() -> Bool {
        let alert = NSAlert()
        alert.messageText = "Stop MCL engine?"
        alert.informativeText = "Save your firmware project and stop playback first. Unsaved changes are not included in workspace copies."
        alert.addButton(withTitle: "Continue"); alert.addButton(withTitle: "Cancel")
        return alert.runModal() == .alertFirstButtonReturn
    }
    private func workspaceOperation(_ body: () throws -> Void) {
        guard confirmedWorkspaceStop() else { return }
        let wasRunning = host?.isRunning == true
        guard stop() else { return }
        do { if !wasRunning { try projects.snapshot() }; try body() } catch { projectError(error) }
        if wasRunning { start() }
    }
    private func chooseDirectory(_ title: String, initial: URL? = nil) -> URL? {
        let panel = NSOpenPanel(); panel.title = title; panel.canChooseFiles = false
        panel.canChooseDirectories = true; panel.allowsMultipleSelection = false; panel.directoryURL = initial
        return panel.runModal() == .OK ? panel.url : nil
    }
    @objc private func openWorkspace() {
        let list = projects.available()
        let popup = NSPopUpButton(frame: NSRect(x: 0,y: 0,width: 360,height: 30))
        popup.addItems(withTitles: list.map { $0.lastPathComponent })
        let alert = NSAlert(); alert.messageText = "Open MCL workspace"; alert.accessoryView = popup
        alert.addButton(withTitle: "Open"); alert.addButton(withTitle: "Cancel")
        guard alert.runModal() == .alertFirstButtonReturn, popup.indexOfSelectedItem >= 0 else { return }
        let selected = list[popup.indexOfSelectedItem]
        workspaceOperation { try projects.select(selected) }
    }
    @objc private func newWorkspace() {
        let field = NSTextField(frame: NSRect(x: 0,y: 0,width: 360,height: 26))
        let alert = NSAlert(); alert.messageText = "New MCL workspace"; alert.accessoryView = field
        alert.addButton(withTitle: "Create"); alert.addButton(withTitle: "Cancel")
        guard alert.runModal() == .alertFirstButtonReturn else { return }
        workspaceOperation { try projects.create(field.stringValue) }
    }
    @objc private func importWorkspace() {
        guard let source = chooseDirectory("Import MCL storage folder") else { return }
        workspaceOperation { try projects.importCopy(source) }
    }
    @objc private func exportWorkspace() {
        let panel = NSSavePanel(); panel.title = "Export MCL workspace folder"; panel.nameFieldStringValue = projects.current.lastPathComponent + "-export"
        guard panel.runModal() == .OK, let target = panel.url else { return }
        workspaceOperation { try projects.exportCopy(target) }
    }
    @objc private func backupWorkspace() {
        workspaceOperation { }
    }
    @objc private func restoreWorkspace() {
        guard let source = chooseDirectory("Choose a backup folder", initial: projects.backups) else { return }
        workspaceOperation { try projects.restoreCopy(source) }
    }
    @objc private func showWorkspace() { NSWorkspace.shared.activateFileViewerSelecting([projects.current]) }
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
        guard stop() else { return }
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
    private func hasSavedMIDI() -> Bool {
        guard let data = try? Data(contentsOf: prefsURL),
              let saved = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] else { return false }
        let ports = saved["ports"] as? [[String: Any]] ?? [saved]
        guard let primary = ports.first,
              primary["input"] is Int, primary["output"] is Int else { return false }
        return true
    }
    private func endpoints() throws -> [Endpoint] {
        let p = Process()
        let pipe = Pipe()
        p.executableURL = resources.appendingPathComponent("host/coremidi-bridge")
        p.arguments = ["--list-ids"]
        p.standardOutput = pipe
        p.standardError = FileHandle.standardError
        // Bound discovery even if CoreMIDI or its helper stops responding.
        try p.run()
        let timeout = DispatchWorkItem { if p.isRunning { p.terminate() } }
        DispatchQueue.global(qos: .utility).asyncAfter(deadline: .now() + 5, execute: timeout)
        let data = pipe.fileHandleForReading.readDataToEndOfFile()
        p.waitUntilExit()
        timeout.cancel()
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
            return Endpoint(id: id, name: name.isEmpty ? "Unnamed MIDI endpoint" : name, output: parts[0] == "OUT")
        }
    }
    @objc private func changeMIDI() {
        configureMIDI(editing: true)
    }
    private func configureMIDI(editing: Bool = false) {
        trace("Entering MIDI setup")
        if !editing {
            midiConfirmed = false
            window.orderOut(nil)
        }
        while true {
            var devices: [Endpoint] = []
            var errorText: String?
            trace("Discovering MIDI endpoints")
            do { devices = try endpoints(); trace("Discovered \(devices.count) MIDI endpoints") } catch { errorText = error.localizedDescription; trace("MIDI discovery failed: \(error.localizedDescription)") }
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
                    for ep in list {
                        // Titles may repeat; selection is indexed against the actual endpoint list.
                        let item = NSMenuItem(title: ep.name, action: nil, keyEquivalent: "")
                        item.representedObject = NSNumber(value: ep.id)
                        popup.menu?.addItem(item)
                    }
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
            if projects.wasUnclean { alert.informativeText += "\nPrevious session ended unexpectedly. Existing workspace data and backups are preserved." }
            alert.accessoryView = view
            alert.addButton(withTitle: editing ? "Apply" : "Start MCL")
            alert.addButton(withTitle: "Refresh Devices")
            alert.addButton(withTitle: editing || hasSavedMIDI() ? "Cancel" : "Quit")
            alert.buttons[0].isEnabled = !inputs.isEmpty && !outputs.isEmpty
            trace("Showing MIDI modal")
            NSApp.activate(ignoringOtherApps: true)
            let result = alert.runModal()
            trace("MIDI modal returned \(result.rawValue)")
            if result == .alertThirdButtonReturn {
                if editing { return }
                if hasSavedMIDI() { midiConfirmed = true; DispatchQueue.main.async { [weak self] in self?.start() } }
                else { NSApp.terminate(nil) }
                return
            }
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
                if editing {
                    let changed = (0..<3).contains { port in
                        ["input", "output"].contains { key in
                            let oldID = port < previous.count ? previous[port][key] as? Int : nil
                            return oldID != (ports[port][key] as? Int)
                        }
                    }
                    guard changed else { return }
                    if host?.isRunning == true {
                        let confirm = NSAlert()
                        confirm.messageText = "Restart MCL to apply MIDI changes?"
                        confirm.informativeText = "Stop playback and save your project before restarting."
                        confirm.addButton(withTitle: "Apply and Restart")
                        confirm.addButton(withTitle: "Cancel")
                        guard confirm.runModal() == .alertFirstButtonReturn else { return }
                        guard stop() else { return }
                    }
                }
                try FileManager.default.createDirectory(at: prefsURL.deletingLastPathComponent(), withIntermediateDirectories: true)
                try JSONSerialization.data(withJSONObject: prefs).write(to: prefsURL, options: .atomic)
                midiConfirmed = true
                trace("MIDI selection confirmed")
                // Let AppKit unwind the modal session before ordering the main window.
                DispatchQueue.main.async { [weak self] in self?.start() }
                return
            } catch {
                let warning = NSAlert(); warning.messageText = "Could not save MIDI preferences"; warning.informativeText = error.localizedDescription; warning.runModal()
                if editing && host == nil && hasSavedMIDI() { midiConfirmed = true; DispatchQueue.main.async { [weak self] in self?.start() }; return }
            }
        }
    }
    private func start() {
        guard midiConfirmed else { configureMIDI(); return }
        generation += 1
        let current = generation
        pending = Data()
        lastError = ""
        origin = nil
        trace("Starting engine and revealing window")
        if web == nil {
            web = WKWebView(frame: window.contentView?.bounds ?? .zero)
            web.navigationDelegate = self
            // Keep content below the transparent title bar, not underneath its controls.
            let container = NSView(frame: window.contentView?.bounds ?? .zero)
            window.contentView = container
            web.translatesAutoresizingMaskIntoConstraints = false
            container.addSubview(web)
            NSLayoutConstraint.activate([
                web.topAnchor.constraint(equalTo: container.safeAreaLayoutGuide.topAnchor),
                web.bottomAnchor.constraint(equalTo: container.bottomAnchor),
                web.leadingAnchor.constraint(equalTo: container.leadingAnchor),
                web.trailingAnchor.constraint(equalTo: container.trailingAnchor)
            ])
        }
        web.loadHTMLString("<body style='background:#24272b;color:#ddd;font:16px system-ui;padding:24px'>Starting MCL…</body>", baseURL: nil)
        window.makeKeyAndOrderFront(nil)
        window.orderFrontRegardless()
        NSApp.activate(ignoringOtherApps: true)
        trace("Main window visible: \(window.isVisible)")
        let p = Process()
        let out = Pipe(), err = Pipe()
        p.executableURL = resources.appendingPathComponent("node")
        do { try projects.markRunning() } catch { showError(error.localizedDescription); return }
        window.title = "MCL — " + projects.current.lastPathComponent
        p.arguments = [resources.appendingPathComponent("host/server.mjs").path,
                       resources.appendingPathComponent("mcl.wasm").path, projects.current.path]
        p.currentDirectoryURL = resources
        var env = ProcessInfo.processInfo.environment
        env["MCL_COREMIDI"] = "auto"
        env["MCL_MIDI_PREFS"] = prefsURL.path
        env["MCL_ENCDR"] = controllerEnabled ? "1" : "0"
        p.environment = env
        p.standardOutput = out
        p.standardError = err
        p.standardInput = FileHandle.nullDevice
        host = p
        hostLaunched = false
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
        do { try p.run(); hostLaunched = true; trace("Engine PID \(p.processIdentifier)") } catch { showError("Could not launch engine: \(error)"); return }
        DispatchQueue.main.asyncAfter(deadline: .now() + 15) { [weak self] in
            guard let self = self, self.generation == current, self.origin == nil else { return }
            self.showError("MCL engine did not announce its local interface.\n" + self.lastError)
        }
    }
    func webView(_ webView: WKWebView, didFailProvisionalNavigation navigation: WKNavigation!, withError error: Error) {
        guard midiConfirmed, origin != nil, (error as NSError).code != NSURLErrorCancelled else { return }
        showError("Could not load MCL interface: \(error.localizedDescription)")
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
                trace("Local interface ready: \(url)")
                web.load(URLRequest(url: url))
            }
        }
        if pending.count > 65536 { pending.removeAll() }
    }
    private func showError(_ message: String) {
        trace(message)
        if !window.isVisible {
            let alert = NSAlert()
            alert.messageText = "MCL could not start"
            alert.informativeText = message
            alert.addButton(withTitle: "Retry MIDI setup")
            alert.addButton(withTitle: "Quit")
            if alert.runModal() == .alertFirstButtonReturn {
                guard stop() else { return }
                configureMIDI()
            } else { NSApp.terminate(nil) }
            return
        }
        let escaped = message.replacingOccurrences(of: "&", with: "&amp;").replacingOccurrences(of: "<", with: "&lt;").replacingOccurrences(of: ">", with: "&gt;")
        web.loadHTMLString("<h2>MCL could not start</h2><pre>\(escaped)</pre><p>Use MIDI → Configure Ports to change devices, or MCL → Restart MCL Engine to retry.</p>", baseURL: nil)
    }
    func webView(_ webView: WKWebView, didFinish navigation: WKNavigation!) {
        guard midiConfirmed, let url = webView.url, let origin = origin,
              url.scheme == origin.scheme, url.host == origin.host,
              url.port == origin.port else { return }
        window.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
    }
    func webView(_ webView: WKWebView, decidePolicyFor action: WKNavigationAction, decisionHandler: @escaping (WKNavigationActionPolicy) -> Void) {
        guard let url = action.request.url else { decisionHandler(.cancel); return }
        if url.scheme == "about" || (url.scheme == "http" && url.host == origin?.host && url.port == origin?.port) {
            decisionHandler(.allow)
        } else { decisionHandler(.cancel) }
    }
    @discardableResult private func stop() -> Bool {
        generation += 1
        // Keep draining pipes during shutdown; disabling readers first can block the child.
        if hostLaunched, let p = host, p.isRunning {
            p.interrupt()
            let deadline = Date().addingTimeInterval(5)
            while p.isRunning && Date() < deadline { Thread.sleep(forTimeInterval: 0.02) }
            if p.isRunning {
                trace("Engine shutdown timed out; terminating")
                p.terminate()
                let limit = Date().addingTimeInterval(2)
                while p.isRunning && Date() < limit { Thread.sleep(forTimeInterval: 0.02) }
            }
            if p.isRunning {
                Darwin.kill(p.processIdentifier, SIGKILL)
                let limit = Date().addingTimeInterval(2)
                while p.isRunning && Date() < limit { Thread.sleep(forTimeInterval: 0.02) }
            }
            if p.isRunning { trace("Engine still running; refusing workspace operation"); return false }
        }
        stdout?.fileHandleForReading.readabilityHandler = nil
        stderr?.fileHandleForReading.readabilityHandler = nil
        if hostLaunched, let p = host, p.isRunning == false, p.terminationReason == .exit, p.terminationStatus == 0 {
            do { try projects.snapshot(); try projects.markClean() } catch { NSLog("Workspace backup failed: %@", error.localizedDescription) }
        }
        host = nil
        hostLaunched = false
        stdout = nil
        stderr = nil
        return true
    }
    // Closing a startup NSAlert must never terminate the application.
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { false }
    func windowWillClose(_ notification: Notification) {
        if let closed = notification.object as? NSWindow, closed === window { NSApp.terminate(nil) }
    }
    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        if midiConfirmed { window.makeKeyAndOrderFront(nil); window.orderFrontRegardless() }
        return true
    }
    func applicationWillTerminate(_ notification: Notification) { quitting = true; stop() }
}
let app = NSApplication.shared
let delegate = App()
app.delegate = delegate
app.run()
