import AppKit
import UniformTypeIdentifiers

private func label(_ value: String = "", size: CGFloat = 13, weight: NSFont.Weight = .regular,
                   color: NSColor = .labelColor) -> NSTextField {
    let field = NSTextField(labelWithString: value)
    field.font = .systemFont(ofSize: size, weight: weight)
    field.textColor = color
    field.lineBreakMode = .byTruncatingTail
    field.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
    return field
}
private func stack(_ children: [NSView], vertical: Bool = false, spacing: CGFloat = 8) -> NSStackView {
    let s = NSStackView(views: children)
    s.orientation = vertical ? .vertical : .horizontal
    s.alignment = vertical ? .leading : .centerY
    s.spacing = spacing
    s.translatesAutoresizingMaskIntoConstraints = false
    return s
}
private func flexibleSpace() -> NSView {
    let v = NSView()
    v.setContentHuggingPriority(.init(1), for: .horizontal)
    v.setContentCompressionResistancePriority(.init(1), for: .horizontal)
    return v
}
private func separator() -> NSBox {
    let b = NSBox()
    b.boxType = .separator
    return b
}
private func button(_ title: String, _ symbol: String? = nil) -> NSButton {
    let b = NSButton(title: title, target: nil, action: nil)
    b.bezelStyle = .rounded
    if let symbol {
        b.image = NSImage(systemSymbolName: symbol, accessibilityDescription: title)
        b.imagePosition = .imageOnly
    }
    b.setAccessibilityLabel(title)
    b.toolTip = title
    return b
}
private func identify(_ view: NSView, _ title: String) {
    view.setAccessibilityLabel(title)
    view.setAccessibilityIdentifier(title)
}

private final class WindowBackground: NSView {
    weak var immersiveField: MapViewport?

    override func hitTest(_ point: NSPoint) -> NSView? {
        let hit = super.hitTest(point)
        guard let field = immersiveField, let hit else { return hit }
        // Keep the transparent space between controls available for selection and panning.
        var ancestor: NSView? = hit
        while let view = ancestor {
            if view === field || view is MapOverview { return hit }
            if view is NSControl && !(view is NSTextField) { return hit }
            ancestor = view.superview
        }
        return field
    }

    override func draw(_ dirtyRect: NSRect) {
        NSColor.windowBackgroundColor.setFill()
        dirtyRect.intersection(bounds).fill()
    }
}

final class ReplayWindow: NSObject {
    private static let fieldHelp = "Drag a group. Shift-click to add or remove. Double-click for units of the same type. Use arrows or full-screen edges to pan."
    let window: NSWindow
    private let resources: URL
    private var source: URL?
    private var session: ReplaySession?
    private var indexSession: ReplaySession?
    let timeline = ReplayTimeline()
    private(set) var info: ReplayInfo?
    private(set) var latest: RenderedView?
    private var wantedFrame = 0
    private var camera = CGPoint.zero
    private var zoom: CGFloat = 1
    private var fittingMap = false
    private var generation = 0
    private var lastRequest: ViewRequest?
    private var busy = false
    private var autoCenter = false
    private var selected = Set<Int>()
    private var visionOwner = -1
    private var recordedOwner = -1
    private var startingBases = [Int: CGPoint]()
    private var groups = [Int: Set<Int>]()
    private var cameraLocations = [UInt16: CGPoint]()
    private var lastGroup: (number: Int, time: TimeInterval)?
    private let vision = NSPopUpButton(frame: .zero, pullsDown: false)
    private let recorded = NSPopUpButton(frame: .zero, pullsDown: false)
    private let bases = NSPopUpButton(frame: .zero, pullsDown: true)
    private let observerHUD = ReplayObserverHUD()
    private let selectionPanel = ReplaySelection(frame: .zero)
    private var timer: Timer?
    private var playbackStart = 0.0
    private var playbackFrame = 0
    private let speedValues: [Double] = [0.25, 0.5, 1, 2, 4, 8]
    private let titleText = label("Replay Browser", size: 21, weight: .semibold)
    private let subtitle = label("Brood War replays", size: 12, color: .secondaryLabelColor)
    private let openButton = button("Open Replay…")
    private let exitFullScreen = button("Exit Full Screen (⌘F)", "arrow.down.right.and.arrow.up.left")
    private let status = label("Drop a replay here or open a file.", size: 14)
    private let spinner = NSProgressIndicator()
    private let viewport = MapViewport()
    private let overview = MapOverview()
    private let deck = NSView()
    private let root = WindowBackground()
    private var windowedLayout = [NSLayoutConstraint]()
    private var fullScreenLayout = [NSLayoutConstraint]()
    private var separators = [NSView]()
    private var overlayPlates = [NSView]()
    private var selectionPlate: NSView?
    private var immersive = false
    private let playButton = button("Play", "play.fill")
    private let back = button("Previous frame", "backward.frame.fill")
    private let next = button("Next frame", "forward.frame.fill")
    private var jump: ReplayJump?
    private let jumpButton = button("Go to Time or Frame…", "timer")
    private let speed = NSPopUpButton(frame: .zero, pullsDown: false)
    private let slider = NSSlider(value: 0, minValue: 0, maxValue: 1, target: nil, action: nil)
    private let time = label("0:00.000", size: 16, weight: .medium)
    private let frameLabel = label("", size: 11, color: .secondaryLabelColor)
    private let duration = label("", size: 12, color: .secondaryLabelColor)

