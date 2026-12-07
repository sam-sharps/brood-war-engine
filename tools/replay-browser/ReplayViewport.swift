import AppKit

func playerColor(_ index: Int) -> NSColor {
    let colors = [0xf35c5a, 0x5b88ff, 0x42b5a2, 0xba77ee, 0xfc9349, 0xae7751, 0xf1f2ea, 0xffdc51,
                  0x64dd79, 0xefce6a, 0x649cc0, 0xafb2cf, 0xcc8aaa, 0x74b59e, 0x7d8389, 0xe3e7ea,
                  0xf2a4c5, 0xcca5ed, 0xbfc5a5, 0x804845, 0xbbd143, 0x78a0c2, 0xaaaeb1, 0xc6ac91]
    let value = colors.indices.contains(index) ? colors[index] : 0xa6aaaf
    return NSColor(srgbRed: CGFloat(value >> 16 & 255)/255, green: CGFloat(value >> 8 & 255)/255,
                   blue: CGFloat(value & 255)/255, alpha: 1)
}

private func fit(_ image: CGSize, in bounds: CGRect) -> CGRect {
    guard image.width > 0, image.height > 0 else { return .zero }
    let ratio = min(bounds.width / image.width, bounds.height / image.height)
    let w = image.width * ratio, h = image.height * ratio
    return CGRect(x: bounds.midX - w / 2, y: bounds.midY - h / 2, width: w, height: h)
}

final class MapViewport: NSView {
    var current: RenderedView? {
        didSet {
            needsDisplay = true
            if current == nil { cancelCameraMotion() }
            else if oldValue == nil { watchDisplayEdges() }
        }
    }
    var image: NSImage? { didSet { needsDisplay = true } }
    var selected: Set<Int> = [] { didSet { needsDisplay = true } }
    var ownerColors: [Int: NSColor] = [:]
    var select: ((Set<Int>) -> Void)?
    var pan: ((CGFloat, CGFloat) -> Void)?
    var zoom: ((CGFloat) -> Void)?
    var keyboard: ((NSEvent) -> Bool)?
    var resize: (() -> Void)?
    private var dragStart: CGPoint?
    private var dragWorldStart: CGPoint?
    private var dragEnd: CGPoint?
    private var panningFrom: CGPoint?
    private var heldArrows = Set<UInt16>()
    private var cameraTimer: Timer?
    private var lastCameraTick = 0.0
    private var pointerMonitor: Any?
    private var edgeWatch: Timer?
    private var trackingMenus = Set<ObjectIdentifier>()
    private static let windowStarts: [Notification.Name] = [
        NSWindow.didBecomeKeyNotification, NSWindow.didEnterFullScreenNotification, NSWindow.didEndSheetNotification
    ]
    private static let selectionLimit = 12
    private static let windowStops: [Notification.Name] = [
        NSWindow.didResignKeyNotification, NSWindow.willBeginSheetNotification,
        NSWindow.willExitFullScreenNotification, NSWindow.willCloseNotification
    ]
    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { true }
    private var imageRect: CGRect {
        guard let v = current else { return .zero }
        return fit(v.bounds.size, in: bounds)
    }
    private func toWorld(_ p: CGPoint) -> CGPoint? {
        let box = imageRect
        guard let v = current, box.width > 0, box.height > 0 else { return nil }
        return CGPoint(x: CGFloat(v.x) + (p.x-box.minX) * CGFloat(v.width) / box.width,
                       y: CGFloat(v.y) + (p.y-box.minY) * CGFloat(v.height) / box.height)
    }
    private func toView(_ rect: CGRect, _ world: CGRect, _ box: CGRect) -> CGRect {
        let s = box.width / world.width
        return CGRect(x: box.minX + (rect.minX-world.minX) * s, y: box.minY + (rect.minY-world.minY) * s,
                      width: rect.width * s, height: rect.height * s)
    }
    private func unit(at position: CGPoint) -> UnitRecord? {
        guard let view = current, view.bounds.contains(position) else { return nil }
        // A small worker in front of a building must remain selectable.
        return view.units.filter { $0.bounds.insetBy(dx: -3, dy: -3).contains(position) }.min {
            let a = $0.bounds.width * $0.bounds.height
            let b = $1.bounds.width * $1.bounds.height
            if a != b { return a < b }
            return hypot($0.point.x - position.x, $0.point.y - position.y)
                 < hypot($1.point.x - position.x, $1.point.y - position.y)
        }
    }

