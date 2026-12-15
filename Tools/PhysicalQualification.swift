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

enum ReportVerdict: String {
    case passed = "Test strict réussi. Rapport à transmettre pour vérification."
    case audio = "Test non validé. Des erreurs audio ou de lecture ont été détectées."
    case timing = "Aucune erreur audio détectée. Le test de temps réel a échoué."
    case invalid = "Test non validé. Vérifie le rapport et le journal."
}

// Reject duplicate keys instead of silently ignoring conflicting evidence.
func fields(_ text: Substring) -> [String: String]? {
    var values = [String: String]()
    for token in text.split(separator: " ") {
        let pair = token.split(separator: "=", omittingEmptySubsequences: false)
        guard pair.count == 2, !pair[0].isEmpty, !pair[1].isEmpty,
              values.updateValue(String(pair[1]), forKey: String(pair[0])) == nil else { return nil }
    }
    return values
}

let expectedBlocks = 1738 * 259  // Complete cycles, including the final release.
func multimicVerdict(_ text: String, _ code: Int32) -> ReportVerdict {
    let lines = text.split(whereSeparator: { $0.isNewline })
    let prefix = "MULTIMIC LONG "
    guard let summary = lines.first, summary.hasPrefix(prefix),
          let m = fields(summary.dropFirst(prefix.count)),
          m["seconds"] == "600", m["buffer"] == "64", m["host_rate"] == "48000",
          m["cache_slots"] == "12", m["warm_pages"] == "3", m["lookahead"] == "8192",
          m["sources"] == "448", m["repeats"] == "1738", m["callbacks"] == String(expectedBlocks),
          m["pcm_frames_checked"] == String(expectedBlocks * 64), m["pcm_bytes"] == "25713408",
          m["audio_seconds"] == "600.189", let wall = Double(m["wall_seconds"] ?? ""), wall.isFinite, wall >= 600,
          (Int(m["stem_reads"] ?? "") ?? 0) > 448 * 3, (Int(m["rss_samples"] ?? "") ?? 0) > 0
    else { return .invalid }

    let audio = ["underrun_voice_frames", "sampled_pcm_mismatches", "pcm_mismatch_frames",
                 "nonfinite_frames", "read_errors", "rejected_page_requests", "urgent_rejects"]
    let timing = ["deadline_misses", "wake_late_blocks", "completion_misses", "combined_only_misses",
                  "disk_priority_result", "scheduling_result"]
    guard (audio + timing).allSatisfy({ Int(m[$0] ?? "") != nil }),
          m["timer_ok"] == "0" || m["timer_ok"] == "1" else { return .invalid }
    guard audio.allSatisfy({ m[$0] == "0" }) else { return .audio }
    guard code == 0, lines.last == "MULTIMIC LONG FUNCTIONAL PASS" else { return .invalid }
    guard timing.allSatisfy({ m[$0] == "0" }), m["timer_ok"] == "1" else {
        return m["timing_gate"] == "OPEN" ? .timing : .invalid
    }
    return lines.count == 2 && m["timing_gate"] == "PASS" ? .passed : .invalid
}

func stereoVerdict(_ text: String, _ code: Int32, full: Bool) -> ReportVerdict {
    let lines = text.split(whereSeparator: { $0.isNewline }).map(String.init)
    guard code == 0, lines.last == "AUDIO AUDIT PASS",
          lines.contains(where: { $0.hasPrefix("PASS ") }),
          !lines.dropLast().contains(where: { $0.hasPrefix("AUDIO AUDIT ") || $0.hasPrefix("FAIL ") || $0.hasPrefix("ENDURANCE ABORTED") })
    else { return .invalid }
    let proof = "PASS 60 minute certification: paced large bank stability, nonzero finite PCM, zero underruns and deadline misses"
    let metrics = lines.filter { $0.hasPrefix("extended metrics: ") }
    if !full { return metrics.isEmpty && !lines.contains(proof) ? .passed : .invalid }
    let resources = lines.filter { $0.hasPrefix("native process resources: wall seconds=") }
    guard lines.contains(proof), lines.contains("PASS native audio audit scheduling policy accepted"),
          metrics.count == 1, let details = metrics.first,
          resources.count == 1, let usage = resources.first else { return .invalid }
    func metric(_ key: String, in line: String) -> String? {
        let parts = line.components(separatedBy: " " + key + "=")
        guard parts.count == 2, let value = parts.last?.split(separator: " ").first else { return nil }
        return String(value)
    }
    guard let blocks = metric("blocks", in: details), let count = Int(blocks), count >= 330000,
          metric("underruns", in: details) == "0", metric("deadline misses", in: details) == "0",
          let wall = Double(metric("wall seconds", in: usage) ?? ""), wall.isFinite, wall >= 3600,
          metric("nonzero blocks", in: usage) == blocks else { return .invalid }
    let pacing = lines.filter { $0.hasPrefix("audit pacing: ") }
    guard pacing.count == 1 else { return .invalid }
    return pacing.first == "audit pacing: late wakes beyond one block=0 peak late wake ns=0" ? .passed : .timing
}

func reportVerdict(_ folder: URL, _ code: Int32, multimic: Bool, full: Bool = true) -> ReportVerdict {
    let name = multimic ? "multimic-endurance.txt" : "audio-audit.txt"
    guard let text = try? String(contentsOf: folder.appendingPathComponent("rapport/" + name), encoding: .utf8)
    else { return .invalid }
    return multimic ? multimicVerdict(text, code) : stereoVerdict(text, code, full: full)
}

