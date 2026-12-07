import AppKit

final class ReplayStatisticsPanel: NSObject, NSTableViewDataSource, NSTableViewDelegate {
    private let popover = NSPopover()
    private let table = NSTableView()
    private let caption = NSTextField(wrappingLabelWithString: "")
    private let tabs = NSSegmentedControl(labels: ReplayStatTopic.allCases.map(\.shortTitle), trackingMode: .selectOne, target: nil, action: nil)
    private var topic: ReplayStatTopic = .workers
    private var sheet = ReplayStatSheet(players: [])
    private var lines: [ReplayStatLine] = []
    private var playerNames: [String] = []
    var isShown: Bool { popover.isShown }

    override init() {
        super.init()
        let size = CGSize(width: 690, height: 328)
        let controller = NSViewController()
        let content = NSView(frame: CGRect(origin: .zero, size: size))
        let title = NSTextField(labelWithString: "Player statistics")
        title.font = .systemFont(ofSize: 16, weight: .semibold)
        caption.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        caption.textColor = .secondaryLabelColor
        tabs.segmentStyle = .rounded
        tabs.target = self
        tabs.action = #selector(changeTopic(_:))
        tabs.setAccessibilityLabel("Statistics category")
        tabs.selectedSegment = topic.rawValue
        table.rowHeight = 23
        table.usesAlternatingRowBackgroundColors = true
        table.allowsColumnReordering = false
        table.allowsColumnResizing = true
        table.columnAutoresizingStyle = .noColumnAutoresizing
        table.dataSource = self
        table.delegate = self
        table.setAccessibilityLabel("Current player statistics")
        let scroll = NSScrollView()
        scroll.hasVerticalScroller = true
        scroll.hasHorizontalScroller = true
        scroll.autohidesScrollers = true
        scroll.documentView = table
        for view in [title, tabs, scroll, caption] { view.translatesAutoresizingMaskIntoConstraints = false; content.addSubview(view) }
        NSLayoutConstraint.activate([
            content.widthAnchor.constraint(equalToConstant: size.width), content.heightAnchor.constraint(equalToConstant: size.height),
            title.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 15), title.topAnchor.constraint(equalTo: content.topAnchor, constant: 12),
            tabs.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -12), tabs.centerYAnchor.constraint(equalTo: title.centerYAnchor),
            tabs.leadingAnchor.constraint(greaterThanOrEqualTo: title.trailingAnchor, constant: 8),
            scroll.topAnchor.constraint(equalTo: tabs.bottomAnchor, constant: 10), scroll.leadingAnchor.constraint(equalTo: content.leadingAnchor),
            scroll.trailingAnchor.constraint(equalTo: content.trailingAnchor), scroll.bottomAnchor.constraint(equalTo: caption.topAnchor, constant: -7),
            caption.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 14), caption.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -14),
            caption.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -8)
        ])
        controller.view = content
        controller.preferredContentSize = size
        popover.contentViewController = controller
        popover.contentSize = size
        popover.behavior = .semitransient
    }

    func show(from button: NSView) {
        if !isShown { popover.show(relativeTo: button.bounds, of: button, preferredEdge: .maxY) }
    }

    func close() { popover.close() }

    @objc private func changeTopic(_ sender: NSSegmentedControl) {
        guard let next = ReplayStatTopic(rawValue: sender.selectedSegment) else { return }
        topic = next
        refresh()
        if !lines.isEmpty { table.scrollRowToVisible(0) }
    }

    func update(_ sheet: ReplayStatSheet) {
        self.sheet = sheet
        refresh()
    }

    private func refresh() {
        let names = sheet.players.map(\.name)
        let current = names.isEmpty ? [] : sheet.detail(topic)
        let dataChanged = current != lines
        let columnsChanged = names != playerNames || table.tableColumns.isEmpty
        lines = current
        if columnsChanged {
            playerNames = names
            for column in table.tableColumns { table.removeTableColumn(column) }
            for (index, name) in (["Statistic"] + names).enumerated() {
                let column = NSTableColumn(identifier: .init(String(index)))
                column.title = name
                column.width = index == 0 ? 207 : max(218, 458 / CGFloat(max(1, names.count)))
                column.minWidth = 100
                table.addTableColumn(column)
            }
        }
        if columnsChanged || dataChanged { table.reloadData() }
        let explanation: String
        switch topic {
        case .workers: explanation = "Assignments follow the worker’s current order. Other includes construction, movement and idle workers."
        case .army: explanation = "Counts are completed units. Making and queued counts appear alongside each type. Pin a unit from the Overlays menu."
        case .buildings: explanation = "Each building shows producing / idle / under construction. Larvae are counted individually."
        case .technology: explanation = "Times are remaining game time. Completed upgrades show their level."
        case .spells: explanation = "Ready casters and casts use each caster’s own energy. Different spells on one caster share that energy."
        }
        caption.stringValue = sheet.players.contains(where: { $0.stats == nil }) ? "Current-frame statistics are unavailable for one or more players." : explanation
    }

    func numberOfRows(in tableView: NSTableView) -> Int { lines.count }

    func tableView(_ tableView: NSTableView, viewFor column: NSTableColumn?, row: Int) -> NSView? {
        guard let column, let index = Int(column.identifier.rawValue), lines.indices.contains(row) else { return nil }
        let cell = tableView.makeView(withIdentifier: column.identifier, owner: self) as? NSTextField ?? NSTextField(labelWithString: "")
        let line = lines[row]
        guard index == 0 || line.values.indices.contains(index - 1) else { return nil }
        cell.identifier = column.identifier
        cell.lineBreakMode = .byTruncatingTail
        cell.font = index == 0 ? .systemFont(ofSize: 12, weight: .medium) : .monospacedDigitSystemFont(ofSize: 12, weight: .regular)
        cell.stringValue = index == 0 ? line.title : line.values[index - 1]
        cell.toolTip = [cell.stringValue, line.hint].filter { !$0.isEmpty }.joined(separator: "\n")
        return cell
    }
}