    init(resources: URL) {
        self.resources = resources
        window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 1110, height: 740),
                          styleMask: [.titled,.closable,.miniaturizable,.resizable], backing: .buffered, defer: false)
        super.init()
        window.title = "Replay Browser"
        window.minSize = NSSize(width: 810,height: 585)
        window.isReleasedWhenClosed = false
        window.collectionBehavior.insert(.fullScreenPrimary)
        window.appearance = NSAppearance(named: .darkAqua)
        window.setFrameAutosaveName("ReplayBrowserWindow")
        build()
        enablePlayback(false)
    }

    private func wire(_ b: NSButton, _ action: Selector) { b.target = self; b.action = action }

    @discardableResult private func overlayPlate(behind view: NSView,
                                                horizontal: CGFloat = 8, vertical: CGFloat = 5) -> NSView {
        let plate = NSView()
        plate.translatesAutoresizingMaskIntoConstraints = false
        plate.wantsLayer = true
        plate.layer?.cornerRadius = 7
        plate.layer?.backgroundColor = NSColor(srgbRed: 0.045, green: 0.06, blue: 0.07, alpha: 0.62).cgColor
        plate.layer?.borderWidth = 1
        plate.layer?.borderColor = NSColor.white.withAlphaComponent(0.19).cgColor
        plate.isHidden = true
        root.addSubview(plate, positioned: .above, relativeTo: viewport)
        NSLayoutConstraint.activate([
            plate.leadingAnchor.constraint(equalTo: view.leadingAnchor, constant: -horizontal),
            plate.trailingAnchor.constraint(equalTo: view.trailingAnchor, constant: horizontal),
            plate.topAnchor.constraint(equalTo: view.topAnchor, constant: -vertical),
            plate.bottomAnchor.constraint(equalTo: view.bottomAnchor, constant: vertical)
        ])
        overlayPlates.append(plate)
        return plate
    }

    private func build() {
        window.contentView = root
        let heading = stack([titleText,subtitle],vertical:true,spacing:3)
        exitFullScreen.target = window
        exitFullScreen.action = #selector(NSWindow.toggleFullScreen(_:))
        exitFullScreen.isHidden = true
        let actions = stack([observerHUD.toggleButton, openButton, exitFullScreen])
        let header = stack([heading,flexibleSpace(),actions])
        wire(openButton, #selector(chooseReplay))
        identify(openButton, "Open Replay")
        viewport.translatesAutoresizingMaskIntoConstraints = false
        identify(viewport, "Game view")
        viewport.toolTip = Self.fieldHelp
        viewport.setAccessibilityElement(true)
        viewport.setAccessibilityRole(.image)
        viewport.select = { [weak self] ids in self?.select(ids) }
        viewport.pan = { [weak self] dx,dy in self?.moveCamera(dx:dx, dy:dy) }
        viewport.zoom = { [weak self] factor in self?.changeZoom(factor) }
        viewport.keyboard = { [weak self] e in self?.handleKey(e) ?? false }
        viewport.resize = { [weak self] in self?.scheduleView() }
        let statusBar = stack([spinner,status])
        status.textColor = .white
        status.lineBreakMode = .byWordWrapping
        status.maximumNumberOfLines = 8
        status.alignment = .center
        identify(status, "Replay status")
        spinner.style = .spinning
        spinner.controlSize = .small
        spinner.isDisplayedWhenStopped = false
        spinner.isHidden = true
        viewport.addSubview(statusBar)
        NSLayoutConstraint.activate([
            statusBar.centerXAnchor.constraint(equalTo: viewport.centerXAnchor),
            statusBar.centerYAnchor.constraint(equalTo: viewport.centerYAnchor),
            statusBar.widthAnchor.constraint(lessThanOrEqualTo: viewport.widthAnchor, constant: -48)
        ])
        let headerLine = separator(), footerLine = separator()
        for item in [viewport,header,headerLine,deck,footerLine] { root.addSubview(item); item.translatesAutoresizingMaskIntoConstraints = false }
        observerHUD.availableUnitPins = { [weak self] in
            guard let model = self?.timeline.model, model.info != nil else { return [] }
            return model.unitChoices.filter { $0 < 106 }.map(model.unitName)
        }
        observerHUD.install(in: viewport)
        let lossPanel = timeline.losses
        observerHUD.reserveSpace(for: lossPanel)
        viewport.addSubview(lossPanel)
        lossPanel.translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            lossPanel.leadingAnchor.constraint(equalTo: observerHUD.leadingAnchor, constant: 12),
            lossPanel.bottomAnchor.constraint(equalTo: observerHUD.bottomAnchor, constant: -6),
            lossPanel.widthAnchor.constraint(lessThanOrEqualTo: observerHUD.widthAnchor, multiplier: 0.57)
        ])
        separators = [headerLine, footerLine]
        makeDeck()

        time.font = .monospacedDigitSystemFont(ofSize: 16, weight: .medium)
        time.alignment = .right
        frameLabel.font = .monospacedDigitSystemFont(ofSize: 11, weight: .regular)
        frameLabel.alignment = .right
        duration.font = .monospacedDigitSystemFont(ofSize: 12, weight: .regular)
        identify(time, "Game time")
        identify(frameLabel, "Rendered frame")
        identify(slider, "Replay timeline")
        identify(speed, "Playback speed")
        slider.isContinuous = true
        slider.target = self
        slider.action = #selector(timelineChanged)
        speed.addItems(withTitles:["¼×","½×","1×","2×","4×","8×"])
        speed.selectItem(at: 2)
        speed.target = self
        speed.action = #selector(speedChanged)
        wire(jumpButton,#selector(showJump))
        jumpButton.toolTip = "Go to Time or Frame (⌘J)"
        wire(playButton,#selector(togglePlay))
        wire(back,#selector(previousFrame))
        wire(next,#selector(nextFrame))
        let readout = stack([time,frameLabel],vertical:true,spacing:2)
        readout.alignment = .trailing
        readout.widthAnchor.constraint(equalToConstant: 92).isActive = true
        timeline.lane.slider = slider
        timeline.seek = { [weak self] frame in self?.pause(); self?.seek(frame) }
        timeline.open(nil)
        let scrubber = stack([timeline.lane, slider], vertical: true, spacing: 0)
        slider.widthAnchor.constraint(equalTo: scrubber.widthAnchor).isActive = true
        timeline.lane.widthAnchor.constraint(equalTo: scrubber.widthAnchor).isActive = true
        let controls = stack([playButton,back,next,speed,jumpButton,timeline.button,scrubber,duration,readout],spacing:7)
        root.addSubview(controls)
        NSLayoutConstraint.activate([
            header.leadingAnchor.constraint(equalTo: root.leadingAnchor,constant:20), header.trailingAnchor.constraint(equalTo: root.trailingAnchor,constant:-18),
            header.heightAnchor.constraint(equalToConstant:46),
            headerLine.topAnchor.constraint(equalTo: header.bottomAnchor,constant:10), headerLine.leadingAnchor.constraint(equalTo:root.leadingAnchor),
            headerLine.trailingAnchor.constraint(equalTo:root.trailingAnchor),
            viewport.leadingAnchor.constraint(equalTo:root.leadingAnchor), viewport.trailingAnchor.constraint(equalTo:root.trailingAnchor),
            deck.leadingAnchor.constraint(equalTo:root.leadingAnchor), deck.trailingAnchor.constraint(equalTo:root.trailingAnchor),
            deck.heightAnchor.constraint(equalToConstant:148),
            footerLine.topAnchor.constraint(equalTo:deck.bottomAnchor),footerLine.leadingAnchor.constraint(equalTo:root.leadingAnchor),
            footerLine.trailingAnchor.constraint(equalTo:root.trailingAnchor), controls.topAnchor.constraint(equalTo:footerLine.bottomAnchor,constant:10),
            controls.bottomAnchor.constraint(equalTo:root.bottomAnchor,constant:-10), controls.heightAnchor.constraint(equalToConstant:41)
        ])
        windowedLayout += [
            header.topAnchor.constraint(equalTo: root.topAnchor,constant:12),
            viewport.topAnchor.constraint(equalTo:headerLine.bottomAnchor), deck.topAnchor.constraint(equalTo:viewport.bottomAnchor),
            observerHUD.topAnchor.constraint(equalTo:viewport.topAnchor), observerHUD.bottomAnchor.constraint(equalTo:viewport.bottomAnchor),
            controls.leadingAnchor.constraint(equalTo:root.leadingAnchor,constant:16), controls.trailingAnchor.constraint(equalTo:root.trailingAnchor,constant:-18)
        ]
        let timelineWidth = controls.widthAnchor.constraint(equalToConstant: 800)
        timelineWidth.priority = .defaultLow
        fullScreenLayout += [
            viewport.topAnchor.constraint(equalTo:root.topAnchor), viewport.bottomAnchor.constraint(equalTo:root.bottomAnchor),
            header.topAnchor.constraint(equalTo:root.safeAreaLayoutGuide.topAnchor,constant:10),
            observerHUD.topAnchor.constraint(equalTo:header.bottomAnchor), observerHUD.bottomAnchor.constraint(equalTo:deck.topAnchor),
            controls.centerXAnchor.constraint(equalTo:root.centerXAnchor), timelineWidth,
            controls.widthAnchor.constraint(lessThanOrEqualTo: root.widthAnchor, constant: -44)
        ]
        overlayPlate(behind: heading)
        overlayPlate(behind: actions)
        overlayPlate(behind: controls, horizontal: 10, vertical: 1)
        NSLayoutConstraint.activate(windowedLayout)
    }

    func setImmersiveLayout(_ enabled: Bool) {
        guard enabled != immersive else { return }
        immersive = enabled
        exitFullScreen.isHidden = !enabled
        viewport.toolTip = enabled ? nil : Self.fieldHelp
        NSLayoutConstraint.deactivate(enabled ? windowedLayout : fullScreenLayout)
        NSLayoutConstraint.activate(enabled ? fullScreenLayout : windowedLayout)
        for line in separators { line.isHidden = enabled }
        for plate in overlayPlates { plate.isHidden = !enabled }
        overview.alphaValue = enabled ? 0.84 : 1
        root.immersiveField = enabled ? viewport : nil
        updateSelection()
        root.layoutSubtreeIfNeeded()
        scheduleView()
    }

    private func makeDeck() {
        identify(overview, "Map overview")
        overview.toolTip = "Click or drag to move the camera"
        overview.setAccessibilityElement(true)
        overview.setAccessibilityRole(.image)
        overview.navigate = { [weak self] point in self?.center(on: point) }
        selectionPanel.pick = { [weak self] u, flags in
            guard let self else { return }
            if flags.contains(.control) {
                self.select(Set((self.latest?.units ?? []).filter {
                    self.selected.contains($0.id) && $0.owner == u.owner && $0.type == u.type
                }.map(\.id)))
            } else if flags.contains(.shift) {
                self.select(self.selected.subtracting([u.id]))
            } else { self.select([u.id]) }
        }
        func popup(_ button: NSPopUpButton, _ name: String, _ action: Selector) {
            identify(button, name)
            button.target = self
            button.action = action
            button.controlSize = .small
            button.font = .systemFont(ofSize: 12)
            button.widthAnchor.constraint(equalToConstant: 142).isActive = true
        }
        popup(vision, "Map vision", #selector(visionChanged))
        popup(recorded, "Follow selection", #selector(selectionChanged))
        popup(bases, "Go to base", #selector(focusPlayer))
        let smaller = button("Zoom out", "minus.magnifyingglass")
        let larger = button("Zoom in", "plus.magnifyingglass")
        let fit = button("Fit Map (⌘0)", "viewfinder")
        wire(fit, #selector(fitMap))
        wire(smaller, #selector(zoomOut)); wire(larger, #selector(zoomIn))
        for button in [smaller, larger, fit] { button.controlSize = .small }
        let zooms = stack([smaller, larger, fit], spacing: 4)
        let controls = NSGridView(views: [
            [label("Vision", size: 12), vision],
            [label("Selection", size: 12), recorded],
            [label("Camera", size: 12), bases],
            [label("Zoom", size: 12), zooms]
        ])
        controls.rowSpacing = 4
        controls.columnSpacing = 9
        controls.xPlacement = .leading
        let topLine = separator()
        separators.append(topLine)
        for part in [topLine, overview, selectionPanel, controls] as [NSView] {
            part.translatesAutoresizingMaskIntoConstraints = false
            deck.addSubview(part)
        }
        NSLayoutConstraint.activate([
            topLine.topAnchor.constraint(equalTo: deck.topAnchor), topLine.leadingAnchor.constraint(equalTo: deck.leadingAnchor),
            topLine.trailingAnchor.constraint(equalTo: deck.trailingAnchor),
            overview.leadingAnchor.constraint(equalTo: deck.leadingAnchor, constant: 14),
            overview.topAnchor.constraint(equalTo: deck.topAnchor, constant: 7), overview.bottomAnchor.constraint(equalTo: deck.bottomAnchor, constant: -7),
            overview.widthAnchor.constraint(equalTo: overview.heightAnchor),
            selectionPanel.leadingAnchor.constraint(equalTo: overview.trailingAnchor, constant: 22),
            selectionPanel.trailingAnchor.constraint(lessThanOrEqualTo: controls.leadingAnchor, constant: -18),
            selectionPanel.topAnchor.constraint(equalTo: deck.topAnchor), selectionPanel.bottomAnchor.constraint(equalTo: deck.bottomAnchor),
            controls.trailingAnchor.constraint(equalTo: deck.trailingAnchor, constant: -16), controls.centerYAnchor.constraint(equalTo: deck.centerYAnchor)
        ])
        windowedLayout.append(selectionPanel.trailingAnchor.constraint(equalTo: controls.leadingAnchor, constant: -18))
        let selectionWidth = selectionPanel.widthAnchor.constraint(equalToConstant: 340)
        selectionWidth.priority = .defaultHigh
        fullScreenLayout.append(selectionWidth)
        selectionPlate = overlayPlate(behind: selectionPanel, horizontal: 8, vertical: -3)
        overlayPlate(behind: controls)
        resetPerspectiveMenus([])
    }

    private func resetPerspectiveMenus(_ players: [ReplayPlayer]) {
        for (menu, title) in [(vision, "All players"), (recorded, "My selection"), (bases, "Go to base…")] {
            menu.removeAllItems()
            menu.addItem(withTitle: title)
            menu.lastItem?.tag = -1
            for p in players {
                let item = NSMenuItem(title: p.name, action: nil, keyEquivalent: "")
                item.tag = p.slot
                menu.menu?.addItem(item)
            }
            menu.selectItem(at: 0)
        }
    }

    private func enablePlayback(_ enabled: Bool) {
        for control: NSControl in [slider,playButton,back,next,speed,jumpButton,vision,recorded,bases] { control.isEnabled = enabled }
    }
    @objc func chooseReplay() {
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [UTType(filenameExtension: "rep") ?? .data]
        panel.allowsMultipleSelection = false
        panel.canChooseDirectories = false
        panel.beginSheetModal(for: window) { [weak self] response in
            if response == .OK, let url = panel.url { self?.open(url) }
        }
    }
    private func message(_ text: String, loading: Bool = false) {
        status.stringValue = text
        status.isHidden = text.isEmpty
        spinner.isHidden = !loading
        if loading { spinner.startAnimation(nil) } else { spinner.stopAnimation(nil) }
    }

    @objc func chooseInstallation() {
        if let install = StarCraftInstallation.choose(), let source { open(source, installation: install) }
    }

    func open(_ url: URL) {
        guard let install = StarCraftInstallation.current() ?? StarCraftInstallation.choose() else { return }
        open(url, installation: install)
    }

    private func open(_ url: URL, installation: URL) {
        closeSession()
        selectionPanel.art = nil
        info = nil; latest = nil; selected.removeAll(); lastRequest = nil; busy = false
        viewport.current = nil; viewport.image = nil; viewport.selected = []; overview.view = nil; overview.info = nil; overview.terrain = nil
        visionOwner = -1; recordedOwner = -1; groups.removeAll(); cameraLocations.removeAll(); startingBases.removeAll(); lastGroup = nil
        resetPerspectiveMenus([])
        observerHUD.update(players: [], economy: [])
        timeline.open(nil)
        updateSelection()
        time.stringValue = "0:00.000"; frameLabel.stringValue = ""; duration.stringValue = ""
        slider.doubleValue = 0; enablePlayback(false)
        source = url
        window.representedURL = url
        window.title = url.lastPathComponent
        titleText.stringValue = url.deletingPathExtension().lastPathComponent
        subtitle.stringValue = "Opening replay…"
        message("Loading the replay…",loading:true)
        let s = ReplaySession(resources: resources, installation: installation)
        session = s
        s.start(url, loadWireframes: true) { [weak self,weak s] result in
            guard let self, let s, self.session === s else { return }
            switch result {
            case .failure(let e): self.failed(e)
            case .success(let info): self.ready(info)
            }
        }
    }

    private func ready(_ meta: ReplayInfo) {
        guard meta.lastFrame >= 0, meta.width > 0, meta.height > 0 else { failed(ReplayFailure("The replay contains invalid map dimensions or duration.")); return }
        info = meta
        selectionPanel.art = meta.wireframes.map(ReplayWireframes.init(data:))
        titleText.stringValue = meta.map
        subtitle.stringValue = meta.players.map { "\($0.name) (\($0.race))" }.joined(separator:"    vs    ")
        overview.info = meta
        viewport.ownerColors = Dictionary(meta.players.map { ($0.slot,$0.displayColor) }, uniquingKeysWith: { first,_ in first })
        overview.ownerColors = viewport.ownerColors
        resetPerspectiveMenus(meta.players)
        wantedFrame = 0
        zoom = 1
        fittingMap = false
        if let first = meta.starts.first(where:{ $0.slot == meta.players.first?.slot }) ?? meta.starts.first { camera = CGPoint(x:first.x,y:first.y) }
        else { camera = CGPoint(x: meta.width/2,y: meta.height/2) }
        autoCenter = true
        slider.maxValue = Double(max(1,meta.lastFrame))
        duration.stringValue = gameTime(meta.lastFrame)
        slider.toolTip = "Seek anywhere in the replay"
        enablePlayback(true)
        window.makeFirstResponder(viewport)
        scheduleView()
        timeline.open(meta)
        if let source { indexTimeline(source) }
    }

    private func indexTimeline(_ url: URL) {
        guard let installation = session?.installation else { return }
        let worker = ReplaySession(resources: resources, installation: installation)
        indexSession = worker
        func finish(_ result: Result<ReplayHistory, Error>) {
            guard self.indexSession === worker else { return }
            self.indexSession = nil
            self.timeline.finish(result)
            worker.stop()
        }
        worker.start(url) { [weak self] result in
            guard let self, self.indexSession === worker else { return }
            switch result {
            case .success: worker.timeline(completion: finish)
            case .failure(let error): finish(.failure(error))
            }
        }
    }

    private func failed(_ error: Error) {
        pause()
        enablePlayback(false)
        let detail = error.localizedDescription
        if detail.contains("CascOpen") || detail.contains("CascRead") {
            message("Couldn't read StarCraft game data. Use File → Choose StarCraft Installation… or repair the installation in Battle.net.")
        } else {
            message(detail)
        }
        subtitle.stringValue = "Couldn’t display this replay"
        // The error must remain visible even when the previous frame was bright.
        viewport.image = nil
        closeSession()
    }

    func closeSession(completion: (() -> Void)? = nil) {
        pause(); observerHUD.close(); generation += 1
        let group = DispatchGroup()
        for worker in [session, indexSession].compactMap({ $0 }) {
            group.enter()
            worker.stop(immediately: true) { group.leave() }
        }
        session = nil; indexSession = nil
        if let completion { group.notify(queue: .main, execute: completion) }
    }

    private func desired() -> ViewRequest? {
        guard let info, viewport.bounds.width > 0, viewport.bounds.height > 0 else { return nil }
        let scale = fittingMap ? fitScale(info) : min(zoom, fitScale(info))
        let w = max(1,min(info.width,Int((viewport.bounds.width * scale).rounded())))
        let h = max(1,min(info.height,Int((viewport.bounds.height * scale).rounded())))
        let x = max(0,min(info.width-w,Int((camera.x-CGFloat(w)/2).rounded())))
        let y = max(0,min(info.height-h,Int((camera.y-CGFloat(h)/2).rounded())))
        camera = CGPoint(x: CGFloat(x)+CGFloat(w)/2, y: CGFloat(y)+CGFloat(h)/2)
        let sampleStep = max(1, Int(max(CGFloat(w)/viewport.bounds.width, CGFloat(h)/viewport.bounds.height).rounded(.down)))
        return ViewRequest(frame:wantedFrame,x:x,y:y,width:w,height:h,visionOwner:visionOwner,sampleStep:sampleStep)
    }
    private func scheduleView() {
        guard let s = session, !busy, let request = desired(), request != lastRequest else { return }
        let epoch = generation
        busy = true
        s.view(request) { [weak self] result in
            guard let self, epoch == self.generation else { return }
            self.busy = false
            switch result {
            case .failure(let error): self.failed(error)
            case .success(let (v,bitmap,terrain)):
                self.lastRequest = request
                self.latest = v
                self.viewport.current = v
                self.viewport.image = NSImage(cgImage:bitmap,size:v.bounds.size)
                if let terrain {
                    self.overview.terrain = NSImage(cgImage:terrain,size:NSSize(width:terrain.width,height:terrain.height))
                }
                self.overview.view = v
                if v.frame == 0 && v.visionOwner == -1 && self.startingBases.isEmpty {
                    for base in v.units where [106, 131, 132, 133, 154].contains(base.type) {
                        self.startingBases[base.owner] = base.point
                    }
                }
                self.message("")
                self.time.stringValue = gameTime(v.frame,precise:true)
                self.frameLabel.stringValue = "Frame \(v.frame)"
                self.viewport.setAccessibilityValue("Frame \(v.frame), camera at \(v.x), \(v.y)")
                self.observerHUD.update(players: self.info?.players ?? [], economy: v.players)
                self.timeline.update(frame: v.frame)
                self.applyRecordedSelection()
                self.updateSelection()
                if self.autoCenter, let slot = self.info?.players.first?.slot, let home = self.home(for:slot) {
                    self.camera = home
                }
                self.autoCenter = false
                self.scheduleView()
            }
        }
    }
    private func home(for slot:Int) -> CGPoint? {
        if let start = startingBases[slot] { return start }
        let units = latest?.units.filter { $0.owner == slot } ?? []
        return (units.first { [106,131,132,133,154].contains($0.type) } ?? units.first)?.point
    }
    @objc private func focusPlayer() {
        guard let slot = bases.selectedItem?.tag, slot >= 0 else { return }
        if let base = home(for: slot) { center(on: base) }
        else if let start = info?.starts.first(where: { $0.slot == slot }) { center(on: CGPoint(x: start.x, y: start.y)) }
    }
    @objc private func visionChanged() {
        visionOwner = vision.selectedItem?.tag ?? -1
        scheduleView()
        window.makeFirstResponder(viewport)
    }
    @objc private func selectionChanged() {
        recordedOwner = recorded.selectedItem?.tag ?? -1
        applyRecordedSelection()
        updateSelection()
        window.makeFirstResponder(viewport)
    }
    private func applyRecordedSelection() {
        guard recordedOwner >= 0, let latest else { return }
        selected = Set(latest.recordedSelections[String(recordedOwner)] ?? [])
        viewport.selected = selected
    }
    private func center(on p:CGPoint) { autoCenter = false; camera = p; scheduleView() }
    private func moveCamera(dx:CGFloat,dy:CGFloat) { center(on:CGPoint(x:camera.x+dx,y:camera.y+dy)) }
    private func fitScale(_ info: ReplayInfo) -> CGFloat {
        max(CGFloat(info.width) / viewport.bounds.width, CGFloat(info.height) / viewport.bounds.height)
    }
    private func changeZoom(_ factor:CGFloat) {
        guard let info, !viewport.bounds.isEmpty, factor.isFinite, factor > 0 else { return }
        let fit = fitScale(info)
        let from = fittingMap ? fit : min(fit, zoom)
        zoom = min(fit, max(0.4, from * factor))
        fittingMap = zoom >= fit
        scheduleView()
    }
    @objc func fitMap() { fittingMap = true; scheduleView() }
    @objc func zoomIn() { changeZoom(0.8) }
    @objc func zoomOut() { changeZoom(1.25) }
    private func select(_ ids: Set<Int>) {
        recordedOwner = -1
        recorded.selectItem(at: 0)
        selected = ids
        viewport.selected = ids
        updateSelection()
    }
    private func updateSelection() {
        let units = (latest?.units ?? []).filter { selected.contains($0.id) }
        selectionPanel.isHidden = immersive && units.isEmpty
        selectionPlate?.isHidden = !immersive || units.isEmpty
        selectionPanel.show(units: units, players: info?.players ?? [], economy: latest?.players ?? [])
    }

    func seek(_ frame:Int) {
        guard let info else { return }
        wantedFrame = max(0,min(info.lastFrame,frame))
        slider.doubleValue = Double(wantedFrame)
        scheduleView()
    }
    @objc func showJump() {
        guard let info, session != nil, jump == nil else { return }
        pause()
        let panel = ReplayJump(current:latest?.frame ?? wantedFrame,end:info.lastFrame)
        jump = panel
        panel.present(on:window) { [weak self] frame in
            guard let self else { return }
            self.jump = nil
            if let frame { self.seek(frame) }
            self.window.makeFirstResponder(self.viewport)
        }
    }
    @objc private func timelineChanged() { pause(); seek(Int(slider.doubleValue.rounded())) }
    @objc func previousFrame() { pause(); seek(wantedFrame-1) }
    @objc func nextFrame() { pause(); seek(wantedFrame+1) }
    @objc func speedChanged() { if timer != nil { resetPlaybackClock() } }
    private func resetPlaybackClock() { playbackStart = ProcessInfo.processInfo.systemUptime; playbackFrame = wantedFrame }
    private func pause() {
        timer?.invalidate(); timer = nil
        playButton.image = NSImage(systemSymbolName:"play.fill",accessibilityDescription:"Play")
        identify(playButton,"Play")
        playButton.toolTip = "Play (Space)"
    }
    @objc func togglePlay() {
        guard let info, session != nil else { return }
        if timer != nil { pause(); return }
        if wantedFrame == info.lastFrame { seek(0) }
        resetPlaybackClock()
        playButton.image = NSImage(systemSymbolName:"pause.fill",accessibilityDescription:"Pause")
        identify(playButton,"Pause")
        playButton.toolTip = "Pause (Space)"
        let t = Timer(timeInterval:1/24,repeats:true) { [weak self] _ in
            guard let self else { return }
            let elapsed = ProcessInfo.processInfo.systemUptime - self.playbackStart
            let f = self.playbackFrame + Int(elapsed * self.speedValues[self.speed.indexOfSelectedItem] / 0.042)
            self.seek(f)
            if f >= info.lastFrame { self.pause() }
        }
        timer = t
        RunLoop.main.add(t,forMode:.common)
    }
    func handleKey(_ e:NSEvent) -> Bool {
        if viewport.handleCameraKey(e) { return true }
        guard e.type == .keyDown else { return false }
        if [120, 99, 118].contains(e.keyCode), e.modifierFlags.intersection([.command,.control,.option]).isEmpty {
            if e.modifierFlags.contains(.shift) { cameraLocations[e.keyCode] = camera }
            else if let saved = cameraLocations[e.keyCode] { center(on: saved) }
            return true
        }
        if let value = e.charactersIgnoringModifiers, value.count == 1, let number = Int(value),
           !e.modifierFlags.contains(.command), !e.modifierFlags.contains(.option) {
            if e.isARepeat { return true }
            if e.modifierFlags.contains(.control) { groups[number] = selected; lastGroup = nil }
            else if e.modifierFlags.contains(.shift) {
                let old = groups[number] ?? []
                groups[number] = old.union(selected.subtracting(old).sorted().prefix(max(0, 12 - old.count)))
                lastGroup = nil
            } else if let ids = groups[number] {
                select(ids)
                if let last = lastGroup, last.number == number, e.timestamp - last.time <= NSEvent.doubleClickInterval,
                   let unit = latest?.units.first(where: { ids.contains($0.id) }) { center(on: unit.point) }
                lastGroup = (number, e.timestamp)
            }
            return true
        }
        if !e.modifierFlags.intersection([.command,.option,.control]).isEmpty { return false }
        switch e.keyCode {
        case 49: togglePlay()
        case 46: if !e.isARepeat { timeline.setMarker() }
        case 33: previousFrame()
        case 30: nextFrame()
        case 53: select([])
        default: return false
        }
        return true
    }
}
