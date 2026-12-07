import Foundation

struct ReplayCurrentStats: Decodable {
    struct Workers: Decodable { let minerals, gas, other: Int }
    struct Army: Decodable { let count, supplyHalf: Int }
    struct UnitCount: Decodable { let type, count: Int; let name: String; let isBuilding: Bool? }
    struct ProductionBuilding: Decodable { let type, producing, idle, underConstruction: Int; let name: String }
    struct Upgrade: Decodable { let id, level: Int; let name: String }
    struct Technology: Decodable { let id: Int; let name: String }
    struct Spell: Decodable { let id, casters, ready, casts, energyCost: Int; let name: String }
    let workers: Workers
    let army: Army
    let unitCounts: [UnitCount]
    let productionBuildings: [ProductionBuilding]
    let larvae: Int
    let upgrades: [Upgrade]
    let technologies: [Technology]
    let spells: [Spell]
}

enum ReplayStatTopic: Int, CaseIterable {
    case workers, army, buildings, technology, spells

    var title: String {
        switch self {
        case .workers: return "Workers"
        case .army: return "Army & Unit Counts"
        case .buildings: return "Production Buildings & Larvae"
        case .technology: return "Upgrades & Research"
        case .spells: return "Scans & Spells"
        }
    }

    var shortTitle: String {
        switch self {
        case .workers: return "Workers"
        case .army: return "Army"
        case .buildings: return "Buildings"
        case .technology: return "Research"
        case .spells: return "Spells"
        }
    }
}

// A column is an observer player, regardless of camera position or player vision.
struct ReplayStatLine: Equatable {
    let title: String
    let values: [String]
    var hint: String = ""
}

struct ReplayStatPlayer {
    let name, race: String
    let stats: ReplayCurrentStats?
    let production: [ObserverProduction]

    var unitNames: [String] {
        (stats?.unitCounts.filter { $0.isBuilding != true }.map(\.name) ?? []) + unitJobs.map(\.name)
    }

    var unitJobs: [ObserverProduction] {
        production.filter { ($0.kind == "train" || $0.kind == "morph") && $0.isBuilding != true }
    }
}

struct ReplayStatSheet {
    let players: [ReplayStatPlayer]
    private let unavailable = "—"

    private func line(_ title: String, hint: String = "", value: (ReplayCurrentStats, ReplayStatPlayer) -> String) -> ReplayStatLine {
        ReplayStatLine(title: title, values: players.map { player in player.stats.map { value($0, player) } ?? unavailable }, hint: hint)
    }

    private static func supply(_ half: Int) -> String { half.isMultiple(of: 2) ? String(half / 2) : "\(half / 2).5" }

    private func unique(_ names: [String]) -> [String] { Set(names).sorted { $0.localizedStandardCompare($1) == .orderedAscending } }

    var unitNames: [String] {
        unique(players.flatMap(\.unitNames))
    }

    func unitCountLine(_ name: String, compact: Bool = false) -> ReplayStatLine {
        line(name, hint: "Completed units, plus separately marked active production and queued units.") { stats, player in
            let completed = stats.unitCounts.filter { $0.name == name }.reduce(0) { $0 + $1.count }
            let jobs = player.unitJobs.filter { $0.name == name }
            let active = jobs.filter { !$0.queued }.reduce(0) { $0 + $1.quantity }
            let queued = jobs.filter(\.queued).reduce(0) { $0 + $1.quantity }
            if compact, active > 0 && queued > 0 { return "\(completed) +\(active) · \(queued)q" }
            var parts = [String(completed)]
            if active > 0 { parts.append("+\(active) making") }
            if queued > 0 { parts.append("\(queued) queued") }
            return parts.joined(separator: " · ")
        }
    }

    private func techJobs(_ player: ReplayStatPlayer) -> [ObserverProduction] {
        player.production.filter { $0.kind == "research" || $0.kind == "upgrade" }
    }

