#pragma once
#include "triad_orchestrator.hpp"
#include <filesystem>
#include <map>
#include <vector>
#include <string>

namespace triados::core {

struct GuestConfig {
    bool                  enabled = true;
    uint32_t              vcpus = 2;
    uint64_t              ram_mb = 4096;
    uint64_t              disk_gb = 64;
    std::filesystem::path disk;
    std::filesystem::path install_iso;
    std::filesystem::path drivers_iso;
    bool                  gl = false;
    std::string           extra_args; // whitespace-separated, appended to the QEMU command
};

// Settings live in <storage>/triados.conf as "key = value" lines. "auto" sizes a guest to the
// machine it is on, and is worked out again on every load.
class Config {
public:
    // Reads the file if there is one; every setting has a default.
    static Config load();
    static Config load(const std::filesystem::path& storage_dir);

    void save() const;                       // writes atomically
    [[nodiscard]] std::string get(const std::string& key) const;
    void set(const std::string& key, const std::string& value); // throws on unknown key or bad value

    [[nodiscard]] GuestConfig guest(OSKind os) const;
    [[nodiscard]] std::filesystem::path shared_dir() const;
    [[nodiscard]] const std::filesystem::path& storage_dir() const { return storage_; }
    [[nodiscard]] std::filesystem::path guest_dir(OSKind os) const { return storage_ / std::string(slug(os)); }
    [[nodiscard]] std::filesystem::path file() const { return storage_ / "triados.conf"; }
    [[nodiscard]] const std::map<std::string, std::string>& values() const { return values_; }

private:
    std::filesystem::path              storage_;
    std::map<std::string, std::string> values_;
};

// Host memory split between the guests that are switched on, leaving a quarter for the host.
uint64_t auto_ram_mb(OSKind os, const std::array<bool, kGuestCount>& enabled, uint64_t host_ram_mb);

uint64_t host_ram_mb();
std::filesystem::path home_dir();

// Creates folders, sparse disk images and triados.conf. Never touches a disk that exists.
// Returns a line per thing done.
std::vector<std::string> provision(const Config& cfg);

} // namespace triados::core
