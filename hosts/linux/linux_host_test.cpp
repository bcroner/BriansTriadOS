#include "triad_linux_host.hpp"
#include <cassert>
#include <iostream>

int main() {
    using namespace triados::core;
    using namespace triados::linux_host;

    TriadLinuxHost host;
    host.bridge().mount_shared_folder("triad_home", "/home/briancroner/TriadShared", false);

    assert(host.orchestrator().active().os == OSKind::Linux);
    const auto& sc1 = host.cycle_super_tab();
    assert(host.orchestrator().active().os == OSKind::MacOS && sc1.active_dmabuf_fd == 11);

    const auto& sc2 = host.cycle_super_tab();
    assert(host.orchestrator().active().os == OSKind::Windows11 && sc2.active_dmabuf_fd == 12);

    assert(host.swapchain().present_count == 2);
    std::cout << "[PASS] TriadLinuxHost (KVM + Wayland/Vulkan DMA-BUF): Super+Tab swapchain verified.\n";
    return 0;
}