    func compact(_ topic: ReplayStatTopic) -> [ReplayStatLine] {
        switch topic {
        case .workers:
            return [line("Workers · M / G / Other") { s, _ in
                let w = s.workers
                return "\(w.minerals + w.gas + w.other) · \(w.minerals)/\(w.gas)/\(w.other)"
            }]
        case .army:
            return [line("Army · units / supply") { s, _ in "\(s.army.count) / \(Self.supply(s.army.supplyHalf))" }]
        case .buildings:
            var result = [line("Busy / Idle / Building") { s, _ in
                let sites = s.productionBuildings
                return "\(sites.reduce(0) { $0 + $1.producing }) / \(sites.reduce(0) { $0 + $1.idle }) / \(sites.reduce(0) { $0 + $1.underConstruction })"
            }]
            if players.contains(where: { $0.race.lowercased() == "zerg" || ($0.stats?.larvae ?? 0) > 0 }) {
                result.append(line("Larvae") { s, _ in String(s.larvae) })
            }
            return result + buildingLines()
        case .technology:
            let completed = line("Upgrade levels / Techs") { s, _ in "\(s.upgrades.reduce(0) { $0 + $1.level }) / \(s.technologies.count)" }
            return researchLines() + [completed] + completedTechLines()
        case .spells: return spellLines(compact: true)
        }
    }

    private func buildingLines() -> [ReplayStatLine] {
        let names = unique(players.flatMap { $0.stats?.productionBuildings.map(\.name) ?? [] })
        return names.map { name in
            line(name, hint: "Producing / idle / under construction") { s, _ in
                guard let b = s.productionBuildings.first(where: { $0.name == name }) else { return "0 / 0 / 0" }
                return "\(b.producing) / \(b.idle) / \(b.underConstruction)"
            }
        }
    }

    private func completedTechLines() -> [ReplayStatLine] {
        let upgraded = unique(players.flatMap { $0.stats?.upgrades.map(\.name) ?? [] }).map { name in
            line(name, hint: "Completed upgrade level") { s, _ in s.upgrades.first(where: { $0.name == name }).map { "Level \($0.level)" } ?? "—" }
        }
        let researched = unique(players.flatMap { $0.stats?.technologies.map(\.name) ?? [] }).map { name in
            line(name, hint: "Completed research") { s, _ in s.technologies.contains { $0.name == name } ? "Researched" : "—" }
        }
        return upgraded + researched
    }

    private func researchLines() -> [ReplayStatLine] {
        let names = unique(players.flatMap { techJobs($0).map(\.name) })
        return names.map { name in
            line(name, hint: "Remaining game time for each active research or upgrade.") { _, p in
                let jobs = techJobs(p).filter { $0.name == name }.sorted { ($0.remainingFrames ?? .max) < ($1.remainingFrames ?? .max) }
                return jobs.isEmpty ? "—" : jobs.map { $0.queued ? "Queued" : $0.timeLeft }.joined(separator: ", ")
            }
        }
    }

    private func spellLines(compact: Bool) -> [ReplayStatLine] {
        let spells = players.flatMap { $0.stats?.spells ?? [] }
        let ordered = unique(spells.map(\.name))
        let names = ordered.filter { $0 == "Scanner Sweep" } + ordered.filter { $0 != "Scanner Sweep" }
        guard !names.isEmpty else { return [line("Available spells") { _, _ in "0" }] }
        return names.map { name in
            let hint = "Ready casters and casts affordable now. Spells on the same caster share its energy."
            return line(name, hint: hint) { s, _ in
                guard let spell = s.spells.first(where: { $0.name == name }) else { return "—" }
                if compact { return "\(spell.ready) ready · \(spell.casts) casts" }
                return "\(spell.ready)/\(spell.casters) ready · \(spell.casts) casts · \(spell.energyCost) energy"
            }
        }
    }

    func detail(_ topic: ReplayStatTopic) -> [ReplayStatLine] {
        switch topic {
        case .workers:
            return [line("Completed workers") { s, _ in String(s.workers.minerals + s.workers.gas + s.workers.other) }, line("Assigned to minerals") { s, _ in String(s.workers.minerals) },
                    line("Assigned to gas") { s, _ in String(s.workers.gas) }, line("Other assignments") { s, _ in String(s.workers.other) }]
        case .army:
            return [line("Army supply") { s, _ in Self.supply(s.army.supplyHalf) }, line("Army units") { s, _ in String(s.army.count) }] + unitNames.map { unitCountLine($0) }
        case .buildings, .technology: return compact(topic)
        case .spells: return spellLines(compact: false)
        }
    }
}
