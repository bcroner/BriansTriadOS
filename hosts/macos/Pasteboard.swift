import AppKit

/// Used by both the app and the guest agent.
enum Pasteboard {
    /// Text on the clipboard, unless the app that put it there marked it as secret (password
    /// managers do) or as temporary.
    static func shareableText() -> String? {
        let board = NSPasteboard.general
        let types = board.types?.map(\.rawValue) ?? []
        if types.contains("org.nspasteboard.ConcealedType") || types.contains("org.nspasteboard.TransientType") { return nil }
        guard let text = board.string(forType: .string), !text.isEmpty else { return nil }
        return text
    }
}

/// One end of the clipboard stream (core/clipboard_wire.hpp) on a connected socket.
final class ClipboardStream {
    private let fd: Int32
    private let decoder = triad_clip_decoder_new()
    private let writes = DispatchQueue(label: "triados.clipboard.write")
    private var source: DispatchSourceRead?
    private let lock = NSLock()
    private var received: String?
    private var sequence: UInt64 = 0
    private var ended = false

    /// `onClose` is called once, on the main queue. The stream owns neither fd nor its lifetime.
    init(fd: Int32, onClose: @escaping () -> Void) {
        self.fd = fd
        var on: Int32 = 1
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, socklen_t(MemoryLayout<Int32>.size))
        let s = DispatchSource.makeReadSource(fileDescriptor: fd, queue: DispatchQueue(label: "triados.clipboard.read"))
        s.setEventHandler { [weak self] in
            guard let self else { return }
            var buffer = [UInt8](repeating: 0, count: 65536)
            let n = read(fd, &buffer, buffer.count)
            guard n > 0, triad_clip_decoder_feed(self.decoder, buffer, n) else {
                if n < 0 && (errno == EINTR || errno == EAGAIN) { return }
                self.close()
                return
            }
            while let p = triad_clip_decoder_next(self.decoder) {
                self.lock.withLock { self.received = String(cString: p) }
                triad_free(p)
            }
        }
        s.setCancelHandler { DispatchQueue.main.async(execute: onClose) }
        source = s
        s.resume()
    }
    deinit {
        source?.cancel()
        triad_clip_decoder_free(decoder)
    }
    func close() { source?.cancel() }
    func take() -> String? { lock.withLock { defer { received = nil }; return received } }

    func send(_ text: String) {
        writes.async { [weak self] in
            guard let self, !self.ended else { return }
            self.sequence += 1
            var length = 0
            guard let bytes = triad_clip_encode(text, self.sequence, &length) else { return }
            defer { triad_free(bytes) }
            var sent = 0
            while sent < length {
                let n = write(self.fd, bytes + sent, length - sent)
                if n > 0 { sent += n; continue }
                if n < 0 && errno == EINTR { continue }
                if n < 0 && errno == EAGAIN { usleep(2000); continue }
                self.ended = true
                self.close()
                return
            }
        }
    }
}
