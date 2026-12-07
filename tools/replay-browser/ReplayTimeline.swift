import AppKit

// The marker lane is directly above the native scrubber. Its hit region is
// independent of the slider so ordinary dragging and keyboard seeking still work.
final class ReplayMarkerLane: NSControl {
    var marks: [TimelineMark] = [] { didSet { refresh() } }
    var players: [ReplayPlayer] = [] { didSet { refresh() } }
    var lastFrame = 1 { didSet { refresh() } }
    var markerFrame: Int? { didSet { refresh() } }
    var seek: ((Int) -> Void)?
    weak var slider: NSSlider?

    override var intrinsicContentSize: NSSize { NSSize(width: NSView.noIntrinsicMetric, height: 13) }
    override func setFrameSize(_ size: NSSize) {
        super.setFrameSize(size)
        refresh()
    }
    private func x(for frame: Int) -> CGFloat {
        let inset = min(bounds.width / 2, max(5, (slider?.knobThickness ?? 14) / 2))
        return inset + CGFloat(frame) / CGFloat(max(1,lastFrame)) * max(0,bounds.width - 2 * inset)
    }
    func caption(_ mark: TimelineMark) -> String {
        let name = players.first { $0.slot == mark.slot }?.name ?? "Player \(mark.slot + 1)"
        return "\(gameTime(mark.frame, precise: true))    \(name) · \(mark.title)"
    }
    private func nearby(_ point: NSPoint) -> [TimelineMark] {
        marks.filter { abs(x(for: $0.frame) - point.x) <= 5 }
    }
    private func refresh() {
        needsDisplay = true
        removeAllToolTips()
        guard bounds.width > 0 else { return }
        for frame in Set(marks.map(\.frame) + [markerFrame].compactMap { $0 }) {
            addToolTip(NSRect(x: x(for: frame) - 5, y: 0, width: 10, height: bounds.height), owner: self, userData: nil)
        }
        setAccessibilityValue("\(marks.count) milestones")
    }
    @objc func view(_ view: NSView, stringForToolTip tag: NSView.ToolTipTag, point: NSPoint, userData: UnsafeMutableRawPointer?) -> String {
        var descriptions = nearby(point).map(caption)
        if let m = markerFrame, abs(x(for: m) - point.x) <= 5 { descriptions.append("Loss marker · " + gameTime(m, precise: true)) }
        return descriptions.joined(separator: "\n")
    }
    override func draw(_ dirtyRect: NSRect) {
        for mark in marks {
            let px = x(for: mark.frame)
            let player = players.first { $0.slot == mark.slot }
            (player?.displayColor ?? .white).setFill()
            let row = (players.firstIndex { $0.slot == mark.slot } ?? 0) % 2
            NSBezierPath(roundedRect: CGRect(x: px - 1.5, y: row == 0 ? 1 : 6, width: 3, height: 6),
                         xRadius: 1.5, yRadius: 1.5).fill()
        }
        if let markerFrame {
            let px = x(for: markerFrame)
            let flag = NSBezierPath()
            flag.move(to: CGPoint(x: px, y: 0))
            flag.line(to: CGPoint(x: px, y: 12)); flag.line(to: CGPoint(x: px + 7, y: 9))
            flag.line(to: CGPoint(x: px + 1, y: 6)); flag.line(to: CGPoint(x: px + 1, y: 0))
            flag.close(); NSColor.white.setFill(); flag.fill()
        }
    }
    override func mouseDown(with event: NSEvent) {
        let point = convert(event.locationInWindow, from: nil)
        let group = nearby(point)
        let loss = markerFrame.flatMap { abs(x(for: $0) - point.x) <= 6 ? $0 : nil }
        let frames = Set(group.map(\.frame) + [loss].compactMap { $0 })
        if let first = frames.first, frames.count == 1 { seek?(first); return }
        guard !frames.isEmpty else { return }
        let menu = NSMenu()
        for mark in group { addJump(to: menu, title: caption(mark), frame: mark.frame) }
        if let loss { addJump(to: menu, title: "Loss marker · " + gameTime(loss, precise: true), frame: loss) }
        NSMenu.popUpContextMenu(menu, with: event, for: self)
    }
    func addJump(to menu: NSMenu, title: String, frame: Int) {
        let item = menu.addItem(withTitle: title, action: #selector(jump(_:)), keyEquivalent: "")
        item.target = self
        item.tag = frame
    }
    @objc private func jump(_ item: NSMenuItem) { seek?(item.tag) }
}

private func timelineLabel(_ title: String, size: CGFloat, bold: Bool = false) -> NSTextField {
    let label = NSTextField(labelWithString: title)
    label.font = .systemFont(ofSize: size, weight: bold ? .semibold : .regular)
    return label
}

final class ReplayLossPanel: NSView {
    private let heading = timelineLabel("", size: 12, bold: true)
    private let body = timelineLabel("", size: 12)
    override func hitTest(_ point: NSPoint) -> NSView? { nil }

