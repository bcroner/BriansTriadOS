#pragma once
#include "clipboard_bridge.hpp"
#include "rfb_client.hpp"
#include "supervisor.hpp"
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>

namespace triados::core {

// The running session: guests, which one is on screen, the shared clipboard, and the control
// socket that "triados switch / status / stop" talk to. Everything but the clipboard inbox
// belongs to one thread, which calls tick().
class Workspace {
public:
    // With attach_displays false nothing connects to the guests' screens (headless use).
    Workspace(Config cfg, HostInfo host, std::filesystem::path run_dir, bool attach_displays);
    ~Workspace();

    void tick();
    void start(OSKind os);
    void switch_to(OSKind os);
    void cycle(int step = 1);

    void host_copied(const std::string& text);              // the host desktop's clipboard changed
    std::optional<std::string> take_clipboard_for_host();   // a guest copied something

    void request_quit() { quitting_ = true; }
    [[nodiscard]] bool quitting() const { return quitting_; }

    [[nodiscard]] TriadOrchestrator& focus() { return orch_; }
    [[nodiscard]] GuestSupervisor& guests() { return sup_; }
    [[nodiscard]] RfbClient* display(OSKind os) { return displays_[index_of(os)].get(); }
    [[nodiscard]] std::string handle_command(const std::string& line);

private:
    void listen();
    void serve_control();
    void forward(std::optional<OSKind> from, const std::string& text);

    GuestSupervisor                                     sup_;
    std::filesystem::path                               run_;
    TriadOrchestrator                                   orch_;
    CrossOSBridge                                       bridge_;
    std::array<std::unique_ptr<RfbClient>, kGuestCount> displays_;
    int                                                 listen_fd_ = -1;
    bool                                                quitting_ = false;
    std::optional<std::string>                          for_host_;

    std::mutex                                  inbox_mutex_;
    std::vector<std::pair<OSKind, std::string>> inbox_; // filled by display threads
};

// Sends one command to a running workspace. nullopt: none is running.
std::optional<std::string> send_command(const std::filesystem::path& run_dir, const std::string& line);

} // namespace triados::core
