import AppKit
import Foundation

enum GuestOS: String, CaseIterable, Identifiable {
    case linux, macos, win11
    var id: String { rawValue }
    var title: String {
        switch self {
        case .linux: return "Linux"
        case .macos: return "macOS"
        case .win11: return "Windows 11 Pro"
        }
    }
}

enum GuestState: Equatable { case stopped, starting, running, stopping, installing(Double), failed }

struct GuestError: LocalizedError {
    let errorDescription: String?
    init(_ message: String) { errorDescription = message }
}

/// Settings shared with the `triados` command: ~/TriadOS_VMs/triados.conf.
enum Settings {
    static func take(_ p: UnsafeMutablePointer<CChar>?) -> String? {
        guard let p else { return nil }
        defer { triad_free(p) }
        return String(cString: p)
    }
    static func get(_ key: String) -> String { take(triad_config_get(key)) ?? "" }
    static func set(_ key: String, _ value: String) throws {
        if !triad_config_set(key, value) { throw GuestError("Could not save \(key) in \(storage.path)/triados.conf") }
    }
    static var storage: URL { URL(fileURLWithPath: take(triad_storage_dir()) ?? NSHomeDirectory() + "/TriadOS_VMs") }
    static var shared: URL { URL(fileURLWithPath: take(triad_shared_dir()) ?? NSHomeDirectory() + "/TriadShared") }
    static func folder(_ os: GuestOS) -> URL { storage.appendingPathComponent(os.rawValue) }
    static func disk(_ os: GuestOS) -> URL { URL(fileURLWithPath: take(triad_guest_disk(os.rawValue)) ?? "") }
    static func cpus(_ os: GuestOS) -> Int { Int(triad_guest_vcpus(os.rawValue)) }
    static func memory(_ os: GuestOS) -> UInt64 { triad_guest_ram_mb(os.rawValue) << 20 }
    static func provision() throws {
        if let problem = take(triad_provision()) { throw GuestError(problem) }
    }
}

/// Keeps one text clipboard between the Mac and its guests. Linux guests are not handled here:
/// Virtualization.framework shares the clipboard with spice-vdagent on its own.
@MainActor
final class ClipboardHub {
    private struct Peer { let send: (String) -> Void; let take: () -> String? }
    private var peers: [GuestOS: Peer] = [:]
    private var count = -1
    private var last = ""
    private var timer: Timer?

    func start() {
        timer = Timer.scheduledTimer(withTimeInterval: 0.4, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.tick() }
        }
    }
    func attach(_ os: GuestOS, send: @escaping (String) -> Void, take: @escaping () -> String?) {
        peers[os] = Peer(send: send, take: take)
        if !last.isEmpty { send(last) }
    }
    func detach(_ os: GuestOS) { peers[os] = nil }

    private func tick() {
        for (os, peer) in peers {
            guard let text = peer.take(), text != last else { continue }
            last = text
            NSPasteboard.general.clearContents()
            NSPasteboard.general.setString(text, forType: .string)
            count = NSPasteboard.general.changeCount
            for (other, p) in peers where other != os { p.send(text) }
        }
        guard !peers.isEmpty, NSPasteboard.general.changeCount != count else { return }
        count = NSPasteboard.general.changeCount
        guard let text = Pasteboard.shareableText(), text != last else { return }
        last = text
        for p in peers.values { p.send(text) }
    }
}
