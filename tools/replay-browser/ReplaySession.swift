import AppKit

struct ReplayPoint: Decodable { let x, y: Int; let slot: Int? }
struct ReplayPlayer: Decodable {
    let slot: Int
    let name, race: String
    let color: Int
    let rgb: Int?
    var team: Int? = nil
    var displayColor: NSColor {
        guard let rgb else { return playerColor(color) }
        return NSColor(srgbRed: CGFloat(rgb >> 16 & 255) / 255, green: CGFloat(rgb >> 8 & 255) / 255,
                       blue: CGFloat(rgb & 255) / 255, alpha: 1)
    }
}
struct ReplayInfo: Decodable {
    let map: String
    let width, height, lastFrame: Int
    let players: [ReplayPlayer]
    let starts: [ReplayPoint]
    var unitNames: [String]? = nil
    var wireframes: Data? = nil
}
struct UnitRecord: Decodable {
    let id, type, owner, x, y, left, top, right, bottom: Int
    let name: String
    let hp, maxHP, shields, maxShields, order: Int
    let completed: Bool
    let isBuilding, isResource: Bool
    let energy, maxEnergy: Int?
    let resourcesRemaining, armor, groundDamage, airDamage: Int?
    let kills: Int
    let orderName: String?
    let remainingBuildFrames: Int?
    let occupants: [String]?
    var bounds: CGRect {
        CGRect(x: left, y: top, width: max(1, right - left + 1), height: max(1, bottom - top + 1))
    }
    var point: CGPoint { CGPoint(x: x, y: y) }
}
struct EconomyRecord: Decodable {
    let slot, minerals, gas, supplyUsed, supplyCap: Int
    let mineralsPerMinute, gasPerMinute, incomeWindowFrames: Int
    let production: [ObserverProduction]
    let currentStats: ReplayCurrentStats?
}
struct RenderedView: Decodable {
    let frame, x, y, width, height: Int
    let pixelWidth, pixelHeight: Int?
    let rgba: String
    let units: [UnitRecord]
    let players: [EconomyRecord]
    let overviewRGBA: String?
    let overviewWidth, overviewHeight: Int?
    let visionOwner: Int
    let recordedSelections: [String: [Int]]
    var bounds: CGRect { CGRect(x: x, y: y, width: width, height: height) }
}
struct ViewRequest: Equatable {
    let frame, x, y, width, height: Int
    var visionOwner: Int = -1
    var sampleStep: Int = 1
}

struct ReplayFailure: LocalizedError {
    let message: String
    var errorDescription: String? { message }
    init(_ message: String) { self.message = message }
}

func gameTime(_ frame: Int, precise: Bool = false) -> String {
    let ms = frame * 42
    return String(format: precise ? "%d:%02d.%03d" : "%d:%02d", ms / 60_000, ms / 1_000 % 60, ms % 1_000)
}

private struct ResponseHeader: Decodable { let ok: Bool; let event, error: String? }

// IO and image decoding share a serial queue. Pixel memory is copied before the
// engine can overwrite its output on the next view request.
final class ReplaySession {
    private let queue = DispatchQueue(label: "app.broodwar.replayviewer.engine", qos: .userInitiated)
    private let process = Process()
    private let input = Pipe()
    private let output = Pipe()
    private var log: FileHandle?
    private var buffer = Data()
    private var lastOverview: String?
    private let workspace = FileManager.default.temporaryDirectory
        .appendingPathComponent("ReplayBrowser-" + UUID().uuidString, isDirectory: true)
    private let resources: URL
    let installation: URL
    init(resources: URL, installation: URL) {
        self.resources = resources
        self.installation = installation
    }

    func start(_ url: URL, loadWireframes: Bool = false, completion: @escaping (Result<ReplayInfo, Error>) -> Void) {
        queue.async { [self] in
            let result: Result<ReplayInfo, Error> = Result {
                try FileManager.default.createDirectory(at: workspace, withIntermediateDirectories: false,
                                                        attributes: [.posixPermissions: 0o700])
                let logURL = workspace.appendingPathComponent("engine.log")
                FileManager.default.createFile(atPath: logURL.path, contents: nil)
                log = try FileHandle(forWritingTo: logURL)
                let bin = resources.appendingPathComponent("bin")
                process.executableURL = bin.appendingPathComponent("screpsections")
                process.arguments = ["--browse-replay", url.path, "--renderer", bin.appendingPathComponent("openbw_render_frame").path,
                                     "--assets", installation.path, "--work-dir", workspace.path]
                process.standardInput = input
                process.standardOutput = output
                process.standardError = log
                // A renderer that rejects a malformed replay can close stdin between
                // isRunning and a write. Return EPIPE without terminating the UI.
                _ = fcntl(input.fileHandleForWriting.fileDescriptor, F_SETNOSIGPIPE, 1)
                try process.run()
                // Only the child's writer must stay open, so a startup failure gives EOF.
                try? output.fileHandleForWriting.close()
                try? input.fileHandleForReading.close()
                var info = try receive(ReplayInfo.self, event: "ready")
                if loadWireframes {
                    try input.fileHandleForWriting.write(contentsOf: Data("wireframes\n".utf8))
                    _ = try receive(ResponseHeader.self, event: "wireframes")
                    let path = workspace.appendingPathComponent("wireframes.grp")
                    defer { try? FileManager.default.removeItem(at: path) }
                    info.wireframes = try Data(contentsOf: path)
                }
                return info
            }
            DispatchQueue.main.async { completion(result) }
        }
    }

