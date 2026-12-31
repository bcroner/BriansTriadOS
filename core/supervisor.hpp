#pragma once
#include "guest_launch.hpp"
#include <array>
#include <chrono>
#include <optional>
#include <string>
#include <vector>
#include <sys/types.h>

namespace triados::core {

struct GuestStatus {
    GuestState               state = GuestState::Stopped;
    std::string              message; // why it failed or cannot start
    std::vector<std::string> notes;
    std::filesystem::path    vnc_socket;
};

// Starts, watches and stops the QEMU process of each guest and the helpers it needs.
// Call poll() regularly from the same thread.
class GuestSupervisor {
public:
    GuestSupervisor(Config cfg, HostInfo host, std::filesystem::path run_dir);
    ~GuestSupervisor(); // force-stops whatever is left

    bool start(OSKind os);          // false: see status(os).message
    void stop(OSKind os);           // presses the guest's power button; forced after a grace period
    void force_stop(OSKind os);
    void poll();
    [[nodiscard]] bool any_running() const;
    [[nodiscard]] const GuestStatus& status(OSKind os) const { return guests_[index_of(os)].status; }
    [[nodiscard]] const Config& config() const { return cfg_; }

    std::chrono::seconds grace{90};

private:
    struct Guest {
        GuestStatus           status;
        pid_t                 qemu = -1;
        std::vector<pid_t>    helpers;
        std::filesystem::path qmp, log;
        std::vector<std::filesystem::path> sockets;
        uint64_t              ram_mb = 0;
        std::chrono::steady_clock::time_point started, stop_at;
    };
    pid_t spawn(const std::vector<std::string>& argv, const std::filesystem::path& log, bool truncate);
    void cleanup(Guest& g);
    bool fail(Guest& g, std::string why);

    Config                         cfg_;
    HostInfo                       host_;
    std::filesystem::path          run_;
    std::array<Guest, kGuestCount> guests_;
};

// One command to a QEMU control socket, e.g. "system_powerdown". Waits at most two seconds.
bool qmp_command(const std::filesystem::path& socket, const std::string& command);

} // namespace triados::core
