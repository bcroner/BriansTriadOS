#pragma once
#include "wayland_shell.hpp"
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace triados::linux_host {

enum class LayerShellAnchor : uint32_t {
    Top    = 1,
    Bottom = 2,
    Left   = 4,
    Right  = 8
};

struct TabBarWidget {
    core::OSKind     os;
    std::string_view title;
    uint32_t         x_offset;
    uint32_t         width;
    bool             active;
};

struct LayerSurfaceState {
    uint32_t anchor_mask;
    uint32_t height_px;
    int32_t  exclusive_zone;
    uint32_t configured_width;
    uint64_t frame_serial;
    bool     mapped;
};

// Wayland wlr-layer-shell Top Tab Bar Overlay (Linux | macOS | Windows 11 Pro)
class WaylandLayerTabBar {
public:
    static constexpr uint32_t BAR_HEIGHT_PX = 36;

    explicit WaylandLayerTabBar(WaylandXdgCompositor& compositor, uint32_t screen_width = 3840) noexcept
        : compositor_(compositor),
          layer_{
              static_cast<uint32_t>(LayerShellAnchor::Top) |
              static_cast<uint32_t>(LayerShellAnchor::Left) |
              static_cast<uint32_t>(LayerShellAnchor::Right),
              BAR_HEIGHT_PX,
              static_cast<int32_t>(BAR_HEIGHT_PX),
              screen_width,
              1,
              true
          }
    {
        tabs_[0] = {core::OSKind::Linux,     "Linux (Wayland)",       12,  220, true};
        tabs_[1] = {core::OSKind::MacOS,     "macOS (XNU Guest)",     240, 220, false};
        tabs_[2] = {core::OSKind::Windows11, "Windows 11 Pro (UEFI)", 468, 240, false};
        sync_from_compositor();
    }

    // Handles pointer click inside the top layer-shell bar; switches active guest OS if tab hit
    bool handle_pointer_click(uint32_t x, uint32_t y) noexcept {
        if (!layer_.mapped || y >= layer_.height_px) {
            return false;
        }
        for (const auto& tab : tabs_) {
            if (x >= tab.x_offset && x < (tab.x_offset + tab.width)) {
                uint32_t keycode = WaylandXdgCompositor::KEY_F1 + static_cast<uint32_t>(tab.os);
                compositor_.handle_libinput_key({WaylandXdgCompositor::KEY_LEFTMETA, true});
                compositor_.handle_libinput_key({keycode, true});
                compositor_.handle_libinput_key({WaylandXdgCompositor::KEY_LEFTMETA, false});
                sync_from_compositor();
                return true;
            }
        }
        return false;
    }

    void sync_from_compositor() noexcept {
        const auto active_os = compositor_.active_surface().os;
        for (auto& tab : tabs_) {
            tab.active = (tab.os == active_os);
        }
        layer_.frame_serial++;
    }

    [[nodiscard]] const LayerSurfaceState& layer_state() const noexcept { return layer_; }
    [[nodiscard]] const std::array<TabBarWidget, 3>& tabs() const noexcept { return tabs_; }

private:
    WaylandXdgCompositor&        compositor_;
    LayerSurfaceState            layer_{};
    std::array<TabBarWidget, 3>  tabs_{};
};

} // namespace triados::linux_host
