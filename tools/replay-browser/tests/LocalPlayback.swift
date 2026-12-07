import AppKit

// Run with an app bundle, a StarCraft installation, and a local melee replay.
@main
enum LocalPlayback {
    static func require(_ condition: Bool, _ message: String) throws {
        if !condition { throw ReplayFailure(message) }
    }

    static func main() async throws {
        let args = CommandLine.arguments
        guard args.count == 4 else { throw ReplayFailure("Usage: LocalPlayback APP INSTALL REPLAY") }
        let files = FileManager.default
        let app = URL(fileURLWithPath: args[1])
        let replay = URL(fileURLWithPath: args[3])
        guard let installation = StarCraftInstallation.root(containing: URL(fileURLWithPath: args[2])) else {
            throw ReplayFailure("Supply a local StarCraft installation with CASC data.")
        }

        let name = "LocalPlayback-" + UUID().uuidString
        let preferences = UserDefaults(suiteName: name)!
        defer { preferences.removePersistentDomain(forName: name) }
        if let standard = StarCraftInstallation.root(containing: URL(fileURLWithPath: "/Applications/StarCraft")) {
            try require(StarCraftInstallation.current(in: preferences) == standard, "Default StarCraft installation wasn't found")
        }
        let folder = files.temporaryDirectory.appendingPathComponent(name, isDirectory: true)
        try files.createDirectory(at: folder, withIntermediateDirectories: false)
        defer { try? files.removeItem(at: folder) }
        try require(StarCraftInstallation.remember(folder, in: preferences) == nil, "An empty folder was accepted")
        // Exercise an external/custom installation path without copying game data or changing user defaults.
        for child in [".build.info", "Data", "x86_64"] {
            let source = installation.appendingPathComponent(child)
            if files.fileExists(atPath: source.path) {
                try files.createSymbolicLink(at: folder.appendingPathComponent(child), withDestinationURL: source)
            }
        }
        let chosen = StarCraftInstallation.remember(folder, in: preferences)
        guard let active = StarCraftInstallation.current(in: preferences) else { throw ReplayFailure("Lost selected location") }
        try require(active == chosen && active.path == folder.resolvingSymlinksInPath().path,
                    "Playback ignored the saved custom installation")
        let resources = app.appendingPathComponent("Contents/Resources")
        try require(!files.fileExists(atPath: resources.appendingPathComponent("Assets").path), "App contains a game asset bundle")
        let session = ReplaySession(resources: resources, installation: active)
        do {
            let info = try await withCheckedThrowingContinuation { continuation in
                session.start(replay, loadWireframes: true) { continuation.resume(with: $0) }
            }
            guard let bytes = info.wireframes, !bytes.isEmpty else { throw ReplayFailure("No wireframe data") }
            let art = ReplayWireframes(data: bytes)
            let width = min(info.width, 256), height = min(info.height, 192)
            let x = min(max(0, (info.starts.first?.x ?? 0) - width / 2), info.width - width)
            let y = min(max(0, (info.starts.first?.y ?? 0) - height / 2), info.height - height)
            for frame in [0, min(300, info.lastFrame), 0] {
                let request = ViewRequest(frame: frame, x: x, y: y, width: width, height: height)
                let (view, image, _) = try await withCheckedThrowingContinuation { continuation in
                    session.view(request) { continuation.resume(with: $0) }
                }
                try require(view.frame == frame && image.width == width && image.height == height, "Wrong frame or viewport")
                let hasWireframe = view.units.contains { $0.owner < 8 && art.image(for: $0) != nil }
                try require(hasWireframe, "Could not render a player unit's selection wireframe")
            }
            print("Rendered \(info.map) from the selected StarCraft installation, including unit wireframes and a backward seek.")
        } catch {
            await withCheckedContinuation { continuation in session.stop(immediately: true) { continuation.resume() } }
            throw error
        }
        await withCheckedContinuation { continuation in session.stop { continuation.resume() } }
    }
}