    // For groups over the game limit, retain current members first and take the
    // nearest candidates to the click or center of the selection box.
    private func selectGroup(_ candidates: [UnitRecord], near anchor: CGPoint, extending: Bool) {
        var ids = extending ? selected : []
        let sorted = candidates.sorted {
            let a = hypot($0.point.x - anchor.x, $0.point.y - anchor.y)
            let b = hypot($1.point.x - anchor.x, $1.point.y - anchor.y)
            return a == b ? $0.id < $1.id : a < b
        }
        for u in sorted {
            if ids.count >= Self.selectionLimit { break }
            ids.insert(u.id)
        }
        select?(ids)
    }

    private func selectAt(_ position: CGPoint, allOfType: Bool, extending: Bool) {
        guard let view = current else { return }
        guard let hit = unit(at: position) else {
            if !extending { select?([]) }
            return
        }
        if allOfType {
            let matches = view.units.filter {
                $0.type == hit.type && $0.owner == hit.owner && view.bounds.intersects($0.bounds)
            }
            selectGroup(matches, near: hit.point, extending: extending)
        } else if extending && selected.contains(hit.id) {
            select?(selected.subtracting([hit.id]))
        } else {
            selectGroup([hit], near: hit.point, extending: extending)
        }
    }
    private func drawSelection(_ unit: UnitRecord, footprint: CGRect) {
        let width = max(16, footprint.width * 1.1 + 4)
        let height = max(7, min(footprint.height * 0.52 + 3, width * 0.52))
        let base = CGRect(x: footprint.midX - width/2, y: footprint.maxY - height * 0.7,
                          width: width, height: height)
        let ring = NSBezierPath(ovalIn: base)
        NSColor.black.withAlphaComponent(0.85).setStroke()
        ring.lineWidth = 3.5
        ring.stroke()
        let team = ownerColors[unit.owner] ?? .white
        (team.blended(withFraction: 0.42, of: .white) ?? team).setStroke()
        ring.lineWidth = 1.6
        ring.stroke()

        let barWidth = min(66, max(16, width * 0.78))
        let bar = CGRect(x: (base.midX - barWidth/2).rounded(), y: (base.maxY + 2).rounded(),
                         width: barWidth.rounded(), height: 2)
        func fillBar(_ value: Int, _ maximum: Int, in rect: CGRect, color: NSColor) {
            guard maximum > 0 else { return }
            NSColor.black.withAlphaComponent(0.85).setFill()
            rect.insetBy(dx: -1, dy: -1).fill()
            var fill = rect
            fill.size.width *= min(1, max(0, CGFloat(value) / CGFloat(maximum)))
            color.setFill()
            fill.fill()
        }
        let fraction = CGFloat(unit.hp) / CGFloat(max(1, unit.maxHP))
        let healthColor: NSColor = fraction < 0.3 ? .systemRed : (fraction < 0.6 ? .systemYellow : .systemGreen)
        fillBar(unit.hp, unit.maxHP, in: bar, color: healthColor)
        if unit.maxShields > 0 {
            fillBar(unit.shields, unit.maxShields, in: bar.offsetBy(dx: 0, dy: 3), color: .systemCyan)
        }
    }

