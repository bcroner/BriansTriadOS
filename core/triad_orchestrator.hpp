#pragma once
// Which operating systems exist, what state each one is in, and which one has the screen.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace triados::core {

enum class OSKind : uint8_t { Linux = 0, MacOS = 1, Windows11 = 2 };
inline constexpr size_t kGuestCount = 3;
inline constexpr std::array<OSKind, kGuestCount> kAllGuests{OSKind::Linux, OSKind::MacOS, OSKind::Windows11};

constexpr size_t index_of(OSKind os) noexcept { return static_cast<size_t>(os); }

constexpr std::string_view slug(OSKind os) noexcept {
    constexpr std::array<std::string_view, kGuestCount> s{"linux", "macos", "win11"};
    return s[index_of(os)];
}
constexpr std::string_view display_name(OSKind os) noexcept {
    constexpr std::array<std::string_view, kGuestCount> s{"Linux", "macOS", "Windows 11 Pro"};
    return s[index_of(os)];
}
constexpr std::optional<OSKind> parse_os(std::string_view s) noexcept {
    for (OSKind os : kAllGuests)
        if (s == slug(os)) return os;
    if (s == "windows" || s == "windows11") return OSKind::Windows11;
    return std::nullopt;
}

enum class GuestState : uint8_t { Stopped, Running, Stopping, Failed };

constexpr std::string_view state_name(GuestState s) noexcept {
    switch (s) {
        case GuestState::Stopped:  return "stopped";
        case GuestState::Running:  return "running";
        case GuestState::Stopping: return "stopping";
        case GuestState::Failed:   return "failed";
    }
    return "?";
}

// Tracks focus only. Run state is owned by GuestSupervisor, which watches the real processes.
class TriadOrchestrator {
public:
    OSKind focus(OSKind target) noexcept { return focused_ = target; }
    OSKind cycle_tab(int step = 1) noexcept {
        const int n = static_cast<int>(kGuestCount);
        return focus(static_cast<OSKind>(((static_cast<int>(focused_) + step) % n + n) % n));
    }
    [[nodiscard]] OSKind active() const noexcept { return focused_; }

private:
    OSKind focused_ = OSKind::Linux;
};

} // namespace triados::core
