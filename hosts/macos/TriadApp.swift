import SwiftUI
import UniformTypeIdentifiers
import Virtualization

@MainActor
protocol Guest: AnyObject {
    var os: GuestOS { get }
    var view: NSView { get }
    var state: GuestState { get }
    var message: String { get }
    var onChange: () -> Void { get set }
    func start()
    func stop()
    func forceStop()
}

@MainActor
final class Workspace: ObservableObject {
    static let shared = Workspace()
    @Published var active = GuestOS.linux
    @Published var alert: String?
    let guests: [GuestOS: Guest]
    let mac: AppleGuest
    private let clipboard = ClipboardHub()
    private var monitor: Any?

    private init() {
        mac = AppleGuest(.macos, clipboard: clipboard)
        guests = [.linux: AppleGuest(.linux, clipboard: clipboard), .macos: mac, .win11: QemuGuest(clipboard: clipboard)]
        for g in guests.values { g.onChange = { [weak self] in self?.objectWillChange.send() } }
    }

    func launch() {
        do { try Settings.provision() } catch { alert = error.localizedDescription }
        installGuestTools()
        clipboard.start()
        // Ahead of the guest's own view, so switching works while a guest has the keyboard.
        monitor = NSEvent.addLocalMonitorForEvents(matching: .keyDown) { [weak self] e in
            MainActor.assumeIsolated { self?.hotkey(e) ?? false } ? nil : e
        }
        let wanted = Settings.get("autostart").split(separator: ",").map(String.init)
        for os in GuestOS.allCases where wanted.contains(os.rawValue) && Settings.get("\(os.rawValue).enabled") == "on" && isSetUp(os) {
            guests[os]!.start()
        }
    }

    /// Do not boot an empty disk at launch just to show a firmware screen.
    func isSetUp(_ os: GuestOS) -> Bool {
        if os == .macos { return !mac.needsInstall }
        if !Settings.get("\(os.rawValue).install_iso").isEmpty { return true }
        let used = try? Settings.disk(os).resourceValues(forKeys: [.totalFileAllocatedSizeKey]).totalFileAllocatedSize
        return (used ?? 0) > 1 << 20
    }

    private func hotkey(_ e: NSEvent) -> Bool {
        let mods = e.modifierFlags.intersection([.option, .control, .command, .shift])
        if e.keyCode == 48, mods.subtracting(.shift) == .option { cycle(mods.contains(.shift) ? -1 : 1); return true }
        let fkeys: [UInt16: GuestOS] = [122: .linux, 120: .macos, 99: .win11], digits: [UInt16: GuestOS] = [18: .linux, 19: .macos, 20: .win11]
        if mods == .option, let os = fkeys[e.keyCode] { active = os; return true }
        if mods == [.control, .option], let os = digits[e.keyCode] { active = os; return true }
        return false
    }
    func cycle(_ step: Int) {
        let all = GuestOS.allCases
        active = all[(all.firstIndex(of: active)! + step + all.count) % all.count]
    }

    func chooseInstaller(_ os: GuestOS) {
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [UTType(filenameExtension: "iso") ?? .diskImage, .diskImage]
        panel.message = "Choose an ARM64 installer ISO for \(os.title)"
        guard panel.runModal() == .OK, let url = panel.url else { return }
        do {
            try Settings.set("\(os.rawValue).install_iso", url.path)
            guests[os]!.start()
        } catch { alert = error.localizedDescription }
    }
    func eject(_ os: GuestOS) {
        do {
            try Settings.set("\(os.rawValue).install_iso", "")
            alert = "The installer will be gone the next time \(os.title) starts."
        } catch { alert = error.localizedDescription }
    }

    /// Puts the clipboard helper for macOS guests where the guest can reach it.
    private func installGuestTools() {
        guard let from = Bundle.main.url(forResource: "GuestTools", withExtension: nil) else { return }
        let to = Settings.shared.appendingPathComponent("TriadOS Guest Tools")
        try? FileManager.default.removeItem(at: to)
        try? FileManager.default.copyItem(at: from, to: to)
    }

