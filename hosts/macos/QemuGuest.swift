import AppKit

/// Windows 11, run by QEMU because Virtualization.framework has neither a TPM nor drivers that
/// Windows understands. The bundled `triados` command starts and supervises QEMU; this class
/// shows its screen.
@MainActor
final class QemuGuest: Guest {
    let os = GuestOS.win11
    let view: NSView
    var onChange: () -> Void = {}
    private(set) var state = GuestState.stopped { didSet { onChange() } }
    private(set) var message = ""
    private let screen = DisplayView()
    private let clipboard: ClipboardHub
    private var process: Process?
    private var output = Data()

    init(clipboard: ClipboardHub) {
        self.clipboard = clipboard
        view = screen
    }

    func start() {
        guard process == nil else { return }
        message = ""
        let p = Process()
        p.executableURL = Bundle.main.url(forAuxiliaryExecutable: "triados")
        p.arguments = ["up", "--headless", "--only", os.rawValue, "--exit-with-parent"]
        let pipe = Pipe()
        p.standardOutput = pipe
        p.standardError = pipe
        output = Data()
        pipe.fileHandleForReading.readabilityHandler = { [weak self] h in
            let d = h.availableData
            if d.isEmpty { h.readabilityHandler = nil }
            DispatchQueue.main.async { self?.output.append(d) }
        }
        p.terminationHandler = { [weak self] p in
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.1) { self?.ended(p.terminationStatus) }
        }
        do {
            try Settings.provision()
            guard p.executableURL != nil else { throw GuestError("The app is incomplete: the triados command is missing from it.") }
            try p.run()
        } catch {
            message = error.localizedDescription
            state = .failed
            return
        }
        process = p
        state = .running
        screen.open(Settings.take(triad_vnc_socket(os.rawValue)) ?? "")
        let s = screen
        clipboard.attach(os, send: { s.setClipboard($0) }, take: { s.takeClipboard() })
    }

    private func ended(_ status: Int32) {
        process = nil
        clipboard.detach(os)
        screen.close()
        if status == 0 { state = .stopped; return }
        let last = String(decoding: output, as: UTF8.self).split(separator: "\n").last.map(String.init) ?? "Windows stopped unexpectedly"
        message = last.replacingOccurrences(of: "win11: ", with: "").replacingOccurrences(of: "triados: ", with: "")
        state = .failed
    }

    private func command(_ line: String) {
        DispatchQueue.global().async { triad_free(triad_send_command(line)) }
    }
    func stop() {
        guard state == .running else { return }
        state = .stopping
        command("stop win11")
    }
    func forceStop() { if process != nil { command("kill win11") } }
}

/// The guest's screen, with its keyboard and mouse.
final class DisplayView: NSView {
    private var display: OpaquePointer?
    private var timer: Timer?
    private var serial: UInt64 = 0
    private var size = (w: 0, h: 0)
    private var pixels: [UInt32] = []
    private var buttons: UInt8 = 0
    private var held = Set<UInt16>()
    private var scroll: CGFloat = 0
    private var asked = CGSize.zero

    override init(frame: NSRect) {
        super.init(frame: frame)
        wantsLayer = true
        layer?.contentsGravity = .resizeAspect
        layer?.backgroundColor = .black
    }
    required init?(coder: NSCoder) { fatalError("not used") }

    func open(_ path: String) {
        close()
        display = triad_display_open(path)
        triad_display_set_active(display, window != nil)
        let t = Timer(timeInterval: 1.0 / 60, repeats: true) { [weak self] _ in self?.refresh() }
        RunLoop.main.add(t, forMode: .common)
        timer = t
    }
    func close() {
        timer?.invalidate()
        timer = nil
        if let d = display { triad_display_close(d) }
        display = nil
        layer?.contents = nil
        serial = 0
        asked = .zero
        held = []
        buttons = 0
    }
    func setClipboard(_ s: String) { if let d = display { triad_display_set_clipboard(d, s) } }
    func takeClipboard() -> String? { display.flatMap { Settings.take(triad_display_take_clipboard($0)) } }

