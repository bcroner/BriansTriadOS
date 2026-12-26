#pragma once
#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace triados::core {

enum class OSKind : uint8_t {
    Linux     = 0,
    MacOS     = 1,
    Windows11 = 2,
    Count     = 3
};

enum class HostBackend : uint8_t {
    AppleVirtualizationMetal, // macOS host: Virtualization.framework + Metal viewport
    LinuxKvmWaylandVulkan     // Linux host: /dev/kvm + Wayland DMA-BUF / Vulkan viewport
};

struct GuestEnvironment {
    OSKind           os;
    std::string_view name;
    std::string_view hotkey_hint;
    uint32_t         vcpus;
    uint64_t         ram_mb;
    uint32_t         width;
    uint32_t         height;
    bool             running;
    bool             focused;
};

class TriadOrchestrator {
public:
    explicit TriadOrchestrator(HostBackend backend) noexcept : backend_(backend) {
        envs_[0] = {OSKind::Linux,     "Linux (Ubuntu / Wayland)", "Option/Super + F1", 4, 8192,  3840, 2160, false, true};
        envs_[1] = {OSKind::MacOS,     "macOS (Apple Silicon / XNU)", "Option/Super + F2", 4, 8192,  3840, 2160, false, false};
        envs_[2] = {OSKind::Windows11, "Windows 11 Pro (UEFI + TPM)", "Option/Super + F3", 4, 16384, 3840, 2160, false, false};
    }

    void start_all() noexcept {
        for (auto& env : envs_) env.running = true;
    }

    const GuestEnvironment& focus(OSKind target) noexcept {
        const size_t idx = static_cast<size_t>(target);
        for (size_t i = 0; i < envs_.size(); ++i) {
            envs_[i].focused = (i == idx);
        }
        focused_idx_ = idx;
        return envs_[focused_idx_];
    }

    const GuestEnvironment& cycle_tab() noexcept {
        return focus(static_cast<OSKind>((focused_idx_ + 1) % envs_.size()));
    }

    [[nodiscard]] const GuestEnvironment& active() const noexcept { return envs_[focused_idx_]; }
    [[nodiscard]] HostBackend backend() const noexcept { return backend_; }

private:
    HostBackend backend_;
    std::array<GuestEnvironment, static_cast<size_t>(OSKind::Count)> envs_{};
    size_t focused_idx_ = 0;
};

} // namespace triados::core