    override init(frame: NSRect) {
        super.init(frame: frame)
        isHidden = true
        wantsLayer = true
        layer?.backgroundColor = NSColor.black.withAlphaComponent(0.65).cgColor
        layer?.cornerRadius = 7
        layer?.borderWidth = 1
        layer?.borderColor = NSColor.white.withAlphaComponent(0.2).cgColor
        body.lineBreakMode = .byTruncatingTail
        body.maximumNumberOfLines = 4
        let lines = NSStackView(views: [heading, body])
        lines.orientation = .vertical; lines.alignment = .leading; lines.spacing = 4
        lines.translatesAutoresizingMaskIntoConstraints = false
        addSubview(lines)
        NSLayoutConstraint.activate([
            lines.leadingAnchor.constraint(equalTo: leadingAnchor, constant: 10), lines.trailingAnchor.constraint(equalTo: trailingAnchor, constant: -10),
            lines.topAnchor.constraint(equalTo: topAnchor, constant: 7), lines.bottomAnchor.constraint(equalTo: bottomAnchor, constant: -7),
            body.widthAnchor.constraint(lessThanOrEqualTo: lines.widthAnchor)
        ])
        setAccessibilityElement(true)
        setAccessibilityLabel("Losses since marker")
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) has not been implemented") }

    func show(marker: Int?, frame: Int, reports: [ReplayLossBreakdown], status: String) {
        guard let marker else { isHidden = true; return }
        isHidden = false
        heading.stringValue = "Losses since " + gameTime(marker, precise: true)
        if frame < marker { body.stringValue = "Marker is ahead of the playhead." }
        else if !status.isEmpty { body.stringValue = status }
        else {
            body.stringValue = reports.map { report in
                let names = report.items.prefix(3).map { "\($0.1) × \($0.0)" }.joined(separator: ", ")
                let extra = report.items.count > 3 ? "  +\(report.items.count - 3) types" : ""
                return report.player.name + "    " + (names.isEmpty ? "No losses" : names + extra)
            }.joined(separator: "\n")
        }
        setAccessibilityValue(heading.stringValue + "\n" + body.stringValue)
    }
}

final class ReplayTimeline: NSObject, NSMenuDelegate {
    let model = ReplayMilestones()
    let lane = ReplayMarkerLane()
    let losses = ReplayLossPanel()
    let button = NSPopUpButton(frame: .zero, pullsDown: true)
    var seek: ((Int) -> Void)? { didSet { lane.seek = seek } }
    private(set) var marker: Int?
    private var frame = 0
    private var status = ""
    private var settings: ReplayMilestoneSettings?
    private var reports: [ReplayLossBreakdown] {
        guard let marker, let info = model.info, let history = model.history else { return [] }
        return info.players.compactMap { player in
            history.players.first { $0.slot == player.slot }.map {
                ReplayLossBreakdown(player: player, history: $0, after: marker, through: frame)
            }
        }
    }

