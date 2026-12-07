import AppKit

final class BrowserDelegate: NSObject, NSApplicationDelegate, NSWindowDelegate {
    private let resources: URL
    private var documents: [ReplayWindow] = []

    init(resources: URL = Bundle.main.resourceURL ?? Bundle.main.bundleURL) {
        self.resources = resources
        super.init()
    }
    private var terminating = false
    private var keyMonitor: Any?
    private var active: ReplayWindow? {
        documents.first { $0.window === NSApp.keyWindow } ?? documents.last
    }
    private func newWindow() -> ReplayWindow {
        let w = ReplayWindow(resources: resources)
        w.window.delegate = self
        w.window.registerForDraggedTypes([.fileURL])
        documents.append(w)
        w.window.makeKeyAndOrderFront(nil)
        return w
    }
    func applicationWillFinishLaunching(_ notification: Notification) { installMenus() }
    func applicationDidFinishLaunching(_ notification: Notification) {
        keyMonitor = NSEvent.addLocalMonitorForEvents(matching: [.keyDown, .keyUp]) { [weak self] event in
            guard let doc = self?.active, doc.info != nil, doc.window === NSApp.keyWindow,
                  doc.window.attachedSheet == nil else { return event }
            return doc.handleKey(event) ? nil : event
        }
        let files = CommandLine.arguments.dropFirst().filter { !$0.hasPrefix("-") && URL(fileURLWithPath:$0).pathExtension.lowercased() == "rep" }
        if !files.isEmpty { open(files.map { URL(fileURLWithPath:$0) }) }
        if documents.isEmpty { _ = newWindow() }
        NSApp.activate(ignoringOtherApps:true)
    }
    func application(_ application: NSApplication, open urls: [URL]) { open(urls) }
    private func open(_ urls:[URL], replacing target: ReplayWindow? = nil) {
        for (index, url) in urls.enumerated() {
            if let existing = documents.first(where: { $0.window.representedURL?.standardizedFileURL == url.standardizedFileURL }) {
                existing.window.makeKeyAndOrderFront(nil); continue
            }
            let available = index == 0 ? target : nil
            let doc = available ?? documents.first { $0.window.representedURL == nil } ?? newWindow()
            doc.open(url)
            doc.window.makeKeyAndOrderFront(nil)
            NSDocumentController.shared.noteNewRecentDocumentURL(url)
        }
        NSApp.activate(ignoringOtherApps:true)
    }
    @objc private func chooseReplay() { (active ?? newWindow()).chooseReplay() }
    @objc private func chooseInstallation() { (active ?? newWindow()).chooseInstallation() }
    @objc private func jump() { active?.showJump() }
    @objc private func zoomIn() { active?.zoomIn() }
    @objc private func zoomOut() { active?.zoomOut() }
    @objc private func fitMap() { active?.fitMap() }
    @objc private func stepBack() { active?.previousFrame() }
    @objc private func stepForward() { active?.nextFrame() }
    @objc private func play() { active?.togglePlay() }
    @objc private func showControls() {
        guard let window = active?.window, window.attachedSheet == nil else { return }
        let help = NSAlert()
        help.messageText = "Replay controls"
        help.informativeText = """
        Press ⌘F to enter or leave full screen. Move with the arrows, trackpad, or minimap, or pan from an edge or corner in full screen. Pinch to zoom, or press ⌘0 to see the whole map.

        Drag to select a group. Shift-click to add or remove a unit. Double-click or Control-click to select its type. Click a wireframe to inspect one member.

        Control–number stores a group. Press its number to recall it or press twice to center. Shift–F2 through Shift–F4 saves camera locations.

        Use Vision for fog of war and Selection to watch a player’s recorded selections. Under Overlays, compare workers, army, income, production and spell readiness, or pin a unit count.

        Click a colored tick above the scrubber to jump to a milestone. Use Markers to choose unit or supply thresholds. Press M before a fight to see what each player loses.

        Space plays or pauses. [ and ] step a frame. ⌘J jumps to a time or frame.
        """
        help.addButton(withTitle: "Done")
        help.beginSheetModal(for: window)
    }
    private func installMenus() {
        let bar = NSMenu()
        func menu(_ name:String) -> NSMenu {
            let m = NSMenu(title:name)
            let holder = NSMenuItem()
            bar.addItem(holder); holder.submenu = m
            return m
        }
        func add(_ menu:NSMenu,_ title:String,_ action:Selector,_ key:String = "",_ target:AnyObject? = nil) {
            let item = menu.addItem(withTitle:title, action:action, keyEquivalent:key)
            item.target = target
        }
        let app = menu("Replay Browser")
        add(app,"About Replay Browser",#selector(NSApplication.orderFrontStandardAboutPanel(_:)),"",NSApp)
        app.addItem(.separator())
        add(app,"Hide Replay Browser",#selector(NSApplication.hide(_:)),"h",NSApp)
        add(app,"Quit Replay Browser",#selector(NSApplication.terminate(_:)),"q",NSApp)
        let file = menu("File")
        add(file,"Open Replay…",#selector(chooseReplay),"o",self)
        add(file,"Choose StarCraft Installation…",#selector(chooseInstallation),"",self)
        add(file,"Close",#selector(NSWindow.performClose(_:)),"w")
        let playback = menu("Playback")
        add(playback,"Go to Time or Frame…",#selector(jump),"j",self)
        add(playback,"Play / Pause",#selector(play),"",self)
        add(playback,"Previous Frame",#selector(stepBack),"[",self)
        add(playback,"Next Frame",#selector(stepForward),"]",self)
        let view = menu("View")
        add(view,"Zoom In",#selector(zoomIn),"=",self)
        add(view,"Zoom Out",#selector(zoomOut),"-",self)
        add(view,"Fit Map",#selector(fitMap),"0",self)
        add(view, "Enter Full Screen", #selector(NSWindow.toggleFullScreen(_:)), "f")
        // Keep the standard macOS shortcut available alongside the viewer shortcut.
        let standardFullScreen = view.addItem(withTitle: "Full Screen", action: #selector(NSWindow.toggleFullScreen(_:)), keyEquivalent: "f")
        standardFullScreen.keyEquivalentModifierMask = [.control, .command]
        standardFullScreen.isHidden = true
        standardFullScreen.allowsKeyEquivalentWhenHidden = true
        let window = menu("Window")
        add(window,"Minimize",#selector(NSWindow.performMiniaturize(_:)),"m")
        NSApp.windowsMenu = window
        let help = menu("Help")
        add(help, "Replay Controls", #selector(showControls), "?", self)
        NSApp.helpMenu = help
        NSApp.mainMenu = bar
    }
    func window(_ window: NSWindow, willUseFullScreenPresentationOptions proposed: NSApplication.PresentationOptions) -> NSApplication.PresentationOptions {
        // Auto-hide reveals system chrome when the pointer reaches the map edge.
        // AppKit scopes the requested hidden state to this native full-screen space.
        proposed.subtracting([.autoHideDock, .autoHideMenuBar, .autoHideToolbar])
            .union([.fullScreen, .hideDock, .hideMenuBar])
    }

    private func setImmersiveLayout(_ enabled: Bool, window: NSWindow?) {
        guard let window else { return }
        documents.first { $0.window === window }?.setImmersiveLayout(enabled)
    }

    func windowWillEnterFullScreen(_ notification: Notification) {
        setImmersiveLayout(true, window: notification.object as? NSWindow)
    }
    func windowDidExitFullScreen(_ notification: Notification) {
        setImmersiveLayout(false, window: notification.object as? NSWindow)
    }
    func windowDidFailToEnterFullScreen(_ window: NSWindow) {
        setImmersiveLayout(false, window: window)
    }
    func windowDidFailToExitFullScreen(_ window: NSWindow) {
        setImmersiveLayout(true, window: window)
    }
    func windowWillClose(_ notification: Notification) {
        guard let i = documents.firstIndex(where: { $0.window === notification.object as? NSWindow }) else { return }
        documents.remove(at:i).closeSession()
    }
    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows: Bool) -> Bool {
        if !hasVisibleWindows { _ = newWindow() }
        return true
    }
    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        guard !terminating, !documents.isEmpty else { return .terminateNow }
        terminating = true
        let group = DispatchGroup()
        for doc in documents { group.enter(); doc.closeSession { group.leave() } }
        group.notify(queue:.main) { sender.reply(toApplicationShouldTerminate:true) }
        return .terminateLater
    }
}

extension BrowserDelegate: NSDraggingDestination {
    // Finder and the Dock share open(_:replacing:); only an explicit window drop replaces that replay.
    private func droppedReplays(_ board: NSPasteboard) -> [URL] {
        let urls = board.readObjects(forClasses: [NSURL.self], options: [.urlReadingFileURLsOnly: true]) as? [URL] ?? []
        return urls.filter { url in
            guard url.isFileURL, url.pathExtension.lowercased() == "rep" else { return false }
            let resolved = url.resolvingSymlinksInPath()
            return (try? resolved.resourceValues(forKeys: [.isRegularFileKey]))?.isRegularFile == true
        }
    }

    func draggingEntered(_ sender: NSDraggingInfo) -> NSDragOperation {
        let valid = droppedReplays(sender.draggingPasteboard)
        guard !valid.isEmpty else { return [] }
        sender.numberOfValidItemsForDrop = valid.count
        let allowed = sender.draggingSourceOperationMask
        return [.copy, .link, .generic].first { allowed.contains($0) } ?? []
    }

    func prepareForDragOperation(_ sender: NSDraggingInfo) -> Bool {
        !draggingEntered(sender).isEmpty
    }

    func performDragOperation(_ sender: NSDraggingInfo) -> Bool {
        guard let window = sender.draggingDestinationWindow,
              let target = documents.first(where: { $0.window === window }) else { return false }
        let urls = droppedReplays(sender.draggingPasteboard)
        guard !urls.isEmpty else { return false }
        open(urls, replacing: target)
        return true
    }
}
