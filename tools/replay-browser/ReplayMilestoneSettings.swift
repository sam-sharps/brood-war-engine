import AppKit

final class ReplayMilestoneSettings: NSObject, NSTableViewDataSource, NSTableViewDelegate {
    private let model: ReplayMilestones
    private var rules: [MilestoneRule]
    private let table = NSTableView()
    private let subject = NSPopUpButton()
    private let count = NSTextField(string: "1")
    private let condition = NSPopUpButton()
    private let remove = NSButton(title: "Remove", target: nil, action: nil)
    private let feedback = NSTextField(labelWithString: "")
    private let subjects: [MilestoneSubject]
    private let alert = NSAlert()

    init(model: ReplayMilestones) {
        self.model = model
        rules = model.rules
        subjects = [.supply, .firstAttacker] + model.unitChoices.map { .unit($0) }
        super.init()
        alert.messageText = "Timeline milestones"
        alert.informativeText = "Mark the first frame each player reaches a count. Unit counts include completed units alive at the same time."
        alert.addButton(withTitle: "Save"); alert.addButton(withTitle: "Cancel")
        let content = NSView(frame: NSRect(x: 0, y: 0, width: 510, height: 318))
        let scroll = NSScrollView()
        scroll.hasVerticalScroller = true
        scroll.borderType = .bezelBorder
        scroll.documentView = table
        table.headerView = nil
        table.rowHeight = 25
        table.usesAlternatingRowBackgroundColors = true
        table.delegate = self; table.dataSource = self
        table.setAccessibilityLabel("Configured milestones")
        let name = NSTableColumn(identifier: .init("rule")); name.width = 285
        let matchup = NSTableColumn(identifier: .init("matchup")); matchup.width = 185
        table.addTableColumn(name); table.addTableColumn(matchup)

        subject.addItems(withTitles: subjects.map { key in
            switch key {
            case .supply: return "Used supply"
            case .firstAttacker: return "First attacking unit"
            case let .unit(id): return model.unitName(id)
            }
        })
        subject.setAccessibilityLabel("Milestone type")
        subject.target = self; subject.action = #selector(subjectChanged)
        count.alignment = .center
        count.setAccessibilityLabel("Milestone count")
        condition.addItems(withTitles: MilestoneMatchup.allCases.map(\.rawValue))
        condition.setAccessibilityLabel("Opponent matchup")
        let add = NSButton(title: "Add", target: self, action: #selector(addRule))
        remove.target = self; remove.action = #selector(removeRule); remove.isEnabled = false
        let reset = NSButton(title: "Restore defaults", target: self, action: #selector(resetRules))
        feedback.font = .systemFont(ofSize: 11)
        feedback.textColor = .secondaryLabelColor
        let addRow = NSStackView(views: [subject, count, condition, add]); addRow.spacing = 6
        let actions = NSStackView(views: [remove, reset]); actions.spacing = 8
        for v in [scroll, addRow, actions, feedback] as [NSView] {
            v.translatesAutoresizingMaskIntoConstraints = false
            content.addSubview(v)
        }
        subject.widthAnchor.constraint(equalToConstant: 171).isActive = true
        count.widthAnchor.constraint(equalToConstant: 51).isActive = true
        NSLayoutConstraint.activate([
            scroll.leadingAnchor.constraint(equalTo: content.leadingAnchor), scroll.trailingAnchor.constraint(equalTo: content.trailingAnchor),
            scroll.topAnchor.constraint(equalTo: content.topAnchor), scroll.heightAnchor.constraint(equalToConstant: 222),
            addRow.leadingAnchor.constraint(equalTo: content.leadingAnchor), addRow.topAnchor.constraint(equalTo: scroll.bottomAnchor, constant: 9),
            actions.leadingAnchor.constraint(equalTo: content.leadingAnchor), actions.topAnchor.constraint(equalTo: addRow.bottomAnchor, constant: 6),
            feedback.leadingAnchor.constraint(equalTo: actions.trailingAnchor, constant: 10), feedback.centerYAnchor.constraint(equalTo: actions.centerYAnchor),
            feedback.trailingAnchor.constraint(lessThanOrEqualTo: content.trailingAnchor)
        ])
        alert.accessoryView = content
    }

    func present(on window: NSWindow, completion: @escaping ([MilestoneRule]?) -> Void) {
        alert.beginSheetModal(for: window) { [self] result in completion(result == .alertFirstButtonReturn ? rules : nil) }
    }
    func numberOfRows(in tableView: NSTableView) -> Int { rules.count }
    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        guard rules.indices.contains(row) else { return nil }
        let rule = rules[row]
        if tableColumn?.identifier.rawValue == "rule" {
            let check = NSButton(checkboxWithTitle: rule.title(unitName: model.unitName), target: self, action: #selector(toggle(_:)))
            check.tag = row; check.state = rule.enabled ? .on : .off
            return check
        }
        return NSTextField(labelWithString: rule.matchup.rawValue)
    }
    func tableViewSelectionDidChange(_ notification: Notification) { remove.isEnabled = table.selectedRow >= 0 }
    @objc private func toggle(_ sender: NSButton) {
        guard rules.indices.contains(sender.tag) else { return }
        rules[sender.tag].enabled = sender.state == .on
    }
    @objc private func subjectChanged() {
        let first = subjects[subject.indexOfSelectedItem] == .firstAttacker
        count.isEnabled = !first
        if first { count.stringValue = "1" }
        feedback.stringValue = ""
    }
    @objc private func addRule() {
        let key = subjects[subject.indexOfSelectedItem]
        guard let n = Int(count.stringValue), (1...10000).contains(n), key != .supply || n <= 200 else {
            feedback.stringValue = key == .supply ? "Enter a count from 1 to 200." : "Enter a count from 1 to 10,000."
            return
        }
        let rule = MilestoneRule(subject: key, count: n, matchup: MilestoneMatchup.allCases[condition.indexOfSelectedItem])
        let i: Int
        if let existing = rules.firstIndex(where: { $0.subject == key && $0.count == n && $0.matchup == rule.matchup }) {
            i = existing; rules[i].enabled = true
        } else { i = rules.count; rules.append(rule) }
        table.reloadData()
        table.selectRowIndexes(IndexSet(integer: i), byExtendingSelection: false)
        table.scrollRowToVisible(i)
        feedback.stringValue = "Included on the timeline."
    }
    @objc private func removeRule() {
        guard rules.indices.contains(table.selectedRow) else { return }
        rules.remove(at: table.selectedRow); table.reloadData(); feedback.stringValue = ""
        remove.isEnabled = table.selectedRow >= 0
    }
    @objc private func resetRules() {
        rules = MilestoneRule.defaults; table.reloadData(); table.deselectAll(nil)
        feedback.stringValue = "Default milestones restored."
    }
}
