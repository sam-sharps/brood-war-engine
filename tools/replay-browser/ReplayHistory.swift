import Foundation

// Both streams are ordered by completed frame. A peak is emitted only when the
// player exceeds their previous high, including jumps such as two Zerglings hatching.
struct ReplayPeak: Decodable {
    let frame, count: Int
    init(from decoder: Decoder) throws {
        var fields = try decoder.unkeyedContainer()
        frame = try fields.decode(Int.self)
        count = try fields.decode(Int.self)
    }
}

struct ReplayLossTotal: Decodable {
    let frame, count, mineralHalves, gasHalves: Int
    init(from decoder: Decoder) throws {
        var fields = try decoder.unkeyedContainer()
        frame = try fields.decode(Int.self)
        count = try fields.decode(Int.self)
        mineralHalves = try fields.decode(Int.self)
        gasHalves = try fields.decode(Int.self)
    }
}

struct ReplayUnitHistory: Decodable {
    let type: Int
    let name: String
    let canAttack: Bool
    let peaks: [ReplayPeak]
    let losses: [ReplayLossTotal]

    func lossTotal(at frame: Int) -> ReplayLossTotal? {
        var lo = 0, hi = losses.count
        while lo < hi {
            let mid = lo + (hi - lo) / 2
            if losses[mid].frame <= frame { lo = mid + 1 } else { hi = mid }
        }
        return lo == 0 ? nil : losses[lo - 1]
    }
}

struct ReplayPlayerHistory: Decodable {
    let slot: Int
    let supply: [ReplayPeak]
    let units: [ReplayUnitHistory]
}

struct ReplayHistory: Decodable {
    let lastFrame: Int
    let players: [ReplayPlayerHistory]
}

enum MilestoneSubject: Hashable, Codable {
    case supply, firstAttacker, unit(Int)
}

enum MilestoneMatchup: String, Codable, CaseIterable {
    case any = "Any matchup", terran = "Against Terran", noTerran = "Without a Terran opponent"
}

struct MilestoneRule: Codable, Equatable {
    var subject: MilestoneSubject
    var count: Int
    var matchup: MilestoneMatchup = .any
    var enabled = true

    static let defaults: [Self] = [
        Self(subject: .supply, count: 200), Self(subject: .firstAttacker, count: 1),
        Self(subject: .unit(0), count: 1), Self(subject: .unit(5), count: 1), Self(subject: .unit(5), count: 3),
        Self(subject: .unit(37), count: 1), Self(subject: .unit(43), count: 7, matchup: .terran),
        Self(subject: .unit(43), count: 5, matchup: .noTerran), Self(subject: .unit(43), count: 9),
        Self(subject: .unit(103), count: 1), Self(subject: .unit(46), count: 1), Self(subject: .unit(66), count: 1)
    ]

    func title(unitName: (Int) -> String) -> String {
        switch subject {
        case .supply: return "\(count) supply"
        case .firstAttacker: return "First attacking unit"
        case let .unit(type): return count == 1 ? "First \(unitName(type))" : "\(count) × \(unitName(type))"
        }
    }
}

struct TimelineMark: Hashable {
    let frame, slot: Int
    let title: String
}

final class ReplayMilestones {
    static let preference = "ReplayBrowserMilestoneRules.v1"
    private(set) var info: ReplayInfo?
    private(set) var history: ReplayHistory?
    private(set) var marks = [TimelineMark]()
    private(set) var rules: [MilestoneRule]
    private let defaults: UserDefaults

