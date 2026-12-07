import AppKit

@main
enum BrowserApp {
    static func main() {
        let app = NSApplication.shared
        let delegate = BrowserDelegate()
        app.delegate = delegate
        app.setActivationPolicy(.regular)
        withExtendedLifetime(delegate) { app.run() }
    }
}