    private func receive<T: Decodable>(_ type: T.Type, event: String) throws -> T {
        while buffer.firstIndex(of: 10) == nil {
            let data = output.fileHandleForReading.availableData
            guard !data.isEmpty else {
                let logURL = workspace.appendingPathComponent("engine.log")
                let text = (try? String(contentsOf: logURL, encoding: .utf8)) ?? ""
                let detail = text.split(whereSeparator: \.isNewline).suffix(3).joined(separator: "\n")
                throw ReplayFailure(detail.isEmpty ? "The replay engine stopped before it returned a frame." : detail)
            }
            buffer.append(data)
            guard buffer.count < 16 * 1024 * 1024 else { throw ReplayFailure("The replay engine returned an oversized reply.") }
        }
        let eol = buffer.firstIndex(of: 10)!
        let data = Data(buffer[..<eol])
        buffer.removeSubrange(...eol)
        let decoder = JSONDecoder()
        let header = try decoder.decode(ResponseHeader.self, from: data)
        guard header.ok else { throw ReplayFailure(header.error ?? "The replay engine could not open this view.") }
        guard header.event == event else { throw ReplayFailure("The replay engine returned an unexpected reply.") }
        return try decoder.decode(type, from: data)
    }

    private func image(_ path: String, width: Int, height: Int) throws -> CGImage {
        guard width > 0, height > 0, width <= 4096, height <= 4096 else { throw ReplayFailure("Invalid image size.") }
        let bytes = try Data(contentsOf: URL(fileURLWithPath: path), options: [.uncached])
        guard bytes.count == width * height * 4, let provider = CGDataProvider(data: bytes as CFData),
              let bitmap = CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32,
                                   bytesPerRow: width * 4, space: CGColorSpaceCreateDeviceRGB(),
                                   bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipLast.rawValue),
                                   provider: provider, decode: nil, shouldInterpolate: false, intent: .defaultIntent)
        else { throw ReplayFailure("The rendered frame was incomplete.") }
        return bitmap
    }

    func view(_ request: ViewRequest, completion: @escaping (Result<(RenderedView, CGImage, CGImage?), Error>) -> Void) {
        queue.async { [self] in
            let result = Result { () throws -> (RenderedView, CGImage, CGImage?) in
                let command = "view \(request.frame) \(request.x) \(request.y) \(request.width) \(request.height) \(request.visionOwner) \(request.sampleStep)\n"
                try input.fileHandleForWriting.write(contentsOf: Data(command.utf8))
                let view = try receive(RenderedView.self, event: "view")
                guard view.frame == request.frame, view.visionOwner == request.visionOwner, view.x == request.x, view.y == request.y,
                      view.width == request.width, view.height == request.height else {
                    throw ReplayFailure("The replay engine returned a different frame or camera position.")
                }
                let bitmap = try image(view.rgba, width: view.pixelWidth ?? view.width, height: view.pixelHeight ?? view.height)
                var overview: CGImage?
                let overviewKey = view.visionOwner < 0 ? "observer" : "\(view.visionOwner)/\(view.frame)"
                if lastOverview != overviewKey, let path = view.overviewRGBA, let w = view.overviewWidth, let h = view.overviewHeight {
                    overview = try image(path, width: w, height: h)
                    lastOverview = overviewKey
                }
                return (view, bitmap, overview)
            }
            DispatchQueue.main.async { completion(result) }
        }
    }

    func timeline(completion: @escaping (Result<ReplayHistory, Error>) -> Void) {
        queue.async { [self] in
            let result = Result { () throws -> ReplayHistory in
                try input.fileHandleForWriting.write(contentsOf: Data("timeline\n".utf8))
                return try receive(ReplayHistory.self, event: "timeline")
            }
            DispatchQueue.main.async { completion(result) }
        }
    }

    func stop(immediately: Bool = false, completion: (() -> Void)? = nil) {
        // An index worker may be simulating the rest of a long replay while the user closes it.
        if immediately && process.isRunning { process.terminate() }
        queue.async { [self] in
            if process.isRunning {
                try? input.fileHandleForWriting.write(contentsOf: Data("quit\n".utf8))
            }
            try? input.fileHandleForWriting.close()
            if process.processIdentifier > 0 { process.waitUntilExit() }
            try? output.fileHandleForReading.close()
            try? log?.close()
            try? FileManager.default.removeItem(at: workspace)
            if let completion { DispatchQueue.main.async { completion() } }
        }
    }
}
