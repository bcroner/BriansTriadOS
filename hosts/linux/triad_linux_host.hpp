#pragma once
#include "clipboard_bridge.hpp"
#include <cstdint>
#include <string>

namespace triados::linux_host {

struct VulkanWaylandSwapchain {
    uint32_t width;
    uint32_t height;
    int      active_dmabuf_fd;
    uint64_t present_count;
};

// Native Linux Host Backend (/dev/kvm + Wayland DMA-BUF / Vulkan Swapchain + virtio-fsd)
class TriadLinuxHost {
public:
    TriadLinuxHost() noexcept
        : orch_(core::HostBackend::LinuxKvmWaylandVulkan),
          swapchain_{3840, 2160, 10, 0}
    {
        orch_.start_all();
    }

    core::TriadOrchestrator& orchestrator() noexcept { return orch_; }
    core::CrossOSBridge& bridge() noexcept { return bridge_; }

    const VulkanWaylandSwapchain& cycle_super_tab() noexcept {
        const auto& env = orch_.cycle_tab();
        swapchain_.active_dmabuf_fd = 10 + static_cast<int>(env.os);
        swapchain_.present_count++;
        return swapchain_;
    }

    const VulkanWaylandSwapchain& switch_to(core::OSKind target) noexcept {
        const auto& env = orch_.focus(target);
        swapchain_.active_dmabuf_fd = 10 + static_cast<int>(env.os);
        swapchain_.present_count++;
        return swapchain_;
    }

    [[nodiscard]] const VulkanWaylandSwapchain& swapchain() const noexcept { return swapchain_; }

private:
    core::TriadOrchestrator orch_;
    core::CrossOSBridge     bridge_;
    VulkanWaylandSwapchain  swapchain_;
};

} // namespace triados::linux_host
