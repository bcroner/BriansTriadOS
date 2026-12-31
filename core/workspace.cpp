#include "workspace.hpp"
#include "net_util.hpp"
#include <sstream>
#include <stdexcept>
#include <utility>

namespace triados::core {
namespace {

std::filesystem::path control_path(const std::filesystem::path& run) { return run / "control"; }

// Reads up to a newline or end of stream, bounded in size and time.
std::string read_line(int fd, int timeout_ms, size_t limit, bool to_eof) {
    std::string s;
    char b[1024];
    pollfd p{fd, POLLIN, 0};
    while (s.size() < limit && ::poll(&p, 1, timeout_ms) > 0) {
        const ssize_t n = recv(fd, b, sizeof b, 0);
        if (n <= 0) break;
        s.append(b, size_t(n));
        if (!to_eof && s.find('\n') != std::string::npos) return s.substr(0, s.find('\n'));
    }
    return s;
}

} // namespace

Workspace::Workspace(Config cfg, HostInfo host, std::filesystem::path run, bool attach)
    : sup_(std::move(cfg), std::move(host), run), run_(std::move(run)) {
    listen(); // first: it also proves that no other workspace is using this directory
    if (!attach) return;
    for (OSKind os : kAllGuests) {
        auto& d = displays_[index_of(os)];
        d = std::make_unique<RfbClient>((run_ / (std::string(slug(os)) + ".vnc")).string());
        d->on_clipboard([this, os](const std::string& t) {
            std::lock_guard lk(inbox_mutex_);
            inbox_.emplace_back(os, t);
        });
        d->start();
    }
    display(orch_.active())->set_active(true);
}

Workspace::~Workspace() {
    for (auto& d : displays_) d.reset();
    if (listen_fd_ >= 0) {
        close(listen_fd_);
        unlink(control_path(run_).c_str());
    }
}

void Workspace::listen() {
    const std::string path = control_path(run_).string();
    if (const int fd = connect_unix(path); fd >= 0) {
        close(fd);
        throw std::runtime_error("BriansTriadOS is already running (try: triados status)");
    }
    unlink(path.c_str());
    sockaddr_un a;
    if (!fill_addr(a, path)) throw std::runtime_error("socket path too long: " + path);
    listen_fd_ = socket(AF_UNIX, SOCK_STREAM, 0);
    prepare_socket(listen_fd_);
    fcntl(listen_fd_, F_SETFL, O_NONBLOCK);
    if (bind(listen_fd_, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || ::listen(listen_fd_, 8) != 0)
        throw std::runtime_error("cannot listen on " + path + ": " + std::strerror(errno));
}

void Workspace::start(OSKind os) { sup_.start(os); }

void Workspace::switch_to(OSKind os) {
    if (auto* d = display(orch_.active())) d->set_active(false);
    orch_.focus(os);
    if (auto* d = display(os)) d->set_active(true);
}

void Workspace::cycle(int step) {
    TriadOrchestrator next = orch_;
    switch_to(next.cycle_tab(step));
}

void Workspace::forward(std::optional<OSKind> from, const std::string& text) {
    if (!bridge_.publish(from, text)) return;
    for (OSKind os : kAllGuests)
        if (from != os)
            if (auto* d = display(os)) d->set_clipboard(text);
    if (from) for_host_ = text;
}

void Workspace::host_copied(const std::string& text) { forward(std::nullopt, text); }

std::optional<std::string> Workspace::take_clipboard_for_host() { return std::exchange(for_host_, std::nullopt); }

std::string Workspace::handle_command(const std::string& line) {
    std::istringstream in(line);
    std::string cmd, arg;
    in >> cmd >> arg;
    if (cmd == "quit") { request_quit(); return "ok: shutting guests down\n"; }
    if (cmd == "status") {
        std::ostringstream out;
        for (OSKind os : kAllGuests) {
            const auto& s = sup_.status(os);
            out << (os == orch_.active() ? "* " : "  ") << slug(os) << "  " << state_name(s.state);
            if (!s.message.empty()) out << "  " << s.message;
            out << "\n";
            for (const auto& n : s.notes) out << "      note: " << n << "\n";
        }
        return out.str();
    }
    if (cmd == "next") { cycle(); return "ok: " + std::string(slug(orch_.active())) + "\n"; }
    const auto os = parse_os(arg);
    if (!os) return "error: expected linux, macos or win11\n";
    if (cmd == "switch") { switch_to(*os); return "ok: " + std::string(slug(*os)) + "\n"; }
    if (cmd == "start") {
        return sup_.start(*os) ? "ok: starting\n" : "error: " + sup_.status(*os).message + "\n";
    }
    if (cmd == "stop") { sup_.stop(*os); return "ok: stopping\n"; }
    if (cmd == "kill") { sup_.force_stop(*os); return "ok: stopped\n"; }
    return "error: unknown command " + cmd + "\n";
}

void Workspace::serve_control() {
    for (int fd; (fd = accept(listen_fd_, nullptr, nullptr)) >= 0; close(fd)) {
        prepare_socket(fd);
        fcntl(fd, F_SETFL, 0);
        const std::string line = read_line(fd, 200, 512, false);
        if (line.empty()) continue; // somebody checking whether we are here
        const std::string reply = handle_command(line);
        send_all(fd, reply.data(), reply.size());
    }
}

void Workspace::tick() {
    sup_.poll();
    serve_control();
    std::vector<std::pair<OSKind, std::string>> in;
    {
        std::lock_guard lk(inbox_mutex_);
        in.swap(inbox_);
    }
    for (const auto& [os, text] : in) forward(os, text);
}

std::optional<std::string> send_command(const std::filesystem::path& run, const std::string& line) {
    const int fd = connect_unix(control_path(run).string());
    if (fd < 0) return std::nullopt;
    const std::string m = line + "\n";
    std::string reply;
    if (send_all(fd, m.data(), m.size())) reply = read_line(fd, 15000, 65536, true);
    close(fd);
    return reply;
}

} // namespace triados::core