func verifyReportChecks() -> Bool {
    let short = "PASS check\nAUDIO AUDIT PASS\n"
    let main = """
    PASS native audio audit scheduling policy accepted
    PASS 60 minute certification: paced large bank stability, nonzero finite PCM, zero underruns and deadline misses
    audit pacing: late wakes beyond one block=0 peak late wake ns=0
    native process resources: wall seconds=3600.001 nonzero blocks=337500
    extended metrics: blocks=337500 underruns=0 deadline misses=0 decoded cache hits=1
    AUDIO AUDIT PASS
    """
    let profile = "MULTIMIC LONG seconds=600 buffer=64 host_rate=48000 cache_slots=12 lookahead=8192 warm_pages=3 sources=448 repeats=1738 "
        + "audio_seconds=600.189 wall_seconds=600.189 callbacks=450142 pcm_frames_checked=28809088 pcm_bytes=25713408 stem_reads=8566208 rss_samples=4000 "
        + "underrun_voice_frames=0 sampled_pcm_mismatches=0 pcm_mismatch_frames=0 nonfinite_frames=0 read_errors=0 rejected_page_requests=0 urgent_rejects=0 "
        + "deadline_misses=0 wake_late_blocks=0 completion_misses=0 combined_only_misses=0 disk_priority_result=0 scheduling_result=0 timer_ok=1 timing_gate=PASS"
    let good = profile + "\nMULTIMIC LONG FUNCTIONAL PASS\n"
    let invalid = [("buffer=64", "buffer=32"), ("host_rate=48000", "host_rate=96000"),
                   ("completion_misses=0", "completion_misses=1"), ("combined_only_misses=0", "combined_only_misses=1"),
                   ("nonfinite_frames=0", "nonfinite_frames=1"),
                   ("pcm_mismatch_frames=0", "pcm_mismatch_frames=1"), ("pcm_frames_checked=28809088", ""),
                   ("timer_ok=1", "timer_ok=0 timer_ok=1"), ("timing_gate=PASS", "timing_gate=OPEN")]
    let late = good.replacingOccurrences(of: "timing_gate=PASS", with: "timing_gate=OPEN")
                   .replacingOccurrences(of: "combined_only_misses=0", with: "combined_only_misses=1")
                   .replacingOccurrences(of: "completion_misses=0", with: "completion_misses=1")
    guard stereoVerdict(short, 0, full: false) == .passed, stereoVerdict(short, 0, full: true) == .invalid,
          stereoVerdict(main, 0, full: true) == .passed, stereoVerdict(main, 0, full: false) == .invalid,
          stereoVerdict(main.replacingOccurrences(of: "3600.001", with: "60.001"), 0, full: true) == .invalid,
          multimicVerdict(good, 0) == .passed, multimicVerdict(good, 1) == .invalid,
          multimicVerdict(profile, 0) == .invalid, multimicVerdict(good + good, 0) == .invalid,
          multimicVerdict(late, 0) == .timing,
          multimicVerdict(good.replacingOccurrences(of: "pcm_mismatch_frames=0", with: "pcm_mismatch_frames=1"), 1) == .audio
    else { return false }
    return invalid.allSatisfy { pair in multimicVerdict(good.replacingOccurrences(of: pair.0, with: pair.1), 0) != .passed }
}

func cleanWork(_ folder: URL) {
    for name in ["work", "multimic-long-fixture"] {
        let work = folder.appendingPathComponent("rapport/" + name, isDirectory: true)
        if FileManager.default.fileExists(atPath: work.path) {
            try? FileManager.default.removeItem(at: work)
        }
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
        let checks = verifyReportChecks()
        print(checks ? "REPORT CHECKS PASS" : "REPORT CHECKS FAIL")
        let ok = checks && p.terminationReason == .exit
            && reportVerdict(evidenceDirectory, p.terminationStatus, multimic: false, full: false) == .passed
            && reportVerdict(evidenceDirectory, p.terminationStatus, multimic: false) == .invalid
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
                let code: Int32 = finished.terminationReason == .exit ? finished.terminationStatus : -1
                DispatchQueue.main.async { self?.finished(code) }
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
        guard !cancelled, let folder = folder else { return }
        if runningMultimic {
            let file = folder.appendingPathComponent("rapport/multimic-progress.txt")
            let prefix = "MULTIMIC progress "
            guard let text = try? String(contentsOf: file, encoding: .utf8),
                  let line = text.split(whereSeparator: { $0.isNewline }).last, line.hasPrefix(prefix),
                  let values = fields(line.dropFirst(prefix.count)), values["total"] == String(expectedBlocks),
                  let count = Int(values["blocks"] ?? ""), (0...expectedBlocks).contains(count) else { return }
            let seconds = count * 64 / 48000
            statusLabel.stringValue = String(format: "Multi-mic  %02ld:%02ld / 10:00  —  %ld blocs", seconds / 60, seconds % 60, count)
            return
        }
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
        statusLabel.stringValue = cancelled ? "Test interrompu — non certifié."
            : reportVerdict(folder, code, multimic: runningMultimic).rawValue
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
