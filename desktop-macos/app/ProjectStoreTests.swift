import Foundation

@main struct ProjectStoreTests {
    static func require(_ value: Bool, _ message: String) throws {
        if !value { throw NSError(domain: "ProjectStoreTests", code: 1, userInfo: [NSLocalizedDescriptionKey: message]) }
    }
    static func main() throws {
        let fm = FileManager.default
        let temp = fm.temporaryDirectory.appendingPathComponent("mcl-tests-" + UUID().uuidString)
        defer { try? fm.removeItem(at: temp) }
        let base = temp.appendingPathComponent("app")
        let store = ProjectStore(base: base)
        try store.prepare()
        let original = store.current
        let bytes = Data((0..<256).map { UInt8($0) })
        try bytes.write(to: original.appendingPathComponent("fixture.bin"))
        try store.markRunning()
        let reopened = ProjectStore(base: base)
        try reopened.prepare()
        try require(reopened.wasUnclean, "Missing unclean session detection")
        try reopened.markClean()
        try require(!reopened.wasUnclean, "Recovery warning not cleared")
        try store.snapshot()
        let backups = try fm.contentsOfDirectory(at: store.backups, includingPropertiesForKeys: nil)
        try require(backups.count == 1, "Missing backup")
        let saved = try Data(contentsOf: backups[0].appendingPathComponent("fixture.bin"))
        try require(saved == bytes, "Backup modified firmware data")
        try store.restoreCopy(backups[0])
        try require(store.current != original, "Restore overwrote original")
        let restored = try Data(contentsOf: store.current.appendingPathComponent("fixture.bin"))
        try require(restored == bytes, "Restore modified firmware data")
        let again = ProjectStore(base: base)
        try again.prepare()
        try require(again.current == store.current, "Workspace selection not persisted")
        let exported = temp.appendingPathComponent("export")
        try store.exportCopy(exported)
        let copy = try Data(contentsOf: exported.appendingPathComponent("fixture.bin"))
        try require(copy == bytes, "Export modified data")
        try store.create("Test")
        try require(store.current.lastPathComponent == "Test", "Create failed")
        try fm.createSymbolicLink(at: store.current.appendingPathComponent("unsafe"), withDestinationURL: original)
        var rejected = false
        do { try store.snapshot() } catch { rejected = true }
        try require(rejected, "Unsafe symbolic link was accepted")
        print("PASS: workspace lifecycle, recovery, copy fidelity and unsafe path rejection")
    }
}