    init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
        if let data = defaults.data(forKey: Self.preference),
           let saved = try? JSONDecoder().decode([MilestoneRule].self, from: data) {
            rules = saved.filter { $0.count > 0 }
        } else { rules = MilestoneRule.defaults }
    }

    func load(_ info: ReplayInfo?, history: ReplayHistory? = nil) {
        self.info = info
        self.history = history
        rebuild()
    }

    func save(_ rules: [MilestoneRule]) {
        self.rules = rules
        if let data = try? JSONEncoder().encode(rules) { defaults.set(data, forKey: Self.preference) }
        rebuild()
    }

    // Offer ladder units even in games where none finished. Also include any
    // additional owned type (e.g. a production building) found in this replay.
    var unitChoices: [Int] {
        let normal = [0,1,2,3,5,7,8,9,11,12,13,14,32,34,58,35,37,38,39,40,41,42,43,44,45,46,47,50,62,103,
                      60,61,63,64,65,66,67,68,69,70,71,72,73,83,84,85]
        let observed = history?.players.flatMap { $0.units.map(\.type) } ?? []
        return Set(normal + observed).sorted { unitName($0).localizedCaseInsensitiveCompare(unitName($1)) == .orderedAscending }
    }

    func unitName(_ id: Int) -> String {
        if id == 5 { return "Siege Tank" }
        if let names = info?.unitNames, names.indices.contains(id) { return names[id] }
        return history?.players.lazy.compactMap { $0.units.first { $0.type == id }?.name }.first ?? "Unit \(id)"
    }

    private func rebuild() {
        marks.removeAll()
        guard let info, let history else { return }
        for player in info.players {
            guard let record = history.players.first(where: { $0.slot == player.slot }) else { continue }
            let versusTerran = info.players.contains { other in
                let opponents = info.players.count == 2 || player.team == nil || player.team == 0 || other.team != player.team
                return other.slot != player.slot && opponents && other.race.lowercased() == "terran"
            }
            for rule in rules where rule.enabled {
                if (rule.matchup == .terran && !versusTerran) || (rule.matchup == .noTerran && versusTerran) { continue }
                var title = rule.title(unitName: unitName)
                var frame: Int?
                switch rule.subject {
                case .supply: frame = record.supply.first { $0.count >= rule.count }?.frame
                case let .unit(type):
                    frame = record.units.first { $0.type == type }?.peaks.first { $0.count >= rule.count }?.frame
                case .firstAttacker:
                    let arrivals = record.units.compactMap { unit -> (String, Int)? in
                        guard unit.canAttack, let first = unit.peaks.first(where: { $0.count > 0 }) else { return nil }
                        return (unit.name, first.frame)
                    }
                    frame = arrivals.map { $0.1 }.min()
                    if let frame { title += " · " + arrivals.filter { $0.1 == frame }.map { $0.0 }.sorted().joined(separator: ", ") }
                }
                if let frame { marks.append(TimelineMark(frame: frame, slot: player.slot, title: title)) }
            }
        }
        marks = Set(marks).sorted { ($0.frame, $0.slot, $0.title) < ($1.frame, $1.slot, $1.title) }
    }
}

struct ReplayLossBreakdown {
    let player: ReplayPlayer
    let items: [(String, Int)]
    let minerals, gas: Int  // half resources, for paired eggs
    var count: Int { items.reduce(0) { $0 + $1.1 } }

    init(player: ReplayPlayer, history: ReplayPlayerHistory, after marker: Int, through frame: Int) {
        self.player = player
        var items = [(String, Int)](), minerals = 0, gas = 0
        if frame > marker {
            for unit in history.units {
                guard let end = unit.lossTotal(at: frame) else { continue }
                let start = unit.lossTotal(at: marker)
                let n = end.count - (start?.count ?? 0)
                if n > 0 {
                    items.append((unit.name, n))
                    minerals += end.mineralHalves - (start?.mineralHalves ?? 0)
                    gas += end.gasHalves - (start?.gasHalves ?? 0)
                }
            }
        }
        self.items = items.sorted { $0.1 != $1.1 ? $0.1 > $1.1 : $0.0 < $1.0 }
        self.minerals = minerals
        self.gas = gas
    }

    static func amount(_ halves: Int) -> String { halves % 2 == 0 ? String(halves / 2) : "\(halves / 2).5" }
    var description: String {
        guard !items.isEmpty else { return "No losses" }
        let names = items.map { "\($0.1) × \($0.0)" }.joined(separator: ", ")
        return "\(names)  ·  \(Self.amount(minerals)) minerals, \(Self.amount(gas)) gas"
    }
}
