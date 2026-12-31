#pragma once
#include "host_probe.hpp"
#include <filesystem>
#include <string>
#include <vector>

namespace triados::core {

struct Helper {
    std::string              name;
    std::vector<std::string> argv;
    std::filesystem::path    socket; // exists once the helper is ready
};

// Everything needed to start one guest, or the reasons it cannot start here.
struct LaunchPlan {
    std::vector<std::string> problems; // non-empty: do not launch
    std::vector<std::string> notes;    // it runs, but something is missing
    std::vector<Helper>      helpers;  // started first
    std::vector<std::string> qemu;     // argv; never passed through a shell
    std::filesystem::path    vnc_socket, qmp_socket, log;
    std::filesystem::path    nvram, nvram_template;
    [[nodiscard]] bool ok() const { return problems.empty(); }
};

// Private directory for sockets and logs, created 0700. Throws if somebody else owns it.
std::filesystem::path runtime_dir();

LaunchPlan plan_guest(const Config& cfg, const HostInfo& host, OSKind os, const std::filesystem::path& run_dir);

// For showing a command line to a person.
std::string shell_quote(const std::vector<std::string>& argv);

} // namespace triados::core
