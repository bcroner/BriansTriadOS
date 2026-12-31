#include "config.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <thread>
#include <fcntl.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif

namespace fs = std::filesystem;
namespace triados::core {
namespace {

std::string env(const char* name) {
    const char* v = std::getenv(name);
    return v ? v : "";
}

std::string trim(std::string s) {
    const auto a = s.find_first_not_of(" \t\r");
    if (a == std::string::npos) return "";
    return s.substr(a, s.find_last_not_of(" \t\r") - a + 1);
}

const std::map<std::string, std::string>& defaults() {
    static const std::map<std::string, std::string> d = [] {
        std::map<std::string, std::string> m{
            {"shared_dir", "auto"},      // ~/TriadShared
            {"accel", "auto"},           // auto = KVM/HVF required; tcg = slow software emulation
            {"audio", "auto"},           // auto | none | a QEMU audiodev driver name
            {"autostart", "linux,macos,win11"},
            {"resize_guest", "on"},      // match guest resolution to the window
            {"macos.osk_file", ""},      // Linux on Apple hardware only
            {"macos.bootloader", ""},    // Linux on Apple hardware only
        };
        for (OSKind os : kAllGuests) {
            const std::string p = std::string(slug(os)) + ".";
            m[p + "enabled"] = "on";
            m[p + "vcpus"] = "auto";
            m[p + "ram_mb"] = "auto";
            m[p + "disk_gb"] = os == OSKind::Windows11 ? "128" : "64";
            m[p + "disk"] = "auto";
            m[p + "install_iso"] = "";
            m[p + "drivers_iso"] = "";
            m[p + "gl"] = "off";
            m[p + "extra_args"] = "";
        }
        return m;
    }();
    return d;
}

bool ends_with(const std::string& s, std::string_view e) {
    return s.size() >= e.size() && s.compare(s.size() - e.size(), e.size(), e) == 0;
}

void validate(const std::string& key, const std::string& v) {
    if (!defaults().count(key)) throw std::invalid_argument("unknown setting: " + key);
    if (v.find('\n') != std::string::npos) throw std::invalid_argument(key + ": value must be one line");
    const bool on_off = ends_with(key, ".enabled") || ends_with(key, ".gl") || key == "resize_guest";
    if (on_off && v != "on" && v != "off") throw std::invalid_argument(key + ": use on or off");
    if (ends_with(key, ".vcpus") || ends_with(key, ".ram_mb") || ends_with(key, ".disk_gb")) {
        if (v == "auto" && !ends_with(key, ".disk_gb")) return;
        const bool digits = !v.empty() && v.size() <= 7 && std::all_of(v.begin(), v.end(), [](char c) { return c >= '0' && c <= '9'; });
        if (!digits || std::stoul(v) == 0) throw std::invalid_argument(key + ": use a positive whole number");
    }
    if (key == "accel" && v != "auto" && v != "tcg") throw std::invalid_argument("accel: use auto or tcg");
}

} // namespace

fs::path home_dir() {
    if (auto h = env("HOME"); !h.empty()) return h;
    if (const passwd* pw = getpwuid(getuid())) return pw->pw_dir;
    return "/";
}

uint64_t host_ram_mb() {
#if defined(__APPLE__)
    uint64_t bytes = 0;
    size_t len = sizeof bytes;
    sysctlbyname("hw.memsize", &bytes, &len, nullptr, 0);
    return bytes >> 20;
#else
    return (uint64_t(sysconf(_SC_PHYS_PAGES)) * uint64_t(sysconf(_SC_PAGESIZE))) >> 20;
#endif
}

uint64_t auto_ram_mb(OSKind os, const std::array<bool, kGuestCount>& enabled, uint64_t host) {
    constexpr std::array<uint64_t, kGuestCount> weight{1, 1, 2}, cap{8192, 8192, 16384};
    constexpr uint64_t floor_mb = 4096; // Windows 11's documented minimum, and a sane desktop floor
    const uint64_t reserve = std::max<uint64_t>(4096, host / 4);
    const uint64_t avail = host > reserve ? host - reserve : 0;
    uint64_t total = 0;
    for (OSKind g : kAllGuests)
        if (enabled[index_of(g)] || g == os) total += weight[index_of(g)];
    const uint64_t share = avail * weight[index_of(os)] / total / 512 * 512;
    return std::clamp(share, floor_mb, cap[index_of(os)]);
}

Config Config::load() {
    const auto dir = env("TRIADOS_STORAGE_DIR");
    return load(dir.empty() ? home_dir() / "TriadOS_VMs" : fs::path(dir));
}

Config Config::load(const fs::path& storage) {
    Config c;
    c.storage_ = fs::absolute(storage);
    c.values_ = defaults();
    std::ifstream in(c.file());
    std::string line;
    for (int n = 1; std::getline(in, line); ++n) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        const auto eq = line.find('=');
        try {
            if (eq == std::string::npos) throw std::invalid_argument("expected key = value");
            c.set(trim(line.substr(0, eq)), trim(line.substr(eq + 1)));
        } catch (const std::exception& e) {
            throw std::runtime_error(c.file().string() + ":" + std::to_string(n) + ": " + e.what());
        }
    }
    return c;
}

