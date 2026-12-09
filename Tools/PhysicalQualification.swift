import Cocoa
import Foundation

// Local-only launcher for the unmodified strict audio audit.
enum QualificationError: LocalizedError {
    case missingWorker, insufficientSpace, missingReport
    var errorDescription: String? {
        switch self {
        case .missingWorker: return "Exécutable de qualification introuvable."
        case .insufficientSpace: return "Il faut au moins 5 Go libres pour la banque temporaire."
        case .missingReport: return "Rapport final absent."
        }
    }
}

func makeRunFolder() throws -> URL {
    let fm = FileManager.default
    let base = try fm.url(for: .applicationSupportDirectory, in: .userDomainMask,
                          appropriateFor: nil, create: true)
        .appendingPathComponent("Liberty Music Software", isDirectory: true)
        .appendingPathComponent("Qualification La Batterie", isDirectory: true)
    try fm.createDirectory(at: base, withIntermediateDirectories: true)
    let capacity = try base.resourceValues(forKeys: [.volumeAvailableCapacityKey]).volumeAvailableCapacity ?? 0
    guard capacity >= 5_000_000_000 else { throw QualificationError.insufficientSpace }
    let folder = base.appendingPathComponent("Run-" + UUID().uuidString, isDirectory: true)
    try fm.createDirectory(at: folder, withIntermediateDirectories: false)
    return folder
}

func makeProcess(folder: URL, full: Bool, multimic: Bool = false) throws -> (Process, FileHandle) {
    guard let worker = Bundle.main.url(forResource: "LaBatterieVisualAudit", withExtension: nil),
          FileManager.default.isExecutableFile(atPath: worker.path) else {
        throw QualificationError.missingWorker
    }
    let log = folder.appendingPathComponent("journal.txt")
    try Data().write(to: log, options: .atomic)
    let handle = try FileHandle(forWritingTo: log)
    let p = Process()
    p.executableURL = worker
    p.currentDirectoryURL = folder
    // Do not depend on the working directory after native GUI initialization.
    let reportPath = folder.appendingPathComponent("rapport", isDirectory: true).path
    p.arguments = multimic
        ? ["--multimic-endurance", reportPath, "600", "64", "48000", "12"]
        : [reportPath, "--audio-only"]
    var env = ProcessInfo.processInfo.environment
    env.removeValue(forKey: "LB_HOST_ENGINE_TRACE")
    env.removeValue(forKey: "LB_HOST_PACED")
    if full { env["LB_EXTENDED_AUDIT"] = "1" }
    else { env.removeValue(forKey: "LB_EXTENDED_AUDIT") }
    p.environment = env
    p.standardOutput = handle
    p.standardError = handle
    let info = "Version: 0.3.5.14\nCommit: " + (Bundle.main.object(forInfoDictionaryKey: "LBSourceCommit") as? String ?? "inconnu")
        + "\nMode: " + (multimic ? "Multi-mic 600 secondes, 48 kHz, buffer 64, cache 12" : (full ? "60 minutes strictes" : "autotest court sans endurance"))
        + "\nSystème: " + ProcessInfo.processInfo.operatingSystemVersionString + "\n"
    try info.write(to: folder.appendingPathComponent("qualification.txt"), atomically: true, encoding: .utf8)
    return (p, handle)
}
func reportPassed(_ folder: URL, _ code: Int32, multimic: Bool = false) -> Bool {
    if multimic {
        guard code == 0,
              let report = try? String(contentsOf: folder.appendingPathComponent("rapport/multimic-endurance.txt"), encoding: .utf8)
        else { return false }
        let lines = report.split(whereSeparator: { $0.isNewline })
        return lines.contains(where: { $0.hasPrefix("MULTIMIC LONG seconds=600 ") && $0.contains(" cache_slots=12 ") && $0.hasSuffix(" timing_gate=PASS") })
            && lines.last == "MULTIMIC LONG FUNCTIONAL PASS"
    }
    guard code == 0,
          let report = try? String(contentsOf: folder.appendingPathComponent("rapport/audio-audit.txt"), encoding: .utf8)
    else { return false }
    return report.split(whereSeparator: { $0.isNewline }).last.map(String.init) == "AUDIO AUDIT PASS"
}
func cleanWork(_ folder: URL) {
    let work = folder.appendingPathComponent("rapport/work", isDirectory: true)
    if FileManager.default.fileExists(atPath: work.path) {
        try? FileManager.default.removeItem(at: work)
    }
}