    private func refresh() {
        guard let d = display, window != nil else { return }
        let want = convertToBacking(bounds).size
        if want != asked, !inLiveResize, triad_display_connected(d) {
            asked = want
            triad_display_resize(d, Int32(want.width) & ~7, Int32(want.height) & ~1)
        }
        let now = triad_display_serial(d)
        guard now != serial else { return }
        var w: Int32 = 0, h: Int32 = 0
        if !triad_display_copy(d, &pixels, pixels.count, &w, &h) {
            guard w > 0, h > 0 else { return }
            pixels = [UInt32](repeating: 0, count: Int(w) * Int(h))
            guard triad_display_copy(d, &pixels, pixels.count, &w, &h) else { return }
        }
        serial = now
        size = (Int(w), Int(h))
        let data = pixels.withUnsafeBytes { Data($0.prefix(size.w * size.h * 4)) }
        guard let provider = CGDataProvider(data: data as CFData) else { return }
        let info = CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue)
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        layer?.contents = CGImage(width: size.w, height: size.h, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: size.w * 4,
                                  space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: info, provider: provider,
                                  decode: nil, shouldInterpolate: true, intent: .defaultIntent)
        CATransaction.commit()
    }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        releaseKeys()
        if let d = display { triad_display_set_active(d, window != nil) }
    }

    // MARK: Keyboard. Physical keys are sent, so the layout chosen inside Windows applies. ⌘ is the Windows key.

    override var acceptsFirstResponder: Bool { true }
    override func resignFirstResponder() -> Bool { releaseKeys(); return true }
    private func key(_ code: UInt16, _ down: Bool) {
        guard let d = display else { return }
        if down { held.insert(code) } else { held.remove(code) }
        triad_display_mac_key(d, code, down)
    }
    func releaseKeys() { for k in held { key(k, false) } }
    override func keyDown(with e: NSEvent) { key(e.keyCode, true) }
    override func keyUp(with e: NSEvent) { key(e.keyCode, false) }
    override func performKeyEquivalent(with e: NSEvent) -> Bool {
        guard e.type == .keyDown, window?.firstResponder === self, display != nil else { return false }
        if e.modifierFlags.contains(.command), ["q", "h", "m"].contains(e.charactersIgnoringModifiers ?? "") { return false }
        key(e.keyCode, true)
        // AppKit never delivers the key-up of a ⌘ shortcut, so release it here.
        if e.modifierFlags.contains(.command) { key(e.keyCode, false) }
        return true
    }
    override func flagsChanged(with e: NSEvent) {
        if e.keyCode == 0x39 { key(0x39, true); key(0x39, false); return } // Caps Lock reports changes, not presses
        let flags: [UInt16: NSEvent.ModifierFlags] = [0x38: .shift, 0x3c: .shift, 0x3b: .control, 0x3e: .control,
                                                       0x3a: .option, 0x3d: .option, 0x37: .command, 0x36: .command]
        guard let flag = flags[e.keyCode] else { return }
        key(e.keyCode, e.modifierFlags.contains(flag) && !held.contains(e.keyCode))
    }

    // MARK: Mouse

    private func pointer(_ e: NSEvent, extra: UInt8 = 0) {
        guard let d = display, size.w > 0, bounds.width > 0, bounds.height > 0 else { return }
        let p = convert(e.locationInWindow, from: nil)
        let k = min(bounds.width / CGFloat(size.w), bounds.height / CGFloat(size.h))
        let x = (p.x - (bounds.width - CGFloat(size.w) * k) / 2) / k
        let y = CGFloat(size.h) - (p.y - (bounds.height - CGFloat(size.h) * k) / 2) / k
        triad_display_pointer(d, Int32(min(max(x, 0), CGFloat(size.w - 1))), Int32(min(max(y, 0), CGFloat(size.h - 1))), buttons | extra)
    }
    private func button(_ bit: UInt8, _ down: Bool, _ e: NSEvent) {
        if down { buttons |= bit; window?.makeFirstResponder(self) } else { buttons &= ~bit }
        pointer(e)
    }
    override func acceptsFirstMouse(for e: NSEvent?) -> Bool { true }
    override func mouseDown(with e: NSEvent) { button(1, true, e) }
    override func mouseUp(with e: NSEvent) { button(1, false, e) }
    override func rightMouseDown(with e: NSEvent) { button(4, true, e) }
    override func rightMouseUp(with e: NSEvent) { button(4, false, e) }
    override func otherMouseDown(with e: NSEvent) { button(2, true, e) }
    override func otherMouseUp(with e: NSEvent) { button(2, false, e) }
    override func mouseMoved(with e: NSEvent) { pointer(e) }
    override func mouseDragged(with e: NSEvent) { pointer(e) }
    override func rightMouseDragged(with e: NSEvent) { pointer(e) }
    override func otherMouseDragged(with e: NSEvent) { pointer(e) }
    override func scrollWheel(with e: NSEvent) {
        scroll += e.scrollingDeltaY / (e.hasPreciseScrollingDeltas ? 12 : 1)
        while abs(scroll) >= 1 {
            pointer(e, extra: scroll > 0 ? 8 : 16)
            pointer(e)
            scroll -= scroll > 0 ? 1 : -1
        }
    }
    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        trackingAreas.forEach(removeTrackingArea)
        addTrackingArea(NSTrackingArea(rect: .zero, options: [.mouseMoved, .activeInKeyWindow, .inVisibleRect], owner: self))
    }
}
