import AppKit

func frameAtUserInput(_ text: String, lastFrame: Int) -> Int? {
    let input = text.trimmingCharacters(in: .whitespacesAndNewlines)
    func digits(_ s: Substring) -> Bool { !s.isEmpty && s.utf8.allSatisfy { (48...57).contains($0) } }
    let parts = input.split(separator:":",omittingEmptySubsequences:false)
    if parts.count == 1, digits(parts[0]), let frame = Int(parts[0]), frame <= lastFrame { return frame }
    guard parts.count == 2, digits(parts[0]), let minutes = Int(parts[0]) else { return nil }
    let seconds = parts[1].split(separator:".",omittingEmptySubsequences:false)
    guard (1...2).contains(seconds.count), digits(seconds[0]), seconds[0].count <= 2,
          let whole = Int(seconds[0]), whole < 60 else { return nil }
    var fraction = 0
    if seconds.count == 2 {
        let tail = seconds[1]
        guard (1...3).contains(tail.count), digits(tail), let n = Int(tail) else { return nil }
        fraction = n * [1_000,100,10,1][tail.count]
    }
    let (base,overflow) = minutes.multipliedReportingOverflow(by:60_000)
    let (ms,extraOverflow) = base.addingReportingOverflow(whole * 1_000 + fraction)
    guard !overflow, !extraOverflow else { return nil }
    let frame = ms / 42 + (ms % 42 >= 21 ? 1 : 0)
    return frame <= lastFrame ? frame : nil
}

final class ReplayJump: NSObject, NSTextFieldDelegate {
    private let alert = NSAlert()
    private let field = NSTextField()
    private let preview = NSTextField(labelWithString:"")
    private let end: Int
    init(current: Int, end: Int) {
        self.end = end
        super.init()
        alert.messageText = "Go to Time or Frame"
        alert.informativeText = "Enter a frame number or a game time such as 4:30.000. Times seek to the nearest frame."
        alert.addButton(withTitle:"Go")
        alert.addButton(withTitle:"Cancel")
        field.stringValue = String(current)
        field.delegate = self
        field.setAccessibilityIdentifier("Jump target")
        let container = NSStackView(views:[field,preview])
        container.orientation = .vertical
        container.alignment = .leading
        container.spacing = 6
        container.frame = NSRect(x:0,y:0,width:310,height:50)
        field.widthAnchor.constraint(equalTo:container.widthAnchor).isActive = true
        preview.font = .monospacedDigitSystemFont(ofSize:11,weight:.regular)
        alert.accessoryView = container
        validate()
    }
    func controlTextDidChange(_ obj: Notification) { validate() }
    private func validate() {
        let target = frameAtUserInput(field.stringValue,lastFrame:end)
        alert.buttons[0].isEnabled = target != nil
        preview.stringValue = target.map { "Frame \($0) / \(end)     ·     \(gameTime($0,precise:true))" }
            ?? "Enter a frame from 0 to \(end) or a time through \(gameTime(end,precise:true))."
        preview.textColor = target == nil ? .systemRed : .secondaryLabelColor
    }
    func present(on window: NSWindow, completion: @escaping (Int?) -> Void) {
        alert.window.initialFirstResponder = field
        alert.beginSheetModal(for:window) { [self] response in
            completion(response == .alertFirstButtonReturn ? frameAtUserInput(field.stringValue,lastFrame:end) : nil)
        }
        field.selectText(nil)
    }
}
