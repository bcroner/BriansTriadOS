#include "host_probe.hpp"
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <fstream>
#include <sstream>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;
namespace triados::core {

std::string find_program(const std::string& name) {
    std::string path = std::getenv("PATH") ? std::getenv("PATH") : "";
    // GUI apps on macOS start with a bare PATH, so look where Homebrew and MacPorts install too.
    path += ":/opt/homebrew/bin:/usr/local/bin:/opt/local/bin:/usr/bin:/usr/libexec:/usr/lib:/usr/lib/qemu";
    std::stringstream ss(path);
    for (std::string dir; std::getline(ss, dir, ':');) {
        if (dir.empty()) continue;
        const fs::path p = fs::path(dir) / name;
        std::error_code ec;
        if (fs::is_regular_file(p, ec) && access(p.c_str(), X_OK) == 0) return p.string();
    }
    return "";
}

std::string capture(const std::vector<std::string>& argv) {
    int p[2];
    if (pipe(p) != 0) return "";
    const pid_t pid = fork();
    if (pid < 0) { close(p[0]); close(p[1]); return ""; }
    if (pid == 0) {
        const int null = open("/dev/null", O_RDONLY);
        dup2(null, 0); dup2(p[1], 1); dup2(p[1], 2);
        close(p[0]); close(p[1]);
        std::vector<char*> a;
        for (auto& s : argv) a.push_back(const_cast<char*>(s.c_str()));
        a.push_back(nullptr);
        execv(a[0], a.data());
        _exit(127);
    }
    close(p[1]);
    std::string out;
    char buf[4096];
    for (ssize_t n; (n = read(p[0], buf, sizeof buf)) > 0 || (n < 0 && errno == EINTR);)
        if (n > 0) out.append(buf, size_t(n));
    close(p[0]);
    while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
    return out;
}

namespace {

Firmware first_firmware(const std::vector<Firmware>& candidates) {
    for (const auto& f : candidates)
        if (access(f.code.c_str(), R_OK) == 0 && access(f.vars.c_str(), R_OK) == 0) return f;
    return {};
}

bool has_word(const std::string& hay, const std::string& word) {
    std::istringstream in(hay);
    for (std::string w; in >> w;)
        if (w == word) return true;
    return false;
}

} // namespace

HostInfo probe_host() {
    HostInfo h;
#if defined(__APPLE__)
    h.is_mac = h.apple_hardware = true;
#else
    std::string vendor;
    std::getline(std::ifstream("/sys/class/dmi/id/sys_vendor") >> std::ws, vendor);
    h.apple_hardware = vendor.rfind("Apple", 0) == 0;
#endif
#if defined(__aarch64__) || defined(__arm64__)
    h.is_arm = true;
#endif
    h.qemu = find_program(h.is_arm ? "qemu-system-aarch64" : "qemu-system-x86_64");
    h.swtpm = find_program("swtpm");
    if (!h.is_mac) h.virtiofsd = find_program("virtiofsd");

    if (h.is_mac) {
        h.hw_accel = true;
    } else {
        const int fd = open("/dev/kvm", O_RDWR | O_CLOEXEC);
        h.hw_accel = fd >= 0;
        if (fd >= 0) close(fd);
        else if (errno == EACCES)
            h.accel_problem = "no permission to use /dev/kvm; run: sudo usermod -aG kvm $USER, then log in again";
        else
            h.accel_problem = "/dev/kvm is missing; turn on virtualization (VT-x / AMD-V) in the BIOS and load the kvm module";
    }

    if (!h.qemu.empty()) {
        // Newer QEMU answers "help" only once it knows the machine.
        auto ask = [&](const char* what) { return capture({h.qemu, "-M", h.is_arm ? "virt" : "q35", what, "help"}); };
        h.has_vdagent = has_word(ask("-chardev"), "qemu-vdagent");
        const std::string devs = ask("-device");
        const std::string disp = ask("-display");
        h.has_gl = has_word(disp, "egl-headless") && devs.find(h.is_arm ? "virtio-gpu-gl-pci" : "virtio-vga-gl") != std::string::npos;
        const std::string aud = ask("-audiodev");
        const char* run = std::getenv("XDG_RUNTIME_DIR");
        std::error_code ec;
        h.audio = "none";
        if (h.is_mac && has_word(aud, "coreaudio")) h.audio = "coreaudio";
        else if (run && has_word(aud, "pipewire") && fs::exists(fs::path(run) / "pipewire-0", ec)) h.audio = "pipewire";
        else if (run && has_word(aud, "pa") && fs::exists(fs::path(run) / "pulse/native", ec)) h.audio = "pa";
    }

    // QEMU ships its own UEFI images in <prefix>/share/qemu; distributions package them elsewhere.
    std::string share = "/usr/share/qemu";
    if (!h.qemu.empty()) {
        std::error_code ec;
        const auto real = fs::canonical(h.qemu, ec);
        if (!ec) share = (real.parent_path().parent_path() / "share/qemu").string();
    }
    if (h.is_arm) {
        h.uefi = first_firmware({{share + "/edk2-aarch64-code.fd", share + "/edk2-aarch64-vars.fd"}, // QEMU 11+
                                 {share + "/edk2-aarch64-code.fd", share + "/edk2-arm-vars.fd"},
                                 {"/usr/share/AAVMF/AAVMF_CODE.no-secboot.fd", "/usr/share/AAVMF/AAVMF_VARS.fd"},
                                 {"/usr/share/AAVMF/AAVMF_CODE.fd", "/usr/share/AAVMF/AAVMF_VARS.fd"},
                                 {"/usr/share/edk2/aarch64/QEMU_EFI-pflash.raw", "/usr/share/edk2/aarch64/vars-template-pflash.raw"},
                                 {"/usr/share/edk2/aarch64/QEMU_CODE.fd", "/usr/share/edk2/aarch64/QEMU_VARS.fd"}});
        h.uefi_secure = first_firmware({{"/usr/share/AAVMF/AAVMF_CODE.ms.fd", "/usr/share/AAVMF/AAVMF_VARS.ms.fd"}});
        if (!h.uefi_secure.ok()) h.uefi_secure = h.uefi;
    } else {
        h.uefi = first_firmware({{"/usr/share/OVMF/OVMF_CODE_4M.fd", "/usr/share/OVMF/OVMF_VARS_4M.fd"},
                                 {"/usr/share/edk2/ovmf/OVMF_CODE.fd", "/usr/share/edk2/ovmf/OVMF_VARS.fd"},
                                 {"/usr/share/edk2/x64/OVMF_CODE.4m.fd", "/usr/share/edk2/x64/OVMF_VARS.4m.fd"},
                                 {"/usr/share/OVMF/OVMF_CODE.fd", "/usr/share/OVMF/OVMF_VARS.fd"},
                                 {share + "/edk2-x86_64-code.fd", share + "/edk2-i386-vars.fd"}});
        h.uefi_secure = first_firmware({{"/usr/share/OVMF/OVMF_CODE_4M.ms.fd", "/usr/share/OVMF/OVMF_VARS_4M.ms.fd"},
                                        {"/usr/share/edk2/ovmf/OVMF_CODE.secboot.fd", "/usr/share/edk2/ovmf/OVMF_VARS.secboot.fd"},
                                        {"/usr/share/edk2/x64/OVMF_CODE.secboot.4m.fd", "/usr/share/edk2/x64/OVMF_VARS.4m.fd"},
                                        {share + "/edk2-x86_64-secure-code.fd", share + "/edk2-i386-vars.fd"}});
    }
    return h;
}

} // namespace triados::core
