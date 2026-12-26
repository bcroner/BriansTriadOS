#include "clipboard_bridge.hpp"
#include "triad_linux_host.hpp"
#include <cassert>
#include <iostream>
#include <string_view>

using namespace triados::core;

int main(int argc, char** argv) {
#if defined(__APPLE__)
    constexpr HostBackend detected_backend = HostBackend::AppleVirtualizationMetal;
    constexpr std::string_view host_label = "macOS Host (Apple Virtualization.framework + Metal)";
#else
    constexpr HostBackend detected_backend = HostBackend::LinuxKvmWaylandVulkan;
    constexpr std::string_view host_label = "Linux Host (/dev/kvm + Wayland DMA-BUF / Vulkan)";
#endif

    TriadOrchestrator orch(detected_backend);
    CrossOSBridge     bridge;
    orch.start_all();
    bridge.mount_shared_folder("triad_home", "./TriadShared", false);

    bool self_test = (argc > 1 && std::string_view(argv[1]) == "--self-test");
    std::string_view switch_target;

    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--help" || arg == "-h") {
            std::cout << "BriansTriadOS Unified Workspace Launcher (triados)\n"
                      << "Detected Backend: " << host_label << "\n"
                      << "Usage: triados [--self-test] [--switch <linux|macos|win11>]\n";
            return 0;
        } else if (arg == "--switch" && i + 1 < argc) {
            switch_target = argv[++i];
        }
    }

    if (!switch_target.empty()) {
        if (switch_target == "linux")      orch.focus(OSKind::Linux);
        else if (switch_target == "macos") orch.focus(OSKind::MacOS);
        else if (switch_target == "win11") orch.focus(OSKind::Windows11);
    }

    if (self_test) {
        assert(orch.cycle_tab().os == OSKind::MacOS);
        assert(orch.cycle_tab().os == OSKind::Windows11);
        bridge.publish_clipboard(OSKind::Windows11, ClipboardMime::PlainText, "TriadOS Sync OK");
        assert(bridge.read_clipboard_text() == "TriadOS Sync OK");
        std::cout << "[PASS] triados CLI (" << host_label << "): Triad workspace & clipboard sync verified.\n";
        return 0;
    }

    std::cout << "BriansTriadOS Active | " << host_label << "\n"
              << "Focused OS: " << orch.active().name << " (" << orch.active().hotkey_hint << ")\n";
    return 0;
}
