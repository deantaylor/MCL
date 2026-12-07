import Foundation

// A workspace is a complete firmware storage root, not a single MCL pattern/project.
final class ProjectStore {
    let base: URL
    private let fm = FileManager.default
    private var library: URL { base.appendingPathComponent("workspaces", isDirectory: true) }
    var backups: URL { base.appendingPathComponent("backups", isDirectory: true) }
    private var legacy: URL { base.appendingPathComponent("data", isDirectory: true) }
    private var selection: URL { base.appendingPathComponent("workspace-selection.txt") }
    private var marker: URL { base.appendingPathComponent("session-running") }
    private(set) var wasUnclean = false
    private(set) lazy var current = legacy
    init(base: URL) { self.base = base }
    private func error(_ message: String) -> NSError {
        NSError(domain: "MCL Workspace", code: 1, userInfo: [NSLocalizedDescriptionKey: message])
    }
    func prepare() throws {
        for dir in [base, library, backups, legacy] {
            try fm.createDirectory(at: dir, withIntermediateDirectories: true)
            let values = try dir.resourceValues(forKeys: [.isDirectoryKey, .isSymbolicLinkKey])
            guard values.isDirectory == true, values.isSymbolicLink != true else { throw error("Workspace location must be a real directory: " + dir.path) }
        }
        wasUnclean = fm.fileExists(atPath: marker.path)
        if let name = try? String(contentsOf: selection, encoding: .utf8),
           let match = available().first(where: { $0.lastPathComponent == name }) { current = match }
    }
    func markRunning() throws { try Data(current.path.utf8).write(to: marker, options: .atomic) }
    func markClean() throws { if fm.fileExists(atPath: marker.path) { try fm.removeItem(at: marker) }; wasUnclean = false }
    func available() -> [URL] {
        let items = (try? fm.contentsOfDirectory(at: library, includingPropertiesForKeys: [.isDirectoryKey,.isSymbolicLinkKey], options: [.skipsHiddenFiles])) ?? []
        return [legacy] + items.filter {
            guard let v = try? $0.resourceValues(forKeys: [.isDirectoryKey,.isSymbolicLinkKey]) else { return false }
            return v.isDirectory == true && v.isSymbolicLink != true
        }.sorted { $0.lastPathComponent.localizedStandardCompare($1.lastPathComponent) == .orderedAscending }
    }
    func select(_ url: URL) throws {
        guard let match = available().first(where: { $0.standardizedFileURL == url.standardizedFileURL }) else { throw error("Workspace is not in the library.") }
        try Data(match.lastPathComponent.utf8).write(to: selection, options: .atomic)
        current = match
    }
    private func checkedName(_ raw: String) throws -> String {
        let name = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !name.isEmpty, name.count <= 80, !name.hasPrefix("."), name.lowercased() != "data",
              !name.contains("/"), !name.contains(":"), name.rangeOfCharacter(from: .controlCharacters) == nil else { throw error("Use a nonempty workspace name without slashes, colons or control characters.") }
        return name
    }
    func create(_ raw: String) throws {
        let url = library.appendingPathComponent(try checkedName(raw), isDirectory: true)
        guard !fm.fileExists(atPath: url.path) else { throw error("Workspace already exists.") }
        try fm.createDirectory(at: url, withIntermediateDirectories: false)
        try select(url)
    }
    private func validateTree(_ source: URL) throws {
        let keys: Set<URLResourceKey> = [.isDirectoryKey,.isRegularFileKey,.isSymbolicLinkKey]
        let top = try source.resourceValues(forKeys: keys)
        guard top.isDirectory == true, top.isSymbolicLink != true else { throw error("Choose a real directory, not a symbolic link.") }
        var walkError: Error?
        guard let walker = fm.enumerator(at: source, includingPropertiesForKeys: Array(keys), errorHandler: { _, e in walkError = e; return false }) else { throw error("Unable to read workspace.") }
        for case let file as URL in walker {
            let v = try file.resourceValues(forKeys: keys)
            guard v.isSymbolicLink != true, v.isDirectory == true || v.isRegularFile == true else { throw error("Workspace contains a symbolic link or unsupported file: " + file.lastPathComponent) }
        }
        if let e = walkError { throw e }
    }
    private func copy(_ source: URL, to target: URL) throws {
        let src = source.resolvingSymlinksInPath().standardizedFileURL.path
        let dst = target.deletingLastPathComponent().resolvingSymlinksInPath().appendingPathComponent(target.lastPathComponent).standardizedFileURL.path
        guard src != dst, !dst.hasPrefix(src + "/"), !fm.fileExists(atPath: dst) else { throw error("Choose a new destination outside the source folder.") }
        try validateTree(source)
        let temp = target.deletingLastPathComponent().appendingPathComponent(".mcl-copy-" + UUID().uuidString)
        defer { try? fm.removeItem(at: temp) }
        try fm.copyItem(at: source, to: temp)
        try fm.moveItem(at: temp, to: target)
    }
    private func uniqueName(_ raw: String) -> String {
        let safe = String(raw.filter { $0.isLetter || $0.isNumber || $0 == "-" || $0 == "_" }.prefix(45))
        return (safe.isEmpty ? "Workspace" : safe) + "-" + String(UUID().uuidString.prefix(8))
    }
    func importCopy(_ source: URL) throws {
        let target = library.appendingPathComponent(uniqueName(source.lastPathComponent), isDirectory: true)
        try copy(source, to: target)
        try select(target)
    }
    func restoreCopy(_ source: URL) throws {
        guard source.deletingLastPathComponent().standardizedFileURL == backups.standardizedFileURL else { throw error("Select a backup directly inside the backups folder.") }
        try importCopy(source)
    }
    func exportCopy(_ target: URL) throws { try copy(current, to: target) }
    func snapshot() throws {
        let stamp = ISO8601DateFormatter().string(from: Date()).replacingOccurrences(of: ":", with: "-")
        let name = current.lastPathComponent + "-" + stamp + "-" + String(UUID().uuidString.prefix(8))
        try copy(current, to: backups.appendingPathComponent(name, isDirectory: true))
    }
}
