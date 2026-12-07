import AppKit

private final class UnitVitals: NSView {
    var unit: UnitRecord? { didSet { needsDisplay = true } }
    override var isFlipped: Bool { true }
    override func draw(_ dirtyRect: NSRect) {
        guard let unit else { return }
        var bars: [(Int, Int, NSColor)] = [(unit.hp, unit.maxHP, .systemGreen)]
        if unit.maxShields > 0 { bars.append((unit.shields, unit.maxShields, .systemBlue)) }
        if let energy = unit.energy, let max = unit.maxEnergy, max > 0 { bars.append((energy, max, .systemPurple)) }
        for (i, bar) in bars.enumerated() {
            let background = CGRect(x: 0, y: i * 5, width: Int(bounds.width), height: 3)
            NSColor.white.withAlphaComponent(0.18).setFill()
            background.fill()
            bar.2.setFill()
            var fill = background
            fill.size.width *= min(1, CGFloat(bar.0) / CGFloat(max(1, bar.1)))
            fill.fill()
        }
    }
}

final class ReplaySelection: NSView {
    let title = NSTextField(labelWithString: "No selection")
    let details = NSTextField(wrappingLabelWithString: "")
    private let portrait = NSImageView()
    private let vitals = UnitVitals()
    private let figure = NSStackView()
    private let cells = NSStackView()
    private var tiles = [NSButton]()
    var art: ReplayWireframes?
    private var shown = [UnitRecord]()
    var pick: ((UnitRecord, NSEvent.ModifierFlags) -> Void)?

    override init(frame: NSRect) {
        super.init(frame: frame)
        title.font = .systemFont(ofSize: 16, weight: .semibold)
        title.lineBreakMode = .byTruncatingTail
        title.setAccessibilityIdentifier("Selected units")
        details.font = .systemFont(ofSize: 12)
        details.textColor = .secondaryLabelColor
        details.maximumNumberOfLines = 6
        details.setAccessibilityIdentifier("Selection details")
        figure.orientation = .vertical
        figure.spacing = 5
        figure.addArrangedSubview(portrait)
        figure.addArrangedSubview(vitals)
        portrait.imageScaling = .scaleProportionallyUpOrDown
        portrait.widthAnchor.constraint(equalToConstant: 64).isActive = true
        portrait.heightAnchor.constraint(equalToConstant: 64).isActive = true
        vitals.widthAnchor.constraint(equalToConstant: 64).isActive = true
        vitals.heightAnchor.constraint(equalToConstant: 13).isActive = true
        cells.orientation = .vertical
        cells.alignment = .leading
        cells.spacing = 4
        for row in 0..<2 {
            let strip = NSStackView()
            strip.spacing = 4
            for col in 0..<6 {
                let b = NSButton()
                b.bezelStyle = .regularSquare
                b.imageScaling = .scaleProportionallyDown
                b.imagePosition = .imageOnly
                b.target = self
                b.action = #selector(pickTile(_:))
                b.tag = row * 6 + col
                b.widthAnchor.constraint(equalToConstant: 39).isActive = true
                b.heightAnchor.constraint(equalToConstant: 34).isActive = true
                strip.addArrangedSubview(b)
                tiles.append(b)
            }
            cells.addArrangedSubview(strip)
        }
        let text = NSStackView(views: [title, details, cells])
        text.orientation = .vertical
        text.alignment = .leading
        text.spacing = 6
        let row = NSStackView(views: [figure, text])
        row.alignment = .centerY
        row.spacing = 16
        row.translatesAutoresizingMaskIntoConstraints = false
        addSubview(row)
        NSLayoutConstraint.activate([
            row.leadingAnchor.constraint(equalTo: leadingAnchor), row.centerYAnchor.constraint(equalTo: centerYAnchor),
            row.trailingAnchor.constraint(lessThanOrEqualTo: trailingAnchor), text.widthAnchor.constraint(lessThanOrEqualTo: widthAnchor, constant: -4),
            details.widthAnchor.constraint(lessThanOrEqualTo: widthAnchor, constant: -84)
        ])
        show(units: [], players: [], economy: [])
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) has not been implemented") }