    var anyRunning: Bool { guests.values.contains { $0.state != .stopped && $0.state != .failed } }
}

struct GuestScreen: NSViewRepresentable {
    let view: NSView
    func makeNSView(context: Context) -> NSView { NSView() }
    func updateNSView(_ box: NSView, context: Context) {
        guard view.superview !== box else { return }
        box.subviews.forEach { $0.removeFromSuperview() }
        view.frame = box.bounds
        view.autoresizingMask = [.width, .height]
        box.addSubview(view)
        DispatchQueue.main.async { view.window?.makeFirstResponder(view) }
    }
}

struct WorkspaceView: View {
    @ObservedObject var ws = Workspace.shared
    private var guest: Guest { ws.guests[ws.active]! }

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 6) {
                ForEach(GuestOS.allCases) { tab($0) }
                Spacer()
                Text("⌥Tab").font(.caption).foregroundStyle(.secondary)
                Menu("Guest") { GuestCommands(ws: ws) }.fixedSize()
            }
            .padding(8)
            .background(.bar)
            ZStack {
                Color.black
                if shown { GuestScreen(view: guest.view) } else { placeholder }
            }
        }
        .frame(minWidth: 800, minHeight: 560)
        .alert("BriansTriadOS", isPresented: Binding(get: { ws.alert != nil }, set: { if !$0 { ws.alert = nil } })) {
            Button("OK") {}
        } message: { Text(ws.alert ?? "") }
    }

    private var shown: Bool { [.running, .stopping, .starting].contains(guest.state) }

    private func tab(_ os: GuestOS) -> some View {
        Button { ws.active = os } label: {
            HStack(spacing: 7) {
                Circle().fill(color(ws.guests[os]!.state)).frame(width: 8, height: 8)
                Text(os.title).fontWeight(ws.active == os ? .semibold : .regular)
            }
            .padding(.horizontal, 14).padding(.vertical, 6)
            .background(ws.active == os ? Color.accentColor.opacity(0.22) : .clear, in: RoundedRectangle(cornerRadius: 7))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel("\(os.title), \(label(ws.guests[os]!.state))")
    }
    private func color(_ s: GuestState) -> Color {
        switch s {
        case .running: return .green
        case .starting, .stopping, .installing: return .orange
        case .failed: return .red
        case .stopped: return .gray
        }
    }
    private func label(_ s: GuestState) -> String {
        switch s {
        case .running: return "running"
        case .starting: return "starting"
        case .stopping: return "shutting down"
        case .installing: return "installing"
        case .failed: return "failed"
        case .stopped: return "not running"
        }
    }

    private var placeholder: some View {
        VStack(spacing: 14) {
            Text(guest.os.title).font(.largeTitle.bold())
            if !guest.message.isEmpty { Text(guest.message).multilineTextAlignment(.center).frame(maxWidth: 520).textSelection(.enabled) }
            if case .installing(let f) = guest.state {
                ProgressView(value: f).frame(width: 320)
                Text("\(Int(f * 100))%").monospacedDigit()
            } else if guest.os == .macos && ws.mac.needsInstall {
                Button("Install macOS…") { ws.mac.installMacOS() }.controlSize(.large)
            } else {
                HStack {
                    Button("Start") { guest.start() }.controlSize(.large).keyboardShortcut(.defaultAction)
                    if guest.os != .macos { Button("Install from ISO…") { ws.chooseInstaller(guest.os) }.controlSize(.large) }
                }
            }
        }
        .foregroundStyle(.white).padding(30).environment(\.colorScheme, .dark)
    }
}

struct GuestCommands: View {
    @ObservedObject var ws: Workspace
    var body: some View {
        let g = ws.guests[ws.active]!
        let off = g.state == .stopped || g.state == .failed
        Button("Start \(g.os.title)") { g.start() }.disabled(!off)
        Button("Shut Down \(g.os.title)") { g.stop() }.disabled(g.state != .running)
        Button("Force \(g.os.title) Off") { g.forceStop() }.disabled(![.running, .stopping].contains(g.state))
        Divider()
        if g.os == .macos {
            Button("Install macOS…") { ws.mac.installMacOS() }.disabled(!off || !ws.mac.needsInstall)
        } else {
            Button("Install from ISO…") { ws.chooseInstaller(g.os) }.disabled(!off)
            Button("Eject Installer") { ws.eject(g.os) }.disabled(Settings.get("\(g.os.rawValue).install_iso").isEmpty)
        }
        Divider()
        Button("Open Shared Folder") { NSWorkspace.shared.open(Settings.shared) }
        Button("Show Virtual Machines") { NSWorkspace.shared.open(Settings.storage) }
    }
}

