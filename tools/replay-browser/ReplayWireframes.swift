import AppKit

/// Classic unit wireframes indexed by the unit type stored in the replay.
final class ReplayWireframes {
    private let bytes: [UInt8]
    private var cache = [Int: NSImage]()

    init(data: Data) { bytes = Array(data) }

    private func word(_ offset: Int) -> Int {
        Int(bytes[offset]) | Int(bytes[offset + 1]) << 8
    }

    func image(for unit: UnitRecord) -> NSImage? {
        let condition = unit.hp * 3 < unit.maxHP ? 2 : unit.hp * 3 < 2 * unit.maxHP ? 1 : 0
        let key = unit.type * 3 + condition
        if let image = cache[key] { return image }
        let header = 6 + unit.type * 8
        guard bytes.count >= 6, unit.type >= 0, unit.type < word(0), header + 8 <= bytes.count else { return nil }
        let width = word(2), height = word(4)
        let left = Int(bytes[header]), top = Int(bytes[header + 1])
        let w = Int(bytes[header + 2]), h = Int(bytes[header + 3])
        let base = word(header + 4) | word(header + 6) << 16
        guard (1...256).contains(width), (1...256).contains(height), left + w <= width,
              top + h <= height, base + h * 2 <= bytes.count else { return nil }
        var rgba = [UInt8](repeating: 0, count: width * height * 4)
        let tint = [(81, 232, 125), (251, 193, 65), (249, 95, 77)][condition]
        for row in 0..<h {
            var cursor = base + word(base + row * 2)
            var x = 0
            while x < w {
                guard cursor < bytes.count else { return nil }
                let code = Int(bytes[cursor])
                cursor += 1
                let skip = code >= 128, repeated = !skip && code >= 64
                let count = skip ? code - 128 : repeated ? code - 64 : code
                guard count > 0, x + count <= w else { return nil }
                if !skip {
                    let readCount = repeated ? 1 : count
                    guard cursor + readCount <= bytes.count else { return nil }
                    for i in 0..<count {
                        let index = Int(bytes[cursor + (repeated ? 0 : i)])
                        let shade = index >= 208 ? [150, 185, 220, 255][index % 4] : 65 + (index % 2) * 40
                        let at = ((top + row) * width + left + x + i) * 4
                        rgba[at] = UInt8(tint.0 * shade / 255)
                        rgba[at + 1] = UInt8(tint.1 * shade / 255)
                        rgba[at + 2] = UInt8(tint.2 * shade / 255)
                        rgba[at + 3] = 255
                    }
                    cursor += readCount
                }
                x += count
            }
        }
        guard let provider = CGDataProvider(data: Data(rgba) as CFData),
              let graphic = CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32,
                                    bytesPerRow: width * 4, space: CGColorSpaceCreateDeviceRGB(),
                                    bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.last.rawValue),
                                    provider: provider, decode: nil, shouldInterpolate: false, intent: .defaultIntent)
        else { return nil }
        let result = NSImage(cgImage: graphic, size: NSSize(width: width, height: height))
        cache[key] = result
        return result
    }
}
