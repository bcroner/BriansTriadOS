#pragma once
#include "triad_linux_host.hpp"
#include <array>
#include <cstdint>
#include <string_view>

namespace triados::linux_host {

struct XdgToplevelSurface {
    core::OSKind     os;
    std::string_view app_id;
    std::string_view title;
    uint32_t         xdg_serial;
    bool             mapped;
    bool             activated;
};

struct LibinputKeyEvent {
    uint32_t keycode;
    bool     is_pressed;
};

// Linux Wayland xdg-shell + libinput Hotkey Compositor for live Super+Tab OS switching
class WaylandXdgCompositor {
public:
    static constexpr uint32_t KEY_TAB      = 15;
    static constexpr uint32_t KEY_F1       = 59;
    static constexpr uint32_t KEY_F2       = 60;
    static constexpr uint32_t KEY_F3       = 61;
    static constexpr uint32_t KEY_LEFTMETA = 125;

    explicit WaylandXdgCompositor(TriadLinuxHost& host) noexcept : host_(host) {
        surfaces_[0] = {core::OSKind::Linux,     "org.triados.linux",   "Linux (Wayland)",        100, true,  true};
        surfaces_[1] = {core::OSKind::MacOS,     "org.triados.macos",   "macOS (XNU Guest)",      101, true,  false};
        surfaces_[2] = {core::OSKind::Windows11, "org.triados.win11",   "Windows 11 Pro (UEFI)",  102, true,  false};
    }

    bool handle_libinput_key(const LibinputKeyEvent& ev) noexcept {
        if (ev.keycode == KEY_LEFTMETA) {
            super_down_ = ev.is_pressed;
            return false;
        }
        if (super_down_ && ev.is_pressed) {
            if (ev.keycode == KEY_TAB) {
                host_.cycle_super_tab();
                sync_xdg_activation();
                return true;
            }
            if (ev.keycode == KEY_F1) {
                host_.switch_to(core::OSKind::Linux);
                sync_xdg_activation();
                return true;
            }
            if (ev.keycode == KEY_F2) {
                host_.switch_to(core::OSKind::MacOS);
                sync_xdg_activation();
                return true;
            }
            if (ev.keycode == KEY_F3) {
                host_.switch_to(core::OSKind::Windows11);
                sync_xdg_activation();
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] const XdgToplevelSurface& active_surface() const noexcept {
        return surfaces_[static_cast<size_t>(host_.orchestrator().active().os)];
    }

    [[nodiscard]] uint32_t configure_serial() const noexcept { return serial_; }

private:
    void sync_xdg_activation() noexcept {
        serial_++;
        const auto active_os = host_.orchestrator().active().os;
        for (auto& s : surfaces_) {
            s.activated  = (s.os == active_os);
            s.xdg_serial = serial_;
        }
    }

    TriadLinuxHost& host_;
    std::array<XdgToplevelSurface, 3> surfaces_{};
    uint32_t serial_     = 102;
    bool     super_down_ = false;
};

} // namespace triados::linux_host