// CI exercises the same child-process launch and report verification without
// pretending that an abbreviated smoke test is the physical 60-minute result.
func runSelfTest(evidenceDirectory: URL) -> Int32 {
    do {
        let fm = FileManager.default
        // Explicit CI-owned evidence directory. Keep report and child log even on failure.
        try fm.createDirectory(at: evidenceDirectory, withIntermediateDirectories: false)
        let (p, handle) = try makeProcess(folder: evidenceDirectory, full: false)
        do { try p.run() } catch { handle.closeFile(); throw error }
        p.waitUntilExit()
        handle.closeFile()
        let ok = p.terminationReason == .exit && reportPassed(evidenceDirectory, p.terminationStatus)
        print("PHYSICAL LAUNCHER CHILD: reason=\(p.terminationReason.rawValue) exit=\(p.terminationStatus)")
        let report = evidenceDirectory.appendingPathComponent("rapport/audio-audit.txt")
        let log = evidenceDirectory.appendingPathComponent("journal.txt")
        print("PHYSICAL LAUNCHER REPORT PRESENT: \(fm.fileExists(atPath: report.path))")
        if let text = try? String(contentsOf: report, encoding: .utf8) {
            for line in text.split(whereSeparator: { $0.isNewline }) where line.hasPrefix("FAIL ") || line.hasPrefix("AUDIO AUDIT ") {
                print(line)
            }
        }
        if !ok, let text = try? String(contentsOf: log, encoding: .utf8) {
            print("PHYSICAL LAUNCHER CHILD LOG (tail):")
            print(String(text.suffix(16000)))
        }
        cleanWork(evidenceDirectory)
        print(ok ? "PHYSICAL LAUNCHER SELF-TEST PASS" : "PHYSICAL LAUNCHER SELF-TEST FAIL")
        return ok ? 0 : 1
    } catch {
        fputs("PHYSICAL LAUNCHER SELF-TEST FAIL: \(error)\n", stderr)
        return 1
    }
}
if let index = CommandLine.arguments.firstIndex(of: "--self-test") {
    guard CommandLine.arguments.indices.contains(index + 1) else {
        fputs("PHYSICAL LAUNCHER SELF-TEST FAIL: evidence path missing\n", stderr)
        exit(1)
    }
    let evidence = URL(fileURLWithPath: CommandLine.arguments[index + 1], isDirectory: true)
    exit(runSelfTest(evidenceDirectory: evidence))
}

