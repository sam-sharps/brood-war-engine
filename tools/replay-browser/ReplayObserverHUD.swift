import AppKit

struct ObserverProduction: Decodable {
    let kind, name, producerName: String
    let producerID, quantity: Int
    let builderID: Int?
    let isBuilding: Bool?
    let queued: Bool
    let remainingFrames, totalFrames: Int?

    var activity: String {
        if queued { return "Queued" }
        switch kind {
        case "build": return "Building"
        case "morph": return "Morphing"
        case "research": return "Researching"
        case "upgrade": return "Upgrading"
        default: return "Training"
        }
    }

    // Round up so an active job with fewer than 24 frames left still reads 0:01.
    var timeLeft: String {
        guard !queued, let remainingFrames else { return "—" }
        let seconds = (max(0, remainingFrames) * 42 + 999) / 1000
        return String(format: "%d:%02d", seconds / 60, seconds % 60)
    }

    var progress: CGFloat? {
        guard !queued, let remainingFrames, let totalFrames, totalFrames > 0 else { return nil }
        return max(0, min(1, 1 - CGFloat(remainingFrames) / CGFloat(totalFrames)))
    }
}

private enum ObserverLayer: Int, CaseIterable {
    case resources, income, production, workers, army, buildings, technology, spells

    var statTopic: ReplayStatTopic? {
        switch self {
        case .workers: return .workers
        case .army: return .army
        case .buildings: return .buildings
        case .technology: return .technology
        case .spells: return .spells
        default: return nil
        }
    }

    var title: String {
        switch self {
        case .resources: return "Resources and Supply"
        case .income: return "Mining Rates"
        case .production: return "Production"
        default: return statTopic!.title
        }
    }
}

private struct ProductionGroup {
    struct Key: Hashable {
        let name, kind: String
        let queued: Bool
    }

    let next: ObserverProduction
    let count: Int

    static func group(_ jobs: [ObserverProduction]) -> [Self] {
        let groups = Dictionary(grouping: jobs) { Key(name: $0.name, kind: $0.kind, queued: $0.queued) }
        return groups.values.map { group in
            let soonest = group.min { ($0.remainingFrames ?? Int.max) < ($1.remainingFrames ?? Int.max) }!
            return Self(next: soonest, count: group.reduce(0) { $0 + $1.quantity })
        }.sorted {
            if $0.next.queued != $1.next.queued { return !$0.next.queued }
            return ($0.next.remainingFrames ?? Int.max, $0.next.name, $0.next.kind)
                 < ($1.next.remainingFrames ?? Int.max, $1.next.name, $1.next.kind)
        }
    }

    var title: String { count == 1 ? next.name : "\(next.name) ×\(count)" }
}

private struct ObserverRow {
    let player: ReplayPlayer
    let economy: EconomyRecord
    let groups: [ProductionGroup]
}

final class ReplayObserverHUD: NSView, NSMenuDelegate {
    private static let preference = "ReplayObserverVisibleLayersV2"
    static func initialLayers(_ defaults: UserDefaults) -> [Int] {
        if let saved = defaults.array(forKey: preference) as? [Int] { return saved }
        let additions: [ObserverLayer] = [.workers, .army]
        if let old = defaults.array(forKey: "ReplayObserverVisibleLayers") as? [Int] {
            return old.isEmpty ? [] : old + additions.map(\.rawValue)
        }
        return ([ObserverLayer.resources, .income, .production] + additions).map(\.rawValue)
    }
    private var layers = Set(ReplayObserverHUD.initialLayers(.standard).compactMap(ObserverLayer.init(rawValue:)))
    private var rows: [ObserverRow] = []
    private var details: ObserverProductionList?
    private var statsPanel: ReplayStatisticsPanel?
    private var statSheet = ReplayStatSheet(players: [])
    private let pinMenu = NSMenu(title: "Pin Unit Counts")
    private static let pinPreference = "ReplayObserverPinnedUnits"
    private var pins = Set(UserDefaults.standard.stringArray(forKey: ReplayObserverHUD.pinPreference) ?? [])
    private var encounteredUnits = Set<String>()
    var availableUnitPins: (() -> [String])?
    private weak var lossPanel: NSView?
    private var lossVisibility: NSKeyValueObservation?
    private var lossFrame: NSKeyValueObservation?
    lazy var toggleButton = makeButton()