    func show(units: [UnitRecord], players: [ReplayPlayer], economy: [EconomyRecord]) {
        shown = units.sorted { $0.id < $1.id }
        figure.isHidden = shown.count != 1
        cells.isHidden = shown.count < 2
        guard let u = shown.first else {
            title.stringValue = "No selection"
            details.stringValue = "Click a unit or drag to select a group."
            return
        }
        if shown.count > 1 {
            title.stringValue = "\(shown.count) selected"
            details.stringValue = Dictionary(grouping: shown, by: \.name).sorted { $0.key < $1.key }
                .map { "\($0.value.count) × \($0.key)" }.joined(separator: "   ")
            for (i, b) in tiles.enumerated() {
                b.isHidden = i >= shown.count
                guard i < shown.count else { continue }
                let member = shown[i]
                b.image = art?.image(for: member)
                b.title = member.name
                b.imagePosition = b.image == nil ? .noImage : .imageOnly
                b.toolTip = "\(member.name) · \(member.hp)/\(member.maxHP) HP"
                b.setAccessibilityLabel(b.toolTip)
            }
            return
        }
        title.stringValue = u.name
        portrait.image = art?.image(for: u)
        vitals.unit = u
        var lines = [players.first(where: { $0.slot == u.owner })?.name ?? "Neutral"]
        var stats = ["HP  \(u.hp)/\(u.maxHP)"]
        if u.maxShields > 0 { stats.append("Shields  \(u.shields)/\(u.maxShields)") }
        if let e = u.energy, let m = u.maxEnergy { stats.append("Energy  \(e)/\(m)") }
        if u.kills > 0 { stats.append("Kills  \(u.kills)") }
        lines.append(stats.joined(separator: "    "))
        if let amount = u.resourcesRemaining {
            lines.append("Resources remaining   \(amount)")
        } else {
            var combat = [String]()
            if let armor = u.armor { combat.append("Armor  \(armor)") }
            if let damage = u.groundDamage { combat.append("Ground  \(damage)") }
            if let damage = u.airDamage { combat.append("Air  \(damage)") }
            if !combat.isEmpty { lines.append(combat.joined(separator: "    ")) }
        }
        let jobs = economy.first(where: { $0.slot == u.owner })?.production.filter {
            $0.producerID == u.id || $0.builderID == u.id
        } ?? []
        if !u.completed {
            let left = u.remainingBuildFrames.map { gameTime($0, precise: true) } ?? ""
            lines.append("Under construction   \(left)")
        } else if let job = jobs.first {
            let queue = jobs.count > 1 ? "   +\(jobs.count - 1) queued" : ""
            lines.append("\(job.activity) \(job.name)   \(job.remainingFrames.map { gameTime($0, precise: true) } ?? "")\(queue)")
        }
        if let occupants = u.occupants {
            let contents = Dictionary(grouping: occupants, by: { $0 }).sorted { $0.key < $1.key }
                .map { "\($0.value.count) × \($0.key)" }.joined(separator: ", ")
            lines.append("Inside    " + (contents.isEmpty ? "Empty" : contents))
        }
        let name = u.orderName ?? "Order \(u.order)"
        if ["Nothing", "PlayerGuard", "Guard"].contains(name) {
            if jobs.isEmpty && u.completed { lines.append("Idle") }
        } else {
            lines.append(name.replacingOccurrences(of: "([a-z])([A-Z])", with: "$1 $2", options: .regularExpression))
        }
        details.stringValue = lines.joined(separator: "\n")
    }

    @objc private func pickTile(_ sender: NSButton) {
        guard shown.indices.contains(sender.tag) else { return }
        pick?(shown[sender.tag], NSApp.currentEvent?.modifierFlags ?? [])
    }
}