    override func draw(_ dirtyRect: NSRect) {
        NSColor(srgbRed: 0.07, green: 0.08, blue: 0.09, alpha: 1).setFill()
        dirtyRect.intersection(bounds).fill()
        let box = imageRect
        guard let view = current, let image else { return }
        NSGraphicsContext.saveGraphicsState()
        box.clip()
        NSGraphicsContext.current?.imageInterpolation = .none
        image.draw(in: box, from: .zero, operation: .copy, fraction: 1, respectFlipped: true, hints: nil)
        for unit in view.units where selected.contains(unit.id) && unit.bounds.intersects(view.bounds) {
            drawSelection(unit, footprint: toView(unit.bounds, view.bounds, box))
        }
        if let origin = dragWorldStart, let b = dragEnd {
            let a = toView(CGRect(origin: origin, size: .zero), view.bounds, box).origin
            let box = CGRect(x: min(a.x,b.x), y: min(a.y,b.y), width: abs(a.x-b.x), height: abs(a.y-b.y))
            NSColor.controlAccentColor.withAlphaComponent(0.25).setFill()
            box.fill()
            NSColor.white.setStroke()
            NSBezierPath(rect: box).stroke()
        }
        NSGraphicsContext.restoreGraphicsState()
    }
    private func point(_ e: NSEvent) -> CGPoint { convert(e.locationInWindow, from: nil) }
    override func mouseDown(with e: NSEvent) {
        window?.makeFirstResponder(self)
        let p = point(e)
        guard imageRect.contains(p) else { return }
        if e.modifierFlags.contains(.option) {
            panningFrom = p
        } else {
            dragStart = p
            dragWorldStart = toWorld(p)
            dragEnd = nil
        }
    }
    override func mouseDragged(with e: NSEvent) {
        let p = point(e)
        if let a = panningFrom, let view = current {
            let scale = view.bounds.width / max(1, imageRect.width)
            pan?((a.x-p.x)*scale, (a.y-p.y)*scale)
            panningFrom = p
        } else if let a = dragStart, dragEnd != nil || hypot(a.x-p.x, a.y-p.y) >= 4 {
            dragEnd = p
            needsDisplay = true
        }
    }
    override func mouseUp(with e: NSEvent) {
        defer {
            dragStart = nil
            dragWorldStart = nil
            dragEnd = nil
            panningFrom = nil
            needsDisplay = true
        }
        let p = point(e)
        guard let a = dragStart, let origin = dragWorldStart, let end = toWorld(p), let view = current else { return }
        let extending = e.modifierFlags.contains(.shift)
        if dragEnd == nil && hypot(a.x-p.x, a.y-p.y) < 4 {
            selectAt(origin, allOfType: e.clickCount >= 2 || e.modifierFlags.contains(.control), extending: extending)
        } else {
            let area = CGRect(x: min(origin.x, end.x), y: min(origin.y, end.y),
                              width: abs(end.x - origin.x) + 1, height: abs(end.y - origin.y) + 1)
            let hits = view.units.filter { area.intersects($0.bounds) && view.bounds.intersects($0.bounds) }
            let troops = hits.filter { !$0.isBuilding && !$0.isResource && $0.owner < 8 }
            let preferred = troops.isEmpty ? hits.filter { $0.isBuilding && !$0.isResource } : troops
            selectGroup(preferred.isEmpty ? hits : preferred,
                        near: CGPoint(x: area.midX, y: area.midY), extending: extending)
        }
    }
    override func rightMouseDown(with e: NSEvent) {
        // AppKit can deliver Control-click as a secondary-button event.
        if e.modifierFlags.contains(.control) { mouseDown(with: e) }
        else { panningFrom = point(e) }
    }
    override func rightMouseDragged(with e: NSEvent) { mouseDragged(with: e) }
    override func rightMouseUp(with e: NSEvent) {
        if dragStart != nil { mouseUp(with: e) }
        else { panningFrom = nil }
    }
    override func scrollWheel(with e: NSEvent) {
        guard let view = current else { super.scrollWheel(with: e); return }
        let scale = view.bounds.width / max(1, imageRect.width) * (e.hasPreciseScrollingDeltas ? 1 : 16)
        pan?(-e.scrollingDeltaX * scale, -e.scrollingDeltaY * scale)
    }
    override func magnify(with e: NSEvent) { zoom?(1 / max(0.2, 1 + e.magnification)) }
    override func keyDown(with e: NSEvent) {
        if !handleCameraKey(e) && keyboard?(e) != true { super.keyDown(with: e) }
    }
    override func keyUp(with e: NSEvent) {
        if !handleCameraKey(e) { super.keyUp(with: e) }
    }

