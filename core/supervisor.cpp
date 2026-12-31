#include "supervisor.hpp"
#include "net_util.hpp"
#include <csignal>
#include <fstream>
#include <thread>
#include <sys/stat.h>
#include <sys/wait.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
namespace triados::core {
namespace {

std::string last_line(const fs::path& log) {
    std::ifstream in(log);
    std::string line, last;
    while (std::getline(in, line))
        if (line.find_first_not_of(" \t\r") != std::string::npos) last = line;
    return last.substr(0, 300);
}

bool exited(pid_t pid) {
    int st;
    const pid_t r = waitpid(pid, &st, WNOHANG);
    return r == pid || (r < 0 && errno == ECHILD);
}

void terminate(pid_t pid) {
    if (pid <= 0) return;
    kill(pid, SIGTERM);
    for (int i = 0; i < 40; ++i) {
        if (exited(pid)) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    kill(pid, SIGKILL);
    while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
}

bool read_reply(int fd, std::string& buf, Clock::time_point deadline) {
    // Skips asynchronous events; a reply has "return" or "error", the greeting has "QMP".
    for (;;) {
        for (size_t nl; (nl = buf.find('\n')) != std::string::npos;) {
            const std::string line = buf.substr(0, nl);
            buf.erase(0, nl + 1);
            if (line.find("\"event\"") != std::string::npos) continue;
            if (line.find("\"QMP\"") != std::string::npos || line.find("\"return\"") != std::string::npos) return true;
            if (line.find("\"error\"") != std::string::npos) return false;
        }
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        pollfd p{fd, POLLIN, 0};
        if (left <= 0 || ::poll(&p, 1, int(left)) <= 0) return false;
        char b[4096];
        const ssize_t n = recv(fd, b, sizeof b, 0);
        if (n <= 0) return false;
        buf.append(b, size_t(n));
    }
}

} // namespace

bool qmp_command(const fs::path& socket, const std::string& command) {
    const int fd = connect_unix(socket.string());
    if (fd < 0) return false;
    const auto deadline = Clock::now() + std::chrono::seconds(2);
    std::string buf;
    auto run = [&](const std::string& c) {
        const std::string m = "{\"execute\":\"" + c + "\"}\n";
        return send_all(fd, m.data(), m.size()) && read_reply(fd, buf, deadline);
    };
    const bool ok = read_reply(fd, buf, deadline) && run("qmp_capabilities") && run(command);
    close(fd);
    return ok;
}

GuestSupervisor::GuestSupervisor(Config cfg, HostInfo host, fs::path run)
    : cfg_(std::move(cfg)), host_(std::move(host)), run_(std::move(run)) {}

GuestSupervisor::~GuestSupervisor() {
    for (OSKind os : kAllGuests) force_stop(os);
}

pid_t GuestSupervisor::spawn(const std::vector<std::string>& argv, const fs::path& log, bool truncate) {
    const int out = open(log.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | (truncate ? O_TRUNC : O_APPEND), 0600);
    const int in = open("/dev/null", O_RDONLY | O_CLOEXEC);
    std::vector<char*> a;
    for (const auto& s : argv) a.push_back(const_cast<char*>(s.c_str()));
    a.push_back(nullptr);
    const long max_fd = std::min<long>(sysconf(_SC_OPEN_MAX), 4096);
#if defined(__linux__)
    const pid_t parent = getpid();
#endif
    const pid_t pid = fork();
    if (pid == 0) {
#if defined(__linux__)
        prctl(PR_SET_PDEATHSIG, SIGTERM); // if the workspace crashes, its guests do not linger
        if (getppid() != parent) _exit(1);
#endif
        setpgid(0, 0); // Ctrl+C in the terminal reaches us, and we shut guests down properly
        dup2(in, 0); dup2(out, 1); dup2(out, 2);
        for (int fd = 3; fd < max_fd; ++fd) close(fd);
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, nullptr);
        execv(a[0], a.data());
        _exit(127);
    }
    close(out);
    close(in);
    return pid;
}

void GuestSupervisor::cleanup(Guest& g) {
    for (pid_t h : g.helpers) terminate(h);
    g.helpers.clear();
    std::error_code ec;
    for (const auto& s : g.sockets) fs::remove(s, ec);
    g.sockets.clear();
    g.qemu = -1;
    g.ram_mb = 0;
}

bool GuestSupervisor::fail(Guest& g, std::string why) {
    cleanup(g);
    g.status.state = GuestState::Failed;
    g.status.message = std::move(why);
    return false;
}

bool GuestSupervisor::start(OSKind os) {
    Guest& g = guests_[index_of(os)];
    if (g.qemu > 0) return true;
    g.status = {};
    try {
        const LaunchPlan plan = plan_guest(cfg_, host_, os, run_);
        if (!plan.ok()) return fail(g, plan.problems.front());
        g.status.notes = plan.notes;
        g.status.vnc_socket = plan.vnc_socket;
        g.qmp = plan.qmp_socket;
        g.log = plan.log;

        uint64_t used = cfg_.guest(os).ram_mb;
        for (const auto& o : guests_) used += o.ram_mb;
        const uint64_t total = host_ram_mb();
        if (used + 1024 > total)
            return fail(g, "not enough memory: the running guests would need " + std::to_string(used) + " MB of " +
                               std::to_string(total) + " MB; stop one or lower " + std::string(slug(os)) + ".ram_mb");

        // If something still answers on this socket, another copy owns the disk.
        if (const int fd = connect_unix(plan.qmp_socket.string()); fd >= 0) {
            close(fd);
            g.status.state = GuestState::Failed;
            g.status.message = "already running in another BriansTriadOS";
            return false;
        }
        fs::create_directories(cfg_.shared_dir());
        if (os == OSKind::Windows11) fs::create_directories(cfg_.guest_dir(os) / "tpm");
        if (!fs::exists(plan.nvram)) {
            fs::copy_file(plan.nvram_template, plan.nvram);
            fs::permissions(plan.nvram, fs::perms::owner_read | fs::perms::owner_write);
        }
        g.sockets = {plan.vnc_socket, plan.qmp_socket};
        for (const auto& h : plan.helpers) g.sockets.push_back(h.socket);
        for (const auto& s : g.sockets) fs::remove(s);

        bool first = true;
        for (const auto& h : plan.helpers) {
            const pid_t pid = spawn(h.argv, plan.log, first);
            first = false;
            if (pid < 0) return fail(g, "cannot start " + h.name);
            g.helpers.push_back(pid);
            const auto deadline = Clock::now() + std::chrono::seconds(5);
            while (!fs::exists(h.socket)) {
                if (exited(pid) || Clock::now() > deadline) return fail(g, h.name + " did not start: " + last_line(plan.log));
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
        g.qemu = spawn(plan.qemu, plan.log, first);
        if (g.qemu < 0) return fail(g, "cannot start QEMU");
        g.ram_mb = cfg_.guest(os).ram_mb;
        g.started = Clock::now();
        g.status.state = GuestState::Running;
        return true;
    } catch (const std::exception& e) {
        return fail(g, e.what());
    }
}

void GuestSupervisor::stop(OSKind os) {
    Guest& g = guests_[index_of(os)];
    if (g.qemu <= 0 || g.status.state == GuestState::Stopping) return;
    g.status.state = GuestState::Stopping;
    g.stop_at = Clock::now() + grace;
    if (!qmp_command(g.qmp, "system_powerdown")) force_stop(os);
}

void GuestSupervisor::force_stop(OSKind os) {
    Guest& g = guests_[index_of(os)];
    if (g.qemu <= 0) return;
    qmp_command(g.qmp, "quit"); // flushes disk caches; terminate() is the fallback
    terminate(g.qemu);
    cleanup(g);
    g.status.state = GuestState::Stopped;
}

void GuestSupervisor::poll() {
    for (OSKind os : kAllGuests) {
        Guest& g = guests_[index_of(os)];
        if (g.qemu <= 0) continue;
        int st = 0;
        const pid_t r = waitpid(g.qemu, &st, WNOHANG);
        if (r == g.qemu) {
            const bool clean = WIFEXITED(st) && WEXITSTATUS(st) == 0;
            if (clean || g.status.state == GuestState::Stopping) {
                cleanup(g);
                g.status.state = GuestState::Stopped;
            } else {
                const std::string why = last_line(g.log);
                fail(g, "QEMU stopped: " + (why.empty() ? "see " + g.log.string() : why));
            }
        } else if (g.status.state == GuestState::Stopping && Clock::now() > g.stop_at) {
            force_stop(os);
        }
    }
}

bool GuestSupervisor::any_running() const {
    for (const auto& g : guests_)
        if (g.qemu > 0) return true;
    return false;
}

} // namespace triados::core
