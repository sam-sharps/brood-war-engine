import AppKit

enum StarCraftInstallation {
    private static let preference = "StarCraftInstallationPath"

    /// Finder can present the game folder, its Data directory, or the nested application.
    static func root(containing selection: URL) -> URL? {
        let files = FileManager.default
        var folder = selection.standardizedFileURL.resolvingSymlinksInPath()
        while folder.path != "/" && !folder.path.isEmpty {
            let marker = folder.appendingPathComponent(".build.info")
            let archive = folder.appendingPathComponent("Data/data")
            if files.isReadableFile(atPath: marker.path),
               (try? archive.resourceValues(forKeys: [.isDirectoryKey]))?.isDirectory == true {
                let installedGame = folder.appendingPathComponent("x86_64/StarCraft.app")
                let sc1Index = folder.appendingPathComponent("Data/s1")
                if [installedGame, sc1Index].contains(where: {
                    (try? $0.resourceValues(forKeys: [.isDirectoryKey]))?.isDirectory == true
                }) {
                    return folder
                }
            }
            folder.deleteLastPathComponent()
        }
        return nil
    }

    static func remember(_ selected: URL, in preferences: UserDefaults = .standard) -> URL? {
        guard let folder = root(containing: selected) else { return nil }
        preferences.set(folder, forKey: preference)
        return folder
    }

    static func current(in preferences: UserDefaults = .standard) -> URL? {
        let saved = preferences.url(forKey: preference)
        let system = URL(fileURLWithPath: "/Applications/StarCraft", isDirectory: true)
        let user = FileManager.default.homeDirectoryForCurrentUser
            .appendingPathComponent("Applications/StarCraft", isDirectory: true)
        for candidate in [saved, system, user].compactMap({ $0 }) {
            if let folder = root(containing: candidate) { return folder }
        }
        return NSWorkspace.shared.urlForApplication(withBundleIdentifier: "com.blizzard.Starcraft")
            .flatMap(root(containing:))
    }

    static func choose() -> URL? {
        let panel = NSOpenPanel()
        panel.title = "Choose StarCraft Installation"
        panel.message = "Select the StarCraft folder installed by Battle.net. Replay Browser reads game art directly from this installation."
        panel.prompt = "Use Installation"
        panel.canChooseDirectories = true
        panel.canChooseFiles = false
        panel.treatsFilePackagesAsDirectories = true
        panel.allowsMultipleSelection = false
        panel.directoryURL = current()?.deletingLastPathComponent() ?? URL(fileURLWithPath: "/Applications")
        while panel.runModal() == .OK, let selection = panel.url {
            if let folder = remember(selection) { return folder }
            let alert = NSAlert()
            alert.messageText = "Couldn't find StarCraft in this folder"
            alert.informativeText = "Select the StarCraft installation containing the Data folder. If the game is still downloading, finish installing it in Battle.net."
            alert.addButton(withTitle: "Choose Again")
            alert.addButton(withTitle: "Cancel")
            if alert.runModal() != .alertFirstButtonReturn { return nil }
        }
        return nil
    }
}