    override init() {
        super.init()
        let menu = NSMenu(title: "Replay markers")
        menu.autoenablesItems = false
        menu.delegate = self
        button.menu = menu
        button.setAccessibilityIdentifier("Replay markers")
        button.toolTip = "Timeline milestones and losses since a marker"
        lane.setAccessibilityElement(true); lane.setAccessibilityLabel("Timeline milestones")
        rebuildMenu()
    }

    func open(_ info: ReplayInfo?) {
        marker = nil; frame = 0; status = info == nil ? "" : "Indexing replay…"
        model.load(info)
        lane.players = info?.players ?? []
        lane.lastFrame = info?.lastFrame ?? 1
        lane.markerFrame = nil
        lane.marks = []
        button.isEnabled = info != nil
        update(frame: 0)
    }

    func finish(_ result: Result<ReplayHistory, Error>) {
        guard let info = model.info else { return }
        switch result {
        case .success(let history):
            guard history.lastFrame == info.lastFrame && Set(history.players.map(\.slot)) == Set(info.players.map(\.slot)) else {
                status = "Index does not match this replay."; update(frame: frame); return
            }
            model.load(info, history: history); lane.marks = model.marks
            status = ""
        case .failure(let error): status = "Timeline unavailable · " + error.localizedDescription
        }
        update(frame: frame)
    }

    func update(frame: Int) {
        self.frame = frame
        losses.show(marker: marker, frame: frame, reports: reports, status: status)
    }

    @objc func setMarker() {
        guard model.info != nil else { return }
        marker = frame; lane.markerFrame = frame; update(frame: frame)
    }
    @objc func clearMarker() { marker = nil; lane.markerFrame = nil; update(frame: frame) }

    func menuNeedsUpdate(_ menu: NSMenu) { rebuildMenu() }
    private func rebuildMenu() {
        guard let menu = button.menu else { return }
        menu.removeAllItems()
        menu.addItem(withTitle: "Markers", action: nil, keyEquivalent: "")
        func action(_ title: String, _ selector: Selector, enabled: Bool = true) {
            let item = menu.addItem(withTitle: title, action: selector, keyEquivalent: "")
            item.target = self; item.isEnabled = enabled
        }
        action("Set loss marker here (M)", #selector(setMarker))
        if let marker {
            lane.addJump(to: menu, title: "Jump to loss marker · " + gameTime(marker, precise: true), frame: marker)
            action("Loss breakdown…", #selector(showLosses), enabled: model.history != nil)
            action("Clear loss marker", #selector(clearMarker))
        }
        menu.addItem(.separator())
        action("Configure milestones…", #selector(configure))
        if model.marks.isEmpty {
            menu.addItem(withTitle: status.isEmpty ? "No selected milestones reached" : status, action: nil, keyEquivalent: "").isEnabled = false
        } else {
            let list = NSMenu(title: "Jump to milestone")
            for mark in model.marks { lane.addJump(to: list, title: lane.caption(mark), frame: mark.frame) }
            menu.addItem(withTitle: "Jump to milestone", action: nil, keyEquivalent: "").submenu = list
        }
    }

    @objc private func configure() {
        guard let window = button.window, settings == nil else { return }
        let editor = ReplayMilestoneSettings(model: model)
        settings = editor
        editor.present(on: window) { [weak self] saved in
            guard let self else { return }
            if let saved { self.model.save(saved); self.lane.marks = self.model.marks }
            self.settings = nil
        }
    }

    @objc private func showLosses() {
        guard let marker, let window = button.window, window.attachedSheet == nil else { return }
        let alert = NSAlert()
        alert.messageText = "Losses since " + gameTime(marker, precise: true)
        let details = reports.map { $0.player.name + "\n" + $0.description }.joined(separator: "\n\n")
        alert.informativeText = frame < marker ? "The playhead is before the marker." : "Through \(gameTime(frame, precise: true))\n\n" + details
        alert.addButton(withTitle: "Done")
        alert.beginSheetModal(for: window)
    }
}