    // The window's event monitor forwards arrow transitions even after a HUD control was clicked.
    func handleCameraKey(_ event: NSEvent) -> Bool {
        guard (123...126).contains(event.keyCode) else { return false }
        if event.type == .keyUp {
            guard heldArrows.remove(event.keyCode) != nil else { return false }
            refreshCameraMotion()
            return true
        }
        guard event.type == .keyDown, current != nil,
              event.modifierFlags.intersection([.option, .control, .command]).isEmpty else { return false }
        if heldArrows.insert(event.keyCode).inserted {
            refreshCameraMotion()
        }
        return true
    }

    // Map coordinates increase downwards. The narrow outer strip also works where the HUD
    // separates the playable area from the physical edge of the full-screen display.
    static func edgeDirection(at p: CGPoint, in area: CGRect, margin: CGFloat) -> CGVector {
        guard !area.isEmpty, p.x >= area.minX, p.x <= area.maxX,
              p.y >= area.minY, p.y <= area.maxY else { return .zero }
        func axis(_ p: CGFloat, _ low: CGFloat, _ high: CGFloat) -> CGFloat {
            if p - low < margin { return -1 }
            if high - p < margin { return 1 }
            return 0
        }
        return CGVector(dx: axis(p.x, area.minX, area.maxX), dy: axis(p.y, area.minY, area.maxY))
    }

    // Quartz y=0 can arrive as AppKit maxY, an outer coordinate CGRect.contains
    // excludes. At a shared boundary, prefer the adjacent screen owning that pixel.
    static func physicalEdge(at p: CGPoint, on frame: CGRect,
                             otherDisplays: @autoclosure () -> [CGRect]) -> CGVector {
        let edge = edgeDirection(at: p, in: frame, margin: 5)
        if edge != .zero, !frame.contains(p), otherDisplays().contains(where: { $0.contains(p) }) { return .zero }
        return edge
    }

    private func pointerDirection(in window: NSWindow) -> CGVector {
        guard window.styleMask.contains(.fullScreen), let screen = window.screen,
              NSEvent.pressedMouseButtons == 0, dragStart == nil, panningFrom == nil else { return .zero }
        let p = window.mouseLocationOutsideOfEventStream
        let screenPoint = window.convertPoint(toScreen: p)
        // The hidden menu/notch band may sit outside the actual NSWindow. Keep the
        // physical display edge active even there, and also accept the usable app edge.
        let frame = screen.frame
        let physical = Self.physicalEdge(at: screenPoint, on: frame,
                                         otherDisplays: NSScreen.screens.filter { $0 !== screen }.map(\.frame))
        if physical != .zero { return CGVector(dx: physical.dx, dy: -physical.dy) }
        guard frame.contains(screenPoint) else { return .zero }
        let inset = screen.safeAreaInsets
        let safe = CGRect(x: frame.minX + inset.left, y: frame.minY + inset.bottom,
                          width: frame.width - inset.left - inset.right,
                          height: frame.height - inset.top - inset.bottom)
        let appArea = safe.intersection(window.convertToScreen(window.contentLayoutRect))
        guard !appArea.isEmpty else { return .zero }
        var appPoint = screenPoint
        if appArea.width >= frame.width - inset.left - inset.right - 1 {
            appPoint.y = min(appPoint.y, appArea.maxY)
        }
        let appEdge = Self.edgeDirection(at: appPoint, in: appArea, margin: 5)
        if appEdge != .zero { return CGVector(dx: appEdge.dx, dy: -appEdge.dy) }
        guard let content = window.contentView,
              content.hitTest(content.superview?.convert(p, from: nil) ?? p) === self else { return .zero }
        return Self.edgeDirection(at: convert(p, from: nil), in: imageRect, margin: 12)
    }

    private func cameraDirection() -> CGVector {
        guard current != nil, let window, window.isKeyWindow, window.attachedSheet == nil,
              NSApp.modalWindow == nil, NSApp.isActive, trackingMenus.isEmpty else { return .zero }
        let edge = pointerDirection(in: window)
        let dx = (heldArrows.contains(124) ? 1 : 0) - (heldArrows.contains(123) ? 1 : 0)
        let dy = (heldArrows.contains(125) ? 1 : 0) - (heldArrows.contains(126) ? 1 : 0)
        let x = max(-1, min(1, CGFloat(dx) + edge.dx))
        let y = max(-1, min(1, CGFloat(dy) + edge.dy))
        let length = max(1, hypot(x, y))
        return CGVector(dx: x / length, dy: y / length)
    }

