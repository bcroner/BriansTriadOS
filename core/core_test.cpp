#include "clipboard_bridge.hpp"
#include <cassert>
#include <iostream>

int main() {
    using namespace triados::core;

    TriadOrchestrator orch(HostBackend::AppleVirtualizationMetal);
    orch.start_all();
    assert(orch.active().os == OSKind::Linux && orch.active().running);

    assert(orch.cycle_tab().os == OSKind::MacOS);
    assert(orch.cycle_tab().os == OSKind::Windows11);
    assert(orch.cycle_tab().os == OSKind::Linux);

    CrossOSBridge bridge;
    bridge.mount_shared_folder("triad_home", "/Users/Shared/TriadOS", false);
    bridge.publish_clipboard(OSKind::MacOS, ClipboardMime::PlainText, "Shared across Linux, macOS, and Win11!");
    assert(bridge.sequence() == 1 && bridge.shares().size() == 1);
    assert(bridge.read_clipboard_text() == "Shared across Linux, macOS, and Win11!");

    std::cout << "[PASS] BriansTriadOS Core: TriadOrchestrator and CrossOSBridge verified.\n";
    return 0;
}