    override var isFlipped: Bool { true }
    // All map gestures, including those over a panel, reach the field beneath it.
    override func hitTest(_ point: NSPoint) -> NSView? { nil }

    func install(in viewport: NSView) {
        translatesAutoresizingMaskIntoConstraints = false
        viewport.addSubview(self)
        NSLayoutConstraint.activate([
            leadingAnchor.constraint(equalTo: viewport.leadingAnchor), trailingAnchor.constraint(equalTo: viewport.trailingAnchor)
        ])
        setAccessibilityElement(true)
        setAccessibilityRole(.group)
        setAccessibilityLabel("Replay overlays")
    }

    func reserveSpace(for panel: NSView) {
        lossPanel = panel
        lossVisibility = panel.observe(\.isHidden) { [weak self] _, _ in self?.needsDisplay = true }
        lossFrame = panel.observe(\.frame) { [weak self] _, _ in self?.needsDisplay = true }
    }

    private func makeButton() -> NSPopUpButton {
        let button = NSPopUpButton(frame: .zero, pullsDown: true)
        let menu = NSMenu(title: "Overlays")
        menu.autoenablesItems = false
        let title = menu.addItem(withTitle: "Overlays", action: nil, keyEquivalent: "")
        title.image = NSImage(systemSymbolName: "square.3.layers.3d", accessibilityDescription: nil)
        for layer in ObserverLayer.allCases {
            if layer == .workers { menu.addItem(.separator()) }
            let item = menu.addItem(withTitle: layer.title, action: #selector(toggle(_:)), keyEquivalent: "")
            item.target = self
            item.tag = layer.rawValue
            item.state = layers.contains(layer) ? .on : .off
        }
        menu.addItem(.separator())
        let pin = menu.addItem(withTitle: "Pin Unit Counts", action: nil, keyEquivalent: "")
        pinMenu.delegate = self
        menu.setSubmenu(pinMenu, for: pin)
        let stats = menu.addItem(withTitle: "All Player Statistics…", action: #selector(showStatistics), keyEquivalent: "")
        stats.target = self
        let item = menu.addItem(withTitle: "All Production…", action: #selector(showDetails), keyEquivalent: "")
        item.target = self
        button.menu = menu
        button.isEnabled = !rows.isEmpty
        button.setAccessibilityIdentifier("Observer overlays")
        button.setAccessibilityLabel("Overlays")
        button.toolTip = "Choose replay overlays, compare player statistics or pin unit counts"
        return button
    }

    @objc private func toggle(_ sender: NSMenuItem) {
        guard let layer = ObserverLayer(rawValue: sender.tag) else { return }
        if layers.contains(layer) { layers.remove(layer) } else { layers.insert(layer) }
        sender.state = layers.contains(layer) ? .on : .off
        UserDefaults.standard.set(layers.map(\.rawValue).sorted(), forKey: Self.preference)
        setAccessibilityElement(!rows.isEmpty && (!layers.isEmpty || !pins.isEmpty))
        needsDisplay = true
    }

    @objc private func showDetails() {
        if details == nil { details = ObserverProductionList() }
        statsPanel?.close()
        details?.update(rows)
        details?.show(from: toggleButton)
    }

    @objc private func showStatistics() {
        if statsPanel == nil { statsPanel = ReplayStatisticsPanel() }
        details?.close()
        statsPanel?.update(statSheet)
        statsPanel?.show(from: toggleButton)
    }

    func menuNeedsUpdate(_ menu: NSMenu) {
        guard menu === pinMenu else { return }
        pinMenu.removeAllItems()
        let names = encounteredUnits.union(pins).union(availableUnitPins?() ?? []).sorted { $0.localizedStandardCompare($1) == .orderedAscending }
        for name in names {
            let item = pinMenu.addItem(withTitle: name, action: #selector(togglePin(_:)), keyEquivalent: "")
            item.target = self
            item.state = pins.contains(name) ? .on : .off
        }
    }

    @objc private func togglePin(_ sender: NSMenuItem) {
        if pins.contains(sender.title) { pins.remove(sender.title) } else { pins.insert(sender.title) }
        sender.state = pins.contains(sender.title) ? .on : .off
        UserDefaults.standard.set(pins.sorted(), forKey: Self.pinPreference)
        setAccessibilityElement(!rows.isEmpty && (!layers.isEmpty || !pins.isEmpty))
        needsDisplay = true
    }

    func close() { details?.close(); statsPanel?.close() }

    func update(players: [ReplayPlayer], economy: [EconomyRecord]) {
        rows = players.compactMap { player in
            guard let row = economy.first(where: { $0.slot == player.slot }) else { return nil }
            return ObserverRow(player: player, economy: row, groups: ProductionGroup.group(row.production))
        }
        statSheet = ReplayStatSheet(players: rows.map {
            ReplayStatPlayer(name: $0.player.name, race: $0.player.race, stats: $0.economy.currentStats, production: $0.economy.production)
        })
        if rows.isEmpty { encounteredUnits.removeAll() }
        else { for player in statSheet.players { encounteredUnits.formUnion(player.unitNames) } }
        if !rows.isEmpty && statsPanel?.isShown == true { statsPanel?.update(statSheet) }
        toggleButton.isEnabled = !rows.isEmpty
        setAccessibilityElement(!rows.isEmpty && (!layers.isEmpty || !pins.isEmpty))
        if rows.isEmpty { close() } else if details?.isShown == true { details?.update(rows) }
        needsDisplay = true
    }

    private var compactLines: [ReplayStatLine] {
        let topics = ObserverLayer.allCases.filter(layers.contains).compactMap(\.statTopic)
        let pinned = pins.sorted().map { statSheet.unitCountLine($0, compact: true) }
        let sections = topics.map(statSheet.compact)
        return pinned + sections.compactMap(\.first) + sections.flatMap { $0.dropFirst() }
    }

    override func accessibilityValue() -> Any? {
        let lines = compactLines
        return rows.enumerated().map { index, row in
            var parts = [row.player.name]
            let e = row.economy
            if layers.contains(.resources) { parts.append("\(e.minerals) minerals, \(e.gas) gas, \(e.supplyUsed) of \(e.supplyCap) supply") }
            if layers.contains(.income), e.incomeWindowFrames > 0 { parts.append("\(e.mineralsPerMinute) minerals and \(e.gasPerMinute) gas per minute") }
            if layers.contains(.production) {
                let work = row.groups.map { "\($0.next.activity) \($0.title)" }.joined(separator: ", ")
                parts.append(work.isEmpty ? "No active production" : work)
            }
            parts += lines.map { "\($0.title) \($0.values[index])" }
            return parts.joined(separator: ", ")
        }.joined(separator: ". ")
    }

    private static let muted = NSColor(srgbRed: 0.72, green: 0.76, blue: 0.79, alpha: 1)
    private static let mineral = NSColor(srgbRed: 0.57, green: 0.82, blue: 0.98, alpha: 1)
    private static let gas = NSColor(srgbRed: 0.62, green: 0.85, blue: 0.61, alpha: 1)
    private static let small = NSFont.systemFont(ofSize: 10.5, weight: .medium)
    private static let body = NSFont.systemFont(ofSize: 12, weight: .medium)
    private static let numbers = NSFont.monospacedDigitSystemFont(ofSize: 12, weight: .semibold)
    private static let detailNumber = NSFont.monospacedDigitSystemFont(ofSize: 10.5, weight: .regular)
    private let inset: CGFloat = 12

    private func panel(_ rect: CGRect) {
        let border = NSBezierPath(roundedRect: rect.insetBy(dx: 0.5, dy: 0.5), xRadius: 7, yRadius: 7)
        NSColor(srgbRed: 0.045, green: 0.06, blue: 0.07, alpha: 0.62).setFill()
        border.fill()
        NSColor.white.withAlphaComponent(0.23).setStroke()
        border.stroke()
    }

    private func text(_ string: String, x: CGFloat, y: CGFloat, width: CGFloat, font: NSFont,
                      color: NSColor = .white, align: NSTextAlignment = .left) {
        guard width > 0 else { return }
        let style = NSMutableParagraphStyle()
        style.alignment = align
        style.lineBreakMode = .byTruncatingTail
        let rect = CGRect(x: x, y: y, width: width, height: 18)
        (string as NSString).draw(in: rect, withAttributes: [.font: font, .foregroundColor: color, .paragraphStyle: style])
    }

    private func marker(_ color: NSColor, x: CGFloat, y: CGFloat) {
        let rect = CGRect(x: x, y: y, width: 7, height: 7)
        color.setFill()
        NSBezierPath(ovalIn: rect).fill()
        NSColor.white.withAlphaComponent(0.48).setStroke()
        NSBezierPath(ovalIn: rect).stroke()
    }

    override func draw(_ dirtyRect: NSRect) {
        guard !rows.isEmpty, !layers.isEmpty || !pins.isEmpty, bounds.width >= 180 else { return }
        let resources = layers.contains(.resources), income = layers.contains(.income)
        let scoreboardWidth = min(311, bounds.width - 2 * inset)
        var scoreboardHeight: CGFloat = 0
        if resources || income {
            scoreboardHeight = drawScoreboard(width: scoreboardWidth, resources: resources, income: income)
        }
        let advanced = compactLines
        let statsTop = scoreboardHeight > 0 ? 2 * inset + scoreboardHeight : inset
        if !advanced.isEmpty { drawStatistics(advanced, top: statsTop) }
        if layers.contains(.production) {
            let width = min(315, max(265, (bounds.width * 0.34).rounded()), bounds.width - 2 * inset)
            let sideBySide = scoreboardHeight == 0 || scoreboardWidth + width + 3 * inset <= bounds.width
            let top = sideBySide ? inset : inset * 2 + scoreboardHeight
            drawProduction(x: bounds.width - inset - width, top: top, width: width)
        }
    }

    private func drawStatistics(_ lines: [ReplayStatLine], top: CGFloat) {
        let width = min(430, (bounds.width * 0.47).rounded(), bounds.width - 2 * inset)
        let shown = rows.prefix(2)
        let labelWidth = min(144, (width * 0.35).rounded())
        let cellWidth = (width - labelWidth - 18) / CGFloat(shown.count)
        let header: CGFloat = 26, step: CGFloat = 19
        let lowerEdge: CGFloat
        if let lossPanel, !lossPanel.isHidden, lossPanel.window === window {
            lowerEdge = min(bounds.maxY, convert(lossPanel.bounds, from: lossPanel).minY)
        } else { lowerEdge = bounds.maxY }
        let available = max(0, lowerEdge - top - inset)
        let slots = min(12, Int(max(0, available - header - 6) / step))
        guard slots > 0 else { return }
        let hasMore = lines.count > slots || shown.count < rows.count
        let visible = lines.prefix(hasMore ? max(0, slots - 1) : slots)
        let height = header + CGFloat(visible.count + (hasMore ? 1 : 0)) * step + 5
        panel(CGRect(x: inset, y: top, width: width, height: height))
        text("Player statistics", x: inset + 10, y: top + 6, width: labelWidth - 9, font: Self.body)
        for (idx, row) in shown.enumerated() {
            let x = inset + labelWidth + CGFloat(idx) * cellWidth
            marker(row.player.displayColor, x: x + 3, y: top + 10)
            text(row.player.name, x: x + 15, y: top + 7, width: cellWidth - 16, font: Self.small)
        }
        NSColor.white.withAlphaComponent(0.15).setFill()
        NSRect(x: inset + 9, y: top + header - 2, width: width - 18, height: 1).fill()
        for (i, line) in visible.enumerated() {
            let y = top + header + CGFloat(i) * step
            text(line.title, x: inset + 10, y: y, width: labelWidth - 13, font: Self.small, color: Self.muted)
            for j in shown.indices {
                text(line.values[j], x: inset + labelWidth + CGFloat(j) * cellWidth + 3, y: y, width: cellWidth - 4, font: Self.small)
            }
        }
        if hasMore {
            var extra: [String] = []
            if lines.count > visible.count { extra.append("\(lines.count - visible.count) more rows") }
            if rows.count > shown.count { extra.append("\(rows.count - shown.count) more players") }
            text(extra.joined(separator: ", ") + " in All Player Statistics…", x: inset + 10,
                 y: top + header + CGFloat(visible.count) * step, width: width - 20, font: Self.small, color: Self.muted)
        }
    }

    @discardableResult private func drawScoreboard(width: CGFloat, resources: Bool, income: Bool) -> CGFloat {
        let doubleLine = resources && income
        let rowHeight: CGFloat = doubleLine ? 34 : 22
        let headerHeight: CGFloat = 26
        let timeWindow = rows.first?.economy.incomeWindowFrames ?? 0
        let footHeight: CGFloat = income ? 19 : 0
        let maxRows = max(1, Int((bounds.height - 2 * inset - headerHeight - footHeight - 5) / rowHeight))
        let visibleRows = rows.prefix(maxRows)
        let height = headerHeight + CGFloat(visibleRows.count) * rowHeight + footHeight + 5
        panel(CGRect(x: inset, y: inset, width: width, height: height))
        let right = inset + width - 11
        let valueWidth: CGFloat = 53
        let supplyX = right - valueWidth
        let gasX = resources ? supplyX - valueWidth - 4 : right - 68
        let mineralX = gasX - (resources ? valueWidth + 7 : 74)
        let nameX = inset + 24
        text("Player", x: nameX, y: inset + 6, width: mineralX - nameX - 4, font: Self.small, color: Self.muted)
        text(resources ? "Minerals" : "Minerals/m", x: mineralX, y: inset + 6, width: valueWidth, font: Self.small, color: Self.mineral, align: .right)
        text(resources ? "Gas" : "Gas/m", x: gasX, y: inset + 6, width: valueWidth, font: Self.small, color: Self.gas, align: .right)
        if resources { text("Supply", x: supplyX, y: inset + 6, width: valueWidth, font: Self.small, color: Self.muted, align: .right) }
        NSColor.white.withAlphaComponent(0.12).setFill()
        NSRect(x: inset + 9, y: inset + headerHeight - 2, width: width - 18, height: 1).fill()
        for (index, row) in visibleRows.enumerated() {
            let y = inset + headerHeight + CGFloat(index) * rowHeight + 1
            let e = row.economy
            let nameY = doubleLine ? y + 5 : y
            marker(row.player.displayColor, x: inset + 10, y: nameY + 4)
            text(row.player.name, x: nameX, y: nameY, width: mineralX - nameX - 4, font: Self.body)
            if resources {
                text("\(e.minerals)", x: mineralX, y: y, width: valueWidth, font: Self.numbers, align: .right)
                text("\(e.gas)", x: gasX, y: y, width: valueWidth, font: Self.numbers, align: .right)
                text("\(e.supplyUsed)/\(e.supplyCap)", x: supplyX, y: y, width: valueWidth, font: Self.numbers, align: .right)
            }
            if income {
                let rateY = doubleLine ? y + 14 : y
                let font = doubleLine ? Self.detailNumber : Self.numbers
                func rate(_ amount: Int) -> String {
                    guard timeWindow > 0 else { return "—" }
                    return doubleLine ? "+\(amount)/m" : String(amount)
                }
                let mineral = rate(e.mineralsPerMinute), gas = rate(e.gasPerMinute)
                text(mineral, x: mineralX, y: rateY, width: valueWidth, font: font, color: Self.mineral, align: .right)
                text(gas, x: gasX, y: rateY, width: valueWidth, font: font, color: Self.gas, align: .right)
            }
        }
        if income {
            let windowLabel = Double(timeWindow) * 0.042 < 60 ? "Since game start" : "Last 60 s"
            text("Mining per minute · \(windowLabel)", x: inset + 11, y: inset + height - 19, width: width - 22,
                 font: Self.small, color: Self.muted)
        }
        return height
    }

    private func drawProduction(x: CGFloat, top: CGFloat, width: CGFloat) {
        let header: CGFloat = 28, groupHeight: CGFloat = 21
        let maxHeight = bounds.height - top - inset
        guard maxHeight >= header + groupHeight else { return }
        let active = rows.filter { !$0.groups.isEmpty }
        // Keep the field visible in large team games. The menu opens every queue at full length.
        let budget = max(1, min(13, Int((maxHeight - header - 7) / groupHeight)))
        let sectionCount = min(active.count, max(1, (budget - 1) / 2))
        let shown = active.prefix(sectionCount)
        let perPlayer = bounds.height < 340 ? 3 : 4
        let slots = shown.isEmpty ? 0 : max(1, min(perPlayer, (budget / shown.count) - 1))
        var lines = shown.reduce(0) { $0 + 1 + min($1.groups.count, slots) }
        let hiddenPlayers = active.count - sectionCount
        if active.isEmpty || hiddenPlayers > 0 { lines += 1 }
        let height = header + CGFloat(lines) * groupHeight + 6
        panel(CGRect(x: x, y: top, width: width, height: height))
        text("Production", x: x + 11, y: top + 7, width: 114, font: Self.body)
        text("Next ready", x: x + width - 72, y: top + 8, width: 61, font: Self.small, color: Self.muted, align: .right)
        var y = top + header
        if active.isEmpty {
            text("No active production", x: x + 11, y: y + 2, width: width - 22, font: Self.body, color: Self.muted)
        }
        for row in shown {
            marker(row.player.displayColor, x: x + 11, y: y + 5)
            text(row.player.name, x: x + 24, y: y + 1, width: width - 66, font: Self.body)
            if row.groups.count > slots {
                text("+\(row.groups.count - slots) more", x: x + width - 68, y: y + 2, width: 57,
                     font: Self.small, color: Self.muted, align: .right)
            }
            y += groupHeight
            for group in row.groups.prefix(slots) {
                let job = group.next
                text(group.title, x: x + 24, y: y + 1, width: width - 116, font: Self.body)
                if let progress = job.progress {
                    let track = CGRect(x: x + width - 85, y: y + 8, width: 35, height: 3)
                    NSColor.white.withAlphaComponent(0.23).setFill()
                    NSBezierPath(roundedRect: track, xRadius: 1.5, yRadius: 1.5).fill()
                    (row.player.displayColor.blended(withFraction: 0.36, of: .white) ?? .white).setFill()
                    NSBezierPath(roundedRect: CGRect(x: track.minX, y: track.minY, width: track.width * progress, height: 3), xRadius: 1.5, yRadius: 1.5).fill()
                }
                text(job.queued ? "Queued" : job.timeLeft, x: x + width - 57, y: y + 2, width: 46,
                     font: Self.detailNumber, color: Self.muted, align: .right)
                y += groupHeight
            }
        }
        if hiddenPlayers > 0 {
            text("+\(hiddenPlayers) more players", x: x + 11, y: y + 2, width: width - 22, font: Self.small, color: Self.muted)
        }
    }
}

private final class ObserverProductionList: NSObject, NSTableViewDataSource, NSTableViewDelegate {
    private struct Entry: Equatable {
        let player, producer, product, activity, time: String
    }

    private let popover = NSPopover()
    private let table = NSTableView()
    private let empty = NSTextField(labelWithString: "No active production")
    private var entries: [Entry] = []
    var isShown: Bool { popover.isShown }

    override init() {
        super.init()
        popover.behavior = .semitransient
        let controller = NSViewController()
        let size = CGSize(width: 610, height: 300)
        let content = NSView(frame: CGRect(origin: .zero, size: size))
        let title = NSTextField(labelWithString: "Production queues")
        title.font = .systemFont(ofSize: 16, weight: .semibold)
        empty.textColor = .secondaryLabelColor
        table.dataSource = self
        table.delegate = self
        table.rowHeight = 23
        table.usesAlternatingRowBackgroundColors = true
        table.allowsColumnReordering = false
        table.columnAutoresizingStyle = .lastColumnOnlyAutoresizingStyle
        table.setAccessibilityLabel("All production queues")
        for (name, width) in [("Player", 112), ("Producer", 131), ("Production", 150), ("Activity", 89), ("Left", 46)] {
            let column = NSTableColumn(identifier: NSUserInterfaceItemIdentifier(name))
            column.title = name
            column.width = CGFloat(width)
            column.minWidth = min(column.width, 40)
            table.addTableColumn(column)
        }
        let scroll = NSScrollView()
        scroll.hasVerticalScroller = true
        scroll.hasHorizontalScroller = true
        scroll.autohidesScrollers = true
        scroll.documentView = table
        scroll.borderType = .noBorder
        for view in [title, scroll, empty] { view.translatesAutoresizingMaskIntoConstraints = false; content.addSubview(view) }
        NSLayoutConstraint.activate([
            content.widthAnchor.constraint(equalToConstant: size.width), content.heightAnchor.constraint(equalToConstant: size.height),
            title.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 13), title.topAnchor.constraint(equalTo: content.topAnchor, constant: 12),
            scroll.leadingAnchor.constraint(equalTo: content.leadingAnchor), scroll.trailingAnchor.constraint(equalTo: content.trailingAnchor),
            scroll.topAnchor.constraint(equalTo: title.bottomAnchor, constant: 9), scroll.bottomAnchor.constraint(equalTo: content.bottomAnchor),
            empty.centerXAnchor.constraint(equalTo: content.centerXAnchor), empty.centerYAnchor.constraint(equalTo: content.centerYAnchor)
        ])
        controller.view = content
        controller.preferredContentSize = size
        popover.contentViewController = controller
        popover.contentSize = size
    }

    func show(from button: NSView) {
        if !isShown { popover.show(relativeTo: button.bounds, of: button, preferredEdge: .maxY) }
    }

    func close() { popover.close() }

    func update(_ rows: [ObserverRow]) {
        let current = rows.flatMap { row in
            row.economy.production.map { job in
                Entry(player: row.player.name, producer: job.producerName,
                      product: job.quantity > 1 ? "\(job.name) ×\(job.quantity)" : job.name,
                      activity: job.activity, time: job.timeLeft)
            }
        }
        empty.isHidden = !current.isEmpty
        if entries != current { entries = current; table.reloadData() }
    }

    func numberOfRows(in tableView: NSTableView) -> Int { entries.count }

    func tableView(_ tableView: NSTableView, viewFor column: NSTableColumn?, row: Int) -> NSView? {
        guard let column, entries.indices.contains(row) else { return nil }
        let cell = tableView.makeView(withIdentifier: column.identifier, owner: self) as? NSTextField ?? NSTextField(labelWithString: "")
        cell.identifier = column.identifier
        cell.lineBreakMode = .byTruncatingTail
        let entry = entries[row]
        switch column.identifier.rawValue {
        case "Player": cell.stringValue = entry.player
        case "Producer": cell.stringValue = entry.producer
        case "Production": cell.stringValue = entry.product
        case "Activity": cell.stringValue = entry.activity
        default:
            cell.font = .monospacedDigitSystemFont(ofSize: 12, weight: .regular)
            cell.stringValue = entry.time
        }
        cell.toolTip = cell.stringValue
        return cell
    }
}