@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    func applicationDidFinishLaunching(_ n: Notification) {
        signal(SIGPIPE, SIG_IGN)
        if CommandLine.arguments.contains("--self-test") { Task { await selfTest() } } else { Workspace.shared.launch() }
    }
    func applicationShouldTerminateAfterLastWindowClosed(_ s: NSApplication) -> Bool { true }

    func applicationShouldTerminate(_ app: NSApplication) -> NSApplication.TerminateReply {
        let ws = Workspace.shared
        guard ws.anyRunning else { return .terminateNow }
        let ask = NSAlert()
        ask.messageText = "Shut down the running guests and quit?"
        ask.informativeText = "Each one gets a minute to shut down, then it is switched off."
        ask.addButton(withTitle: "Shut Down and Quit")
        ask.addButton(withTitle: "Cancel")
        guard ask.runModal() == .alertFirstButtonReturn else { return .terminateCancel }
        ws.guests.values.forEach { $0.stop() }
        let deadline = Date().addingTimeInterval(60)
        var forced = false
        let t = Timer(timeInterval: 0.25, repeats: true) { t in
            MainActor.assumeIsolated {
                if Date() > deadline, !forced { forced = true; ws.guests.values.forEach { $0.forceStop() } }
                if !ws.anyRunning || Date() > deadline.addingTimeInterval(10) { t.invalidate(); app.reply(toApplicationShouldTerminate: true) }
            }
        }
        RunLoop.main.add(t, forMode: .common)
        return .terminateLater
    }
}

/// Starts a real virtual machine from the disk made by tests/mac_boot_disk.sh to prove that
/// signing, entitlements and hardware setup are right. Run it with TRIADOS_STORAGE_DIR and TRIADOS_SHARED_DIR pointing at scratch folders.
@MainActor
private func selfTest() async {
    func finish(_ m: String, _ code: Int32) -> Never { print(m); exit(code) }
    guard ProcessInfo.processInfo.environment["TRIADOS_STORAGE_DIR"] != nil else { finish("set TRIADOS_STORAGE_DIR first", 2) }
    do {
        try Settings.set("linux.ram_mb", "1024")
        try Settings.set("linux.vcpus", "1")
        try Settings.provision()
        let g = AppleGuest(.linux, clipboard: ClipboardHub())
        let c = try g.makeConfiguration()
        guard VZVirtualMachine.isSupported else { finish("ok: configuration built; this machine cannot run virtual machines", 0) }
        try c.validate()
        g.start()
        for _ in 0..<100 where g.state == .starting { try await Task.sleep(nanoseconds: 100_000_000) }
        guard g.state == .running else { finish("FAILED to start: \(g.message)", 1) }
        try await Task.sleep(nanoseconds: 5_000_000_000)
        guard g.state == .running else { finish("FAILED to keep running: \(g.message)", 1) }
        g.forceStop()
        for _ in 0..<100 where g.state != .stopped { try await Task.sleep(nanoseconds: 100_000_000) }
        finish(g.state == .stopped ? "ok: a virtual machine started, ran and stopped" : "FAILED to stop", g.state == .stopped ? 0 : 1)
    } catch { finish("FAILED: \(error.localizedDescription) \((error as NSError).localizedFailureReason ?? "")", 1) }
}

@main
struct BriansTriadOSApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) private var delegate
    var body: some Scene {
        Window("BriansTriadOS", id: "workspace") { WorkspaceView() }
            .defaultSize(width: 1280, height: 850)
            .commands { CommandMenu("Guest") { GuestCommands(ws: Workspace.shared) } }
    }
}