    private func advanceCamera(_ direction: CGVector, seconds: TimeInterval) {
        guard let view = current, imageRect.width > 0 else { return }
        let distance = 720 * CGFloat(seconds) * view.bounds.width / imageRect.width
        pan?(direction.dx * distance, direction.dy * distance)
    }

    private func refreshCameraMotion() {
        let direction = cameraDirection()
        guard direction != .zero else { stopCameraTimer(); return }
        guard cameraTimer == nil else { return }
        lastCameraTick = ProcessInfo.processInfo.systemUptime
        advanceCamera(direction, seconds: 1.0 / 60)
        let timer = Timer(timeInterval: 1.0 / 60, repeats: true) { [weak self] timer in
            guard let self else { timer.invalidate(); return }
            let next = self.cameraDirection()
            guard next != .zero else { self.stopCameraTimer(); return }
            let now = ProcessInfo.processInfo.systemUptime
            self.advanceCamera(next, seconds: min(now - self.lastCameraTick, 0.05))
            self.lastCameraTick = now
        }
        cameraTimer = timer
        RunLoop.main.add(timer, forMode: .common)
    }

    private func stopCameraTimer() {
        cameraTimer?.invalidate()
        cameraTimer = nil
    }

    @objc private func watchDisplayEdges() {
        guard edgeWatch == nil, current != nil, let window, window.styleMask.contains(.fullScreen),
              window.isKeyWindow, NSApp.isActive, window.attachedSheet == nil, trackingMenus.isEmpty else { return }
        // AppKit sends no mouseMoved to this window when the pointer jumps directly
        // onto the notch band. Poll lightly at rest; the normal pan timer runs at 60 Hz.
        let timer = Timer(timeInterval: 1.0 / 12, repeats: true) { [weak self] timer in
            guard let self else { timer.invalidate(); return }
            if self.cameraTimer == nil { self.refreshCameraMotion() }
        }
        edgeWatch = timer
        RunLoop.main.add(timer, forMode: .common)
        refreshCameraMotion()
    }

    @objc private func menuBegan(_ notification: Notification) {
        guard let menu = notification.object as? NSMenu else { return }
        trackingMenus.insert(ObjectIdentifier(menu))
        cancelCameraMotion()
    }
    @objc private func menuEnded(_ notification: Notification) {
        guard let menu = notification.object as? NSMenu else { return }
        trackingMenus.remove(ObjectIdentifier(menu))
        watchDisplayEdges()
    }

    @objc private func cancelCameraMotion() {
        edgeWatch?.invalidate()
        edgeWatch = nil
        heldArrows.removeAll()
        stopCameraTimer()
        dragStart = nil
        dragWorldStart = nil
        dragEnd = nil
        panningFrom = nil
        needsDisplay = true
    }