final class QualificationApp: NSObject, NSApplicationDelegate, NSWindowDelegate {
    private var window: NSWindow!
    private let titleLabel = NSTextField(labelWithString: "LA BATTERIE — Qualification Mac")
    private let descriptionLabel = NSTextField(wrappingLabelWithString: "Tests synthétiques stricts : moteur principal 60 minutes (48 kHz / 512 trames), ou multi-mic 10 minutes (448 sources, 48 kHz / 64 trames, cache 12 pages). Aucun son envoyé à l'interface audio. 5 Go libres nécessaires.")
    private let statusLabel = NSTextField(wrappingLabelWithString: "Prêt. Clique sur Démarrer la qualification.")
    private let progress = NSProgressIndicator()
    private let mode = NSPopUpButton()
    private var runningMultimic = false
    private lazy var startButton = NSButton(title: "Démarrer la qualification", target: self, action: #selector(start))
    private lazy var stopButton = NSButton(title: "Arrêter", target: self, action: #selector(stop))
    private lazy var reportButton = NSButton(title: "Ouvrir les rapports", target: self, action: #selector(showReport))
    private var process: Process?
    private var logHandle: FileHandle?
    private var folder: URL?
    private var timer: Timer?
    private var cancelled = false

    func applicationDidFinishLaunching(_ notification: Notification) {
        window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 580, height: 390),
                          styleMask: [.titled, .closable, .miniaturizable], backing: .buffered, defer: false)
        window.title = "Liberty Music Software"
        window.delegate = self
        window.isReleasedWhenClosed = false
        let view = NSView()
        window.contentView = view
        titleLabel.font = .boldSystemFont(ofSize: 22)
        titleLabel.textColor = .labelColor
        descriptionLabel.font = .systemFont(ofSize: 13)
        statusLabel.font = .monospacedSystemFont(ofSize: 12, weight: .regular)
        progress.style = .bar
        progress.isIndeterminate = true
        progress.isDisplayedWhenStopped = false
        startButton.bezelStyle = .rounded
        stopButton.bezelStyle = .rounded
        reportButton.bezelStyle = .rounded
        stopButton.isEnabled = false
        reportButton.isEnabled = false
        let buttons = NSStackView(views: [startButton, stopButton, reportButton])
        buttons.orientation = .horizontal
        buttons.spacing = 8
        mode.addItems(withTitles: ["Moteur principal — 60 minutes", "Multi-mic — 10 minutes / 64 trames"])
        let stack = NSStackView(views: [titleLabel, descriptionLabel, mode, progress, statusLabel, buttons])
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 16
        stack.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(stack)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: view.leadingAnchor, constant: 24),
            stack.trailingAnchor.constraint(equalTo: view.trailingAnchor, constant: -24),
            stack.topAnchor.constraint(equalTo: view.topAnchor, constant: 24),
            stack.bottomAnchor.constraint(lessThanOrEqualTo: view.bottomAnchor, constant: -24),
            descriptionLabel.widthAnchor.constraint(equalTo: stack.widthAnchor),
            statusLabel.widthAnchor.constraint(equalTo: stack.widthAnchor),
            progress.widthAnchor.constraint(equalTo: stack.widthAnchor)
        ])
        window.center()
        window.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
    }

    @objc private func start() {
        guard process == nil else { return }
        do {
            let output = try makeRunFolder()
            folder = output
            reportButton.isEnabled = true
            runningMultimic = mode.indexOfSelectedItem == 1
            let (child, handle) = try makeProcess(folder: output, full: true, multimic: runningMultimic)
            cancelled = false
            logHandle = handle
            process = child
            child.terminationHandler = { [weak self] finished in
                DispatchQueue.main.async { self?.finished(finished.terminationStatus) }
            }
            try child.run()
            startButton.isEnabled = false
            mode.isEnabled = false
            stopButton.isEnabled = true
            statusLabel.stringValue = runningMultimic ? "Multi-mic : préparation puis 10 minutes de test strict…" : "Préparation de la banque temporaire puis endurance stricte…"
            progress.startAnimation(nil)
            timer = Timer.scheduledTimer(withTimeInterval: 5, repeats: true) { [weak self] _ in self?.refresh() }
        } catch {
            logHandle?.closeFile()
            logHandle = nil
            process = nil
            statusLabel.stringValue = "Impossible de démarrer : " + error.localizedDescription
        }
    }
    private func refresh() {
        guard let folder = folder else { return }
        let file = folder.appendingPathComponent("rapport/audio-audit-progress.txt")
        if let text = try? String(contentsOf: file, encoding: .utf8),
           let line = text.split(separator: "\n").last(where: { $0.hasPrefix("ENDURANCE progress blocks=") }),
           let blocks = line.split(separator: " ").first(where: { $0.hasPrefix("blocks=") }),
           let count = Int(blocks.dropFirst(7)) {
            statusLabel.stringValue = "Endurance : \(min(60, count / 5625)) / 60 minutes audio — \(count) blocs."
        }
    }
    @objc private func stop() {
        guard let child = process, child.isRunning else { return }
        cancelled = true
        stopButton.isEnabled = false
        statusLabel.stringValue = "Arrêt demandé. Le test ne sera pas certifié."
        child.terminate()
    }
    private func finished(_ code: Int32) {
        timer?.invalidate()
        timer = nil
        logHandle?.closeFile()
        logHandle = nil
        process = nil
        progress.stopAnimation(nil)
        startButton.isEnabled = true
        mode.isEnabled = true
        stopButton.isEnabled = false
        guard let folder = folder else { return }
        let ok = !cancelled && reportPassed(folder, code, multimic: runningMultimic)
        statusLabel.stringValue = cancelled ? "Test interrompu — non certifié."
            : ok ? "Test strict réussi. Rapport à transmettre pour vérification."
            : "Test non validé. Consulte le rapport et le journal."
        cleanWork(folder)
    }
    @objc private func showReport() {
        if let folder = folder { NSWorkspace.shared.open(folder) }
    }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        if process != nil { statusLabel.stringValue = "Arrête le test ou laisse-le se terminer avant de fermer."; return false }
        return true
    }
    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        if process != nil { return .terminateCancel }
        return .terminateNow
    }
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
}
let app = NSApplication.shared
let delegate = QualificationApp()
app.delegate = delegate
app.setActivationPolicy(.regular)
app.run()
