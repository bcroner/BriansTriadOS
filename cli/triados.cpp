#include "workspace.hpp"
#if TRIADOS_HAVE_WINDOW
#include "workspace_window.hpp"
#endif
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <unistd.h>

using namespace triados::core;

namespace {

volatile std::sig_atomic_t g_signals = 0;

constexpr const char* kUsage = R"(BriansTriadOS: Linux, macOS and Windows 11 Pro in one window

  triados init                     create the VM folders, disks and settings
  triados doctor                   check what this computer has and what is missing
  triados install <os> <iso>       use an installer ISO  [--drivers <iso>]
  triados up                       open the workspace    [--fullscreen] [--only <os>]
  triados up --headless            run guests with no window

While it is running:
  triados status                   what each guest is doing
  triados switch <os> | next       change tab
  triados start|stop|kill <os>     power on, press the power button, pull the plug
  triados quit                     shut everything down

  triados config [key [value]]     show or change settings
  triados command <os>             print the exact commands used to start a guest

<os> is linux, macos or win11.
)";

int die(const std::string& m) {
    std::cerr << "triados: " << m << "\n";
    return 1;
}

OSKind need_os(const std::vector<std::string>& a, size_t i) {
    const auto os = i < a.size() ? parse_os(a[i]) : std::nullopt;
    if (!os) throw std::invalid_argument("expected linux, macos or win11");
    return *os;
}

int doctor() {
    const Config cfg = Config::load();
    const HostInfo h = probe_host();
    auto row = [](const char* what, const std::string& v, const std::string& missing) {
        std::cout << (v.empty() ? "  --  " : "  ok  ") << what << (v.empty() ? missing : v) << "\n";
    };
    std::cout << "Host: " << (h.is_mac ? "macOS" : "Linux") << (h.is_arm ? " arm64, " : " x86_64, ") << host_ram_mb() / 1024 << " GB memory\n";
    row("acceleration  ", h.hw_accel ? (h.is_mac ? "Hypervisor.framework" : "KVM") : "", h.accel_problem);
    row("QEMU          ", h.qemu, h.is_mac ? "brew install qemu" : "install qemu-system");
    row("TPM (swtpm)   ", h.swtpm, h.is_mac ? "brew install swtpm (Windows 11 needs it)" : "install swtpm (Windows 11 needs it)");
    if (!h.is_mac) row("virtiofsd     ", h.virtiofsd, "install virtiofsd (shared folder)");
    row("clipboard     ", h.has_vdagent ? "qemu-vdagent" : "", "this QEMU lacks qemu-vdagent");
    row("UEFI          ", h.uefi.code, h.is_mac ? "brew reinstall qemu" : "install ovmf / edk2-ovmf / qemu-efi-aarch64");
    if (!h.is_mac) row("Secure Boot   ", h.uefi_secure.code, "no Secure Boot firmware found");
    std::cout << "\nGuests:\n";
    bool any = false;
    for (OSKind os : kAllGuests) {
        const auto g = cfg.guest(os);
        const auto plan = plan_guest(cfg, h, os, runtime_dir());
        any |= plan.ok();
        std::cout << (plan.ok() ? "  ok  " : "  --  ") << display_name(os) << "  (" << g.vcpus << " CPUs, " << g.ram_mb << " MB)\n";
        for (const auto& p : plan.problems) std::cout << "        " << p << "\n";
        for (const auto& n : plan.notes) std::cout << "        note: " << n << "\n";
    }
    return any ? 0 : 1;
}

int up(const std::vector<std::string>& a) {
    bool headless = false, fullscreen = false, with_parent = false;
    std::optional<OSKind> only;
    for (size_t i = 1; i < a.size(); ++i) {
        if (a[i] == "--headless") headless = true;
        else if (a[i] == "--fullscreen") fullscreen = true;
        else if (a[i] == "--exit-with-parent") with_parent = true;
        else if (a[i] == "--only") only = need_os(a, ++i);
        else throw std::invalid_argument("unknown option " + a[i]);
    }
#if !TRIADOS_HAVE_WINDOW
    if (!headless) return die("this build has no window; use the BriansTriadOS app, or --headless");
#endif
    const Config cfg = Config::load();
    const std::string autostart = "," + cfg.get("autostart") + ",";
    std::signal(SIGPIPE, SIG_IGN);
    struct sigaction sa{};
    sa.sa_handler = [](int) { g_signals = g_signals + 1; };
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGHUP, &sa, nullptr);

    Workspace ws(cfg, probe_host(), runtime_dir(), !headless);
    bool chosen = false;
    for (OSKind os : kAllGuests) {
        const bool want = only ? *only == os : autostart.find("," + std::string(slug(os)) + ",") != std::string::npos && cfg.guest(os).enabled;
        if (!want) continue;
        ws.start(os);
        const auto& s = ws.guests().status(os);
        if (s.state == GuestState::Running) {
            std::cout << slug(os) << ": running\n";
            if (!chosen) { ws.switch_to(os); chosen = true; } // open on a guest that works
        } else {
            std::cout << slug(os) << ": " << s.message << "\n";
        }
    }
    std::cout.flush();
    if (only && !chosen && headless) return 1;