    override func viewWillMove(toWindow newWindow: NSWindow?) {
        if let pointerMonitor { NSEvent.removeMonitor(pointerMonitor); self.pointerMonitor = nil }
        if let window {
            for name in Self.windowStarts + Self.windowStops {
                NotificationCenter.default.removeObserver(self, name: name, object: window)
            }
            for name in [NSApplication.didResignActiveNotification, NSApplication.didBecomeActiveNotification] {
                NotificationCenter.default.removeObserver(self, name: name, object: NSApp)
            }
            for name in [NSMenu.didBeginTrackingNotification, NSMenu.didEndTrackingNotification] {
                NotificationCenter.default.removeObserver(self, name: name, object: nil)
            }
            trackingMenus.removeAll()
        }
        cancelCameraMotion()
        super.viewWillMove(toWindow: newWindow)
    }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        guard let window else { return }
        window.acceptsMouseMovedEvents = true
        NotificationCenter.default.addObserver(self, selector: #selector(cancelCameraMotion),
                                               name: NSApplication.didResignActiveNotification, object: NSApp)
        NotificationCenter.default.addObserver(self, selector: #selector(watchDisplayEdges),
                                               name: NSApplication.didBecomeActiveNotification, object: NSApp)
        NotificationCenter.default.addObserver(self, selector: #selector(menuBegan(_:)), name: NSMenu.didBeginTrackingNotification, object: nil)
        NotificationCenter.default.addObserver(self, selector: #selector(menuEnded(_:)), name: NSMenu.didEndTrackingNotification, object: nil)
        for name in Self.windowStops {
            NotificationCenter.default.addObserver(self, selector: #selector(cancelCameraMotion), name: name, object: window)
        }
        for name in Self.windowStarts {
            NotificationCenter.default.addObserver(self, selector: #selector(watchDisplayEdges), name: name, object: window)
        }
        watchDisplayEdges()
        pointerMonitor = NSEvent.addLocalMonitorForEvents(matching: [.mouseMoved, .leftMouseUp, .rightMouseUp]) { [weak self] event in
            if let self, let own = self.window, event.window === own && own.styleMask.contains(.fullScreen) {
                self.refreshCameraMotion()
            }
            return event
        }
    }

    deinit {
        if let pointerMonitor { NSEvent.removeMonitor(pointerMonitor) }
        edgeWatch?.invalidate()
        cameraTimer?.invalidate()
    }
    override func setFrameSize(_ size: NSSize) { super.setFrameSize(size); resize?() }
}

final class MapOverview: NSView {
    var info: ReplayInfo? { didSet { needsDisplay = true } }
    var view: RenderedView? { didSet { needsDisplay = true } }
    var terrain: NSImage? { didSet { needsDisplay = true } }
    var ownerColors: [Int: NSColor] = [:]
    var navigate: ((CGPoint) -> Void)?
    override var isFlipped: Bool { true }
    private var mapRect: CGRect {
        guard let info else { return .zero }
        return fit(CGSize(width: info.width, height: info.height), in: bounds.insetBy(dx: 1,dy: 1))
    }
    override func draw(_ rect: NSRect) {
        NSColor(srgbRed: 0.08, green: 0.1, blue: 0.11, alpha: 1).setFill()
        rect.intersection(bounds).fill()
        guard let info else { return }
        let box = mapRect
        NSGraphicsContext.saveGraphicsState()
        box.clip()
        NSGraphicsContext.current?.imageInterpolation = .none
        terrain?.draw(in: box, from: .zero, operation: .sourceOver, fraction: 0.8, respectFlipped: true, hints: nil)
        let scale = box.width / CGFloat(info.width)
        if let view {
            for u in view.units {
                let rect = CGRect(x: box.minX + CGFloat(u.x) * scale - 1,
                                  y: box.minY + CGFloat(u.y) * scale - 1, width: 2.5, height: 2.5)
                (ownerColors[u.owner] ?? .lightGray.withAlphaComponent(0.5)).setFill()
                rect.fill()
            }
            let camera = CGRect(x: box.minX + CGFloat(view.x) * scale, y: box.minY + CGFloat(view.y) * scale,
                                width: CGFloat(view.width) * scale, height: CGFloat(view.height) * scale)
            let path = NSBezierPath(rect: camera.insetBy(dx: 1, dy: 1))
            NSColor.black.setStroke()
            path.lineWidth = 3
            path.stroke()
            NSColor.white.setStroke()
            path.lineWidth = 1.5
            path.stroke()
        }
        NSGraphicsContext.restoreGraphicsState()
    }
    override func mouseDown(with e: NSEvent) {
        let p = convert(e.locationInWindow, from: nil)
        guard let info, !mapRect.isEmpty else { return }
        let sx = max(0,min(1,(p.x-mapRect.minX)/mapRect.width))
        let sy = max(0,min(1,(p.y-mapRect.minY)/mapRect.height))
        navigate?(CGPoint(x: sx * CGFloat(info.width), y: sy * CGFloat(info.height)))
    }
    override func mouseDragged(with e: NSEvent) { mouseDown(with: e) }
}
