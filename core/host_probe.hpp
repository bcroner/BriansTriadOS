#pragma once
#include "config.hpp"
#include <string>
#include <vector>

namespace triados::core {

struct Firmware {
    std::string code;
    std::string vars; // template copied for each guest
    [[nodiscard]] bool ok() const { return !code.empty() && !vars.empty(); }
};

// What this machine can do, found by looking rather than assumed.
struct HostInfo {
    bool        is_mac = false;
    bool        is_arm = false;
    bool        apple_hardware = false;
    bool        hw_accel = false;   // /dev/kvm usable, or Hypervisor.framework
    std::string accel_problem;
    std::string qemu, swtpm, virtiofsd;
    bool        has_vdagent = false;
    bool        has_gl = false;
    std::string audio;              // audiodev driver that "auto" resolves to
    Firmware    uefi, uefi_secure;
};

HostInfo probe_host();
std::string find_program(const std::string& name);
// Runs a program without a shell and returns its combined output.
std::string capture(const std::vector<std::string>& argv);

} // namespace triados::core
