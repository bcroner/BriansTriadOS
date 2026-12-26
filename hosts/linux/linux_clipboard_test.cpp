#include "linux_clipboard_daemon.hpp"
#include <cassert>
#include <iostream>

int main() {
    using namespace triados::core;
    using namespace triados::linux_host;

    CrossOSBridge             bridge;
    LinuxVsockClipboardDaemon daemon(bridge);

    // Windows 11 Pro (CID 5) copies text -> must broadcast to Host (2), Linux (3), and macOS (4)
    auto pkts = daemon.sync_from_guest(OSKind::Windows11, ClipboardMime::PlainText, "Copied in Win11 Pro");
    assert(pkts.size() == 3);
    assert(pkts[0].target_cid == VSOCK_CID_HOST && pkts[1].target_cid == VSOCK_CID_LINUX && pkts[2].target_cid == VSOCK_CID_MACOS);
    assert(bridge.read_clipboard_text() == "Copied in Win11 Pro");

    auto wire = LinuxVsockClipboardDaemon::encode_wire_frame(pkts[2]);
    assert(wire.size() == 28 + 19);

    std::cout << "[PASS] LinuxVsockClipboardDaemon: AF_VSOCK broadcast & wire framing verified.\n";
    return 0;
}