#if TRIADOS_HAVE_WINDOW
    if (!headless) return triados::run_workspace_window(ws, fullscreen);
#endif
    (void)fullscreen;
    const pid_t parent = getppid();
    int seen = 0;
    while (true) {
        ws.tick();
        if (with_parent && getppid() != parent) ws.request_quit();
        if (g_signals > seen) {
            if (seen > 0) for (OSKind os : kAllGuests) ws.guests().force_stop(os); // asked twice
            seen = g_signals;
            ws.request_quit();
        }
        if (ws.quitting()) {
            for (OSKind os : kAllGuests) ws.guests().stop(os);
            if (!ws.guests().any_running()) return 0;
        } else if (only && !ws.guests().any_running()) {
            const auto& s = ws.guests().status(*only);
            return s.state == GuestState::Failed ? die(s.message) : 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

int install(const std::vector<std::string>& a) {
    const OSKind os = need_os(a, 1);
    if (a.size() < 3) throw std::invalid_argument("usage: triados install <os> <iso> [--drivers <iso>]");
    if (os == OSKind::MacOS) return die("macOS installs from the BriansTriadOS app on a Mac: open the macOS tab and choose Install");
    Config cfg = Config::load();
    auto iso = [](const std::string& p) {
        if (access(p.c_str(), R_OK) != 0) throw std::invalid_argument("cannot read " + p);
        return std::filesystem::absolute(p).string();
    };
    const std::string s{slug(os)};
    cfg.set(s + ".install_iso", iso(a[2]));
    if (a.size() >= 5 && a[3] == "--drivers") cfg.set(s + ".drivers_iso", iso(a[4]));
    cfg.save();
    provision(cfg);
    std::cout << display_name(os) << " will boot the installer while its disk is empty, and the disk afterwards.\nNext: triados up\n";
    if (os == OSKind::Windows11) std::cout << "When Windows asks to press a key to boot from CD, click the window and press one.\n";
    return 0;
}

int run(const std::vector<std::string>& a) {
    if (a.empty() && std::getenv("APPIMAGE")) return up({"up"}); // the AppImage was double-clicked
    const std::string cmd = a.empty() ? "--help" : a[0];
    if (cmd == "--help" || cmd == "-h" || cmd == "help") { std::cout << kUsage; return 0; }
    if (cmd == "--version") { std::cout << "BriansTriadOS " TRIADOS_VERSION "\n"; return 0; }
    if (cmd == "doctor") return doctor();
    if (cmd == "up") return up(a);
    if (cmd == "install") return install(a);
    if (cmd == "init") {
        for (const auto& l : provision(Config::load())) std::cout << l << "\n";
        return 0;
    }
    if (cmd == "config") {
        Config cfg = Config::load();
        if (a.size() == 1) for (const auto& [k, v] : cfg.values()) std::cout << k << " = " << v << "\n";
        else if (a.size() == 2) std::cout << cfg.get(a[1]) << "\n";
        else { cfg.set(a[1], a[2]); cfg.save(); }
        return 0;
    }
    if (cmd == "command") {
        const auto plan = plan_guest(Config::load(), probe_host(), need_os(a, 1), runtime_dir());
        if (!plan.ok()) return die(plan.problems.front());
        for (const auto& h : plan.helpers) std::cout << shell_quote(h.argv) << "\n";
        std::cout << shell_quote(plan.qemu) << "\n";
        return 0;
    }
    if (cmd == "status" || cmd == "quit" || cmd == "next" || cmd == "switch" || cmd == "start" || cmd == "stop" || cmd == "kill") {
        std::string line = cmd;
        if (cmd == "switch" || cmd == "start" || cmd == "stop" || cmd == "kill") line += " " + std::string(slug(need_os(a, 1)));
        const auto r = send_command(runtime_dir(), line);
        if (!r) return die("not running (start it with: triados up)");
        std::cout << *r;
        return r->rfind("error", 0) == 0;
    }
    std::cerr << kUsage;
    return 2;
}

} // namespace

int main(int argc, char** argv) {
    try {
        return run({argv + 1, argv + argc});
    } catch (const std::exception& e) {
        return die(e.what());
    }
}
