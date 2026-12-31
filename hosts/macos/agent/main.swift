// triados-agent: runs inside a macOS guest and shares its text clipboard with the Mac outside.
import AppKit

signal(SIGPIPE, SIG_IGN)
setvbuf(stdout, nil, _IOLBF, 0)

func connectToHost() -> Int32? {
    let fd = socket(AF_VSOCK, SOCK_STREAM, 0)
    guard fd >= 0 else { return nil }
    var a = sockaddr_vm()
    a.svm_len = UInt8(MemoryLayout<sockaddr_vm>.size)
    a.svm_family = sa_family_t(AF_VSOCK)
    a.svm_cid = 2 // the host
    a.svm_port = 7777
    let ok = withUnsafePointer(to: &a) {
        $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { connect(fd, $0, socklen_t(MemoryLayout<sockaddr_vm>.size)) }
    }
    if ok != 0 { close(fd); return nil }
    return fd
}

while true {
    guard let fd = connectToHost() else { sleep(3); continue }
    print("connected")
    var open = true, last = "", count = NSPasteboard.general.changeCount
    let stream = ClipboardStream(fd: fd) { open = false }
    while open {
        RunLoop.main.run(until: Date().addingTimeInterval(0.4))
        if let text = stream.take(), text != last {
            last = text
            NSPasteboard.general.clearContents()
            NSPasteboard.general.setString(text, forType: .string)
            count = NSPasteboard.general.changeCount
        } else if NSPasteboard.general.changeCount != count {
            count = NSPasteboard.general.changeCount
            if let text = Pasteboard.shareableText(), text != last { last = text; stream.send(text) }
        }
    }
    close(fd)
    print("disconnected")
}