void Config::set(const std::string& key, const std::string& value) {
    validate(key, value);
    values_[key] = value;
}

std::string Config::get(const std::string& key) const {
    const auto it = values_.find(key);
    if (it == values_.end()) throw std::invalid_argument("unknown setting: " + key);
    return it->second;
}

void Config::save() const {
    fs::create_directories(storage_);
    const fs::path tmp = file().string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        out << "# BriansTriadOS settings. See README.md for what each one does.\n";
        for (const auto& [k, v] : values_) out << k << " = " << v << "\n";
        out.flush();
        if (!out) throw std::runtime_error("cannot write " + tmp.string());
    }
    fs::rename(tmp, file());
}

fs::path Config::shared_dir() const {
    if (auto e = env("TRIADOS_SHARED_DIR"); !e.empty()) return fs::absolute(e);
    const auto v = get("shared_dir");
    return v == "auto" ? home_dir() / "TriadShared" : fs::path(v);
}

GuestConfig Config::guest(OSKind os) const {
    const std::string p = std::string(slug(os)) + ".";
    std::array<bool, kGuestCount> enabled{};
    for (OSKind g : kAllGuests) enabled[index_of(g)] = get(std::string(slug(g)) + ".enabled") == "on";

    GuestConfig g;
    g.enabled = enabled[index_of(os)];
    const auto cpus = get(p + "vcpus"), ram = get(p + "ram_mb"), disk = get(p + "disk");
    g.vcpus = cpus == "auto" ? std::clamp(std::thread::hardware_concurrency() / 2, 2u, 4u) : uint32_t(std::stoul(cpus));
    g.ram_mb = ram == "auto" ? auto_ram_mb(os, enabled, host_ram_mb()) : std::stoul(ram);
    g.disk_gb = std::stoul(get(p + "disk_gb"));
    g.disk = disk == "auto" ? guest_dir(os) / "disk.img" : fs::path(disk);
    g.install_iso = get(p + "install_iso");
    g.drivers_iso = get(p + "drivers_iso");
    g.gl = get(p + "gl") == "on";
    g.extra_args = get(p + "extra_args");
    return g;
}

std::vector<std::string> provision(const Config& cfg) {
    std::vector<std::string> did;
    fs::create_directories(cfg.shared_dir());
    fs::create_directories(cfg.storage_dir());
    fs::permissions(cfg.storage_dir(), fs::perms::owner_all);
    did.push_back("shared folder  " + cfg.shared_dir().string());
    for (OSKind os : kAllGuests) {
        const auto g = cfg.guest(os);
        if (!g.enabled) continue;
#if !defined(__APPLE__)
        if (os == OSKind::MacOS && cfg.get("macos.bootloader").empty()) continue; // cannot run here
#endif
        fs::create_directories(cfg.guest_dir(os));
        fs::create_directories(g.disk.parent_path());
        const int fd = open(g.disk.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd < 0) {
            if (errno != EEXIST) throw std::runtime_error(g.disk.string() + ": " + std::strerror(errno));
            did.push_back("kept disk      " + g.disk.string());
            continue;
        }
        const int rc = ftruncate(fd, off_t(g.disk_gb) << 30);
        const int err = errno;
        close(fd);
        if (rc != 0) {
            fs::remove(g.disk);
            throw std::runtime_error(g.disk.string() + ": " + std::strerror(err));
        }
        did.push_back("created disk   " + g.disk.string() + " (" + std::to_string(g.disk_gb) + " GB, grows as used)");
    }
    if (!fs::exists(cfg.file())) {
        cfg.save();
        did.push_back("settings       " + cfg.file().string());
    }
    return did;
}

} // namespace triados::core
