// Unit tests. A tiny in-process VNC server stands in for QEMU; tests/e2e.sh uses the real one.
#include "clipboard_bridge.hpp"
#include "clipboard_wire.hpp"
#include "guest_launch.hpp"
#include "keymap.hpp"
#include "net_util.hpp"
#include "supervisor.hpp"
#include "rfb_client.hpp"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <set>
#include <thread>
#include <zlib.h>

using namespace triados::core;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::cerr << __FILE__ << ":" << __LINE__ << ": " #x "\n"; ++failures; } } while (0)

static bool has(const std::vector<std::string>& v, const std::string& part) {
    return std::any_of(v.begin(), v.end(), [&](const std::string& s) { return s.find(part) != std::string::npos; });
}
static bool throws(const std::function<void()>& f) {
    try { f(); } catch (const std::exception&) { return true; }
    return false;
}
static bool eventually(const std::function<bool()>& f) {
    for (int i = 0; i < 500; ++i) { if (f()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
    return false;
}

static void test_focus_and_clipboard() {
    TriadOrchestrator o;
    CHECK(o.cycle_tab() == OSKind::MacOS && o.cycle_tab() == OSKind::Windows11 && o.cycle_tab() == OSKind::Linux);
    CHECK(o.cycle_tab(-1) == OSKind::Windows11);
    CrossOSBridge b;
    CHECK(b.publish(OSKind::Windows11, "x"));
    CHECK(!b.publish(OSKind::Linux, "x")); // the echo must not travel on
    CHECK(b.source() == OSKind::Windows11 && b.sequence() == 1);
    CHECK(!b.publish(std::nullopt, "") && b.publish(std::nullopt, "y"));
}

static void test_wire() {
    ClipFrame f{4, 2, 0, 0x1122334455667788ull, "h\xc3\xa9llo"};
    auto b = encode_frame(f);
    CHECK(b.size() == 34 && b[0] == 0x42 && b[3] == 0x54);
    auto two = b;
    two.insert(two.end(), b.begin(), b.end());
    ClipFrameDecoder d;
    int got = 0;
    for (uint8_t c : two) { // one byte at a time
        CHECK(d.feed(&c, 1));
        while (auto r = d.next()) { ++got; CHECK(r->payload == f.payload && r->sequence == f.sequence && r->source_cid == 4); }
    }
    CHECK(got == 2);
    ClipFrameDecoder huge;
    auto h = b;
    h[27] = 0xff; // claims a 4 GB payload
    CHECK(!huge.feed(h.data(), h.size()) && !huge.next());
}

static void test_keys() {
    CHECK(hid_to_scancode(0x04) == 0x1e && hid_to_scancode(0x1d) == 0x2c && hid_to_scancode(0x27) == 0x0b);
    CHECK(hid_to_scancode(0xe3) == 0xdb && hid_to_scancode(0x52) == 0xc8 && hid_to_scancode(0x65) == 0xdd && hid_to_scancode(999) == 0);
    CHECK(mac_key_to_hid(0x00) == 0x04 && mac_key_to_hid(0x24) == 0x28 && mac_key_to_hid(0x30) == 0x2b && mac_key_to_hid(0x7e) == 0x52);
    CHECK(mac_key_to_hid(0x33) == 0x2a && mac_key_to_hid(0x35) == 0x29 && mac_key_to_hid(0x37) == 0xe3 && mac_key_to_hid(0x7a) == 0x3a);
    std::set<int> seen; // no two Mac keys may collapse into one, apart from the two '=' keys
    int dup = 0;
    for (uint32_t k = 0; k < 0x80; ++k) if (int h = mac_key_to_hid(k)) { CHECK(hid_to_scancode(uint32_t(h)) != 0 || h > 0x65); dup += !seen.insert(h).second; }
    CHECK(dup == 1);
}

static void test_config(const fs::path& tmp) {
    std::array<bool, 3> all{true, true, true};
    CHECK(auto_ram_mb(OSKind::Linux, all, 24576) == 4608 && auto_ram_mb(OSKind::Windows11, all, 24576) == 9216);
    CHECK(auto_ram_mb(OSKind::Windows11, all, 131072) == 16384 && auto_ram_mb(OSKind::Linux, all, 8192) == 4096);
    for (uint64_t gb : {24, 32, 64, 128}) { // three guests at once must always leave the host room
        uint64_t sum = 0;
        for (OSKind os : kAllGuests) sum += auto_ram_mb(os, all, gb * 1024);
        CHECK(sum <= gb * 1024 * 3 / 4);
    }
    auto c = Config::load(tmp / "vm, one");
    c.set("shared_dir", (tmp / "shared").string());
    c.set("linux.disk_gb", "1");
    c.set("linux.ram_mb", "512");
    CHECK(throws([&] { c.set("nope", "1"); }) && throws([&] { c.set("linux.ram_mb", "-5"); }) && throws([&] { c.set("linux.gl", "yes"); }));
    provision(c);
    const auto disk = c.guest(OSKind::Linux).disk;
    CHECK(fs::file_size(disk) == 1ull << 30);
    { std::ofstream(disk, std::ios::in | std::ios::binary) << "data"; }
    provision(c); // must not wipe it
    char buf[4]{};
    std::ifstream(disk).read(buf, 4);
    CHECK(std::string(buf, 4) == "data");
    CHECK(Config::load(tmp / "vm, one").guest(OSKind::Linux).ram_mb == 512);
    { std::ofstream(c.file(), std::ios::app) << "garbage\n"; }
    CHECK(throws([&] { Config::load(tmp / "vm, one"); }));
}

static HostInfo fake_host() {
    HostInfo h;
    h.hw_accel = h.has_vdagent = true;
    h.qemu = "/q"; h.swtpm = "/s"; h.virtiofsd = "/v";
    h.uefi = h.uefi_secure = {"/code", "/vars"};
    h.audio = "none";
    return h;
}

static void test_plans(const fs::path& tmp) {
    auto c = Config::load(tmp / "plans, x");
    c.set("shared_dir", (tmp / "shared").string());
    provision(c);
    HostInfo h = fake_host();
    auto lin = plan_guest(c, h, OSKind::Linux, "/run/t");
    CHECK(lin.ok() && has(lin.qemu, "accel=kvm") && has(lin.qemu, "vhost-user-fs-pci") && has(lin.qemu, "plans,, x"));
    CHECK(lin.helpers.size() == 1);
    auto win = plan_guest(c, h, OSKind::Windows11, "/run/t");
    CHECK(win.ok() && has(win.qemu, "tpm-crb") && has(win.qemu, "smm=on") && has(win.qemu, "nvme") && win.helpers.size() == 2);
    for (const auto* p : {&lin, &win}) for (const auto& a : p->qemu) CHECK(a.find("0.0.0.0") == std::string::npos);

    CHECK(!plan_guest(c, h, OSKind::MacOS, "/run/t").ok()); // not an Apple computer
    HostInfo no = h; no.hw_accel = false; no.accel_problem = "no kvm";
    CHECK(plan_guest(c, no, OSKind::Linux, "/run/t").problems == std::vector<std::string>{"no kvm"});
    HostInfo notpm = h; notpm.swtpm = "";
    CHECK(!plan_guest(c, notpm, OSKind::Windows11, "/run/t").ok() && plan_guest(c, notpm, OSKind::Linux, "/run/t").ok());

    HostInfo m = h; m.is_mac = m.is_arm = m.apple_hardware = true; m.virtiofsd = "";
    auto mw = plan_guest(c, m, OSKind::Windows11, "/run/t");
    CHECK(mw.ok() && has(mw.qemu, "accel=hvf") && has(mw.qemu, "ramfb") && has(mw.qemu, "tpm-tis-device,tpmdev=tpm0,ppi=off") && !has(mw.qemu, "memfd"));
    CHECK(shell_quote({"a b", "it's", "ok"}) == "'a b' 'it'\\''s' ok");
}

// Speaks just enough of QEMU's side of RFB to check what the client sends and shows.
struct FakeVnc {
    int listen_fd, fd = -1;
    explicit FakeVnc(const std::string& path) {
        sockaddr_un a;
        fill_addr(a, path);
        listen_fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (bind(listen_fd, reinterpret_cast<sockaddr*>(&a), sizeof a) || listen(listen_fd, 1)) std::abort();
    }
    ~FakeVnc() { close(fd); close(listen_fd); }
    std::string get(size_t n) {
        std::string s(n, 0);
        size_t have = 0;
        while (have < n) { const ssize_t r = recv(fd, s.data() + have, n - have, 0); if (r <= 0) return ""; have += size_t(r); }
        return s;
    }
    void put(const std::string& s) { send_all(fd, s.data(), s.size()); }
    static std::string be(uint32_t v, int n) { std::string s; while (n--) s += char(v >> (8 * n)); return s; }
    static std::string rect(int x, int y, int w, int h, int32_t e) { return be(x, 2) + be(y, 2) + be(w, 2) + be(h, 2) + be(uint32_t(e), 4); }
    void handshake() {
        fd = accept(listen_fd, nullptr, nullptr);
        put("RFB 003.008\n"); get(12);
        put(std::string("\1\1", 2)); get(1);
        put(be(0, 4)); get(1);
        put(be(4, 2) + be(2, 2) + std::string(16, 0) + be(2, 4) + "vm");
        get(20);
        const auto e = get(4);
        get(size_t(uint8_t(e[3])) * 4);
        get(10);
    }
};

static void test_rfb(const fs::path& tmp) {
    const std::string path = (tmp / "v").string();
    FakeVnc s(path);
    RfbClient c(path);
    std::mutex m;
    std::string copied;
    c.on_clipboard([&](const std::string& t) { std::lock_guard lk(m); copied = t; });
    c.set_active(true);
    c.start();
    s.handshake();
    using F = FakeVnc;
    const std::string px("\x10\x20\x30\x00", 4);
    std::string row;
    for (int i = 0; i < 4; ++i) row += px;
    // ext-key marker, top row raw, copied to the row below
    s.put(std::string("\0\0", 2) + F::be(3, 2) + F::rect(0, 0, 4, 2, -258) + F::rect(0, 0, 4, 1, 0) + row + F::rect(0, 1, 4, 1, 1) + F::be(0, 4));
    CHECK(s.get(10)[1] == 1); // asks for the next change
    c.with_frame([&](const FrameView& f) { CHECK(f.width == 4 && f.height == 2 && f.pixels[0] == 0x302010 && f.pixels[7] == 0x302010); });

    c.key(0x1e, true);
    CHECK(s.get(12) == std::string("\xff\0\0\1", 4) + F::be(0, 4) + F::be(0x1e, 4));
    c.pointer(3, 1, 1);
    CHECK(s.get(6) == std::string("\5\1\0\3\0\1", 6));

    // Clipboard, both ways, with text that plain VNC cannot carry.
    const std::string uni = "\xe2\x82\xac \xe6\x97\xa5\xe6\x9c\xac";
    s.put(std::string("\3\0\0\0", 4) + F::be(uint32_t(-8), 4) + F::be(1u << 24 | 1, 4) + F::be(0, 4));
    s.get(16);
    c.set_clipboard(uni);
    CHECK(s.get(12).substr(8) == F::be(1u << 27 | 1, 4));
    s.put(std::string("\3\0\0\0", 4) + F::be(uint32_t(-4), 4) + F::be(1u << 25 | 1, 4));
    auto hdr = s.get(8);
    const uint32_t n = uint32_t(-int32_t(uint32_t(uint8_t(hdr[6])) << 8 | uint8_t(hdr[7]) | 0xffff0000u));
    auto body = s.get(n);
    std::string plain(256, 0);
    uLongf pl = 256;
    CHECK(uncompress(reinterpret_cast<Bytef*>(plain.data()), &pl, reinterpret_cast<const Bytef*>(body.data() + 4), uLong(n - 4)) == Z_OK);
    CHECK(plain.substr(4, uni.size()) == uni);
    const std::string raw = F::be(uint32_t(uni.size() + 6), 4) + uni + "\r\nok" + '\0' + '\0';
    std::string z(256, 0);
    uLongf zl = 256;
    compress(reinterpret_cast<Bytef*>(z.data()), &zl, reinterpret_cast<const Bytef*>(raw.data()), uLong(raw.size()));
    z.resize(zl);
    s.put(std::string("\3\0\0\0", 4) + F::be(uint32_t(-int32_t(4 + zl)), 4) + F::be(1u << 28 | 1, 4) + z);
    CHECK(eventually([&] { std::lock_guard lk(m); return copied == uni + "\nok"; }));

    // A hostile rectangle outside the screen must end the session, not corrupt memory.
    s.put(std::string("\0\0", 2) + F::be(1, 2) + F::rect(3, 0, 4, 1, 0) + row);
    CHECK(eventually([&] { return !c.connected(); }));
}

static void test_supervisor(const fs::path& tmp) {
    auto c = Config::load(tmp / "sup");
    c.set("shared_dir", (tmp / "shared").string());
    c.set("linux.ram_mb", "128");
    provision(c);
    const fs::path run = tmp / "r";
    fs::create_directories(run);
    { std::ofstream(tmp / "vars") << "v"; std::ofstream(tmp / "code") << "c"; }
    const auto script = tmp / "fake-qemu";
    { std::ofstream(script) << "#!/bin/sh\necho 'boom: disk on fire' >&2\nexit 1\n"; }
    fs::permissions(script, fs::perms::owner_all);
    HostInfo h = fake_host();
    h.virtiofsd = "";
    h.qemu = script.string();
    h.uefi = {(tmp / "code").string(), (tmp / "vars").string()};
    {
        GuestSupervisor s(c, h, run);
        CHECK(s.start(OSKind::Linux));
        CHECK(eventually([&] { s.poll(); return s.status(OSKind::Linux).state == GuestState::Failed; }));
        CHECK(s.status(OSKind::Linux).message.find("disk on fire") != std::string::npos);
        CHECK(!s.start(OSKind::MacOS) && !s.any_running());
    }
    { std::ofstream(script) << "#!/bin/sh\nexec sleep 60\n"; }
    {
        GuestSupervisor s(c, h, run);
        CHECK(s.start(OSKind::Linux) && s.any_running());
        s.stop(OSKind::Linux); // no control socket to ask politely, so it is ended
        CHECK(!s.any_running() && s.status(OSKind::Linux).state == GuestState::Stopped);
    }
    c.set("linux.ram_mb", "9000000");
    GuestSupervisor big(c, h, run);
    CHECK(!big.start(OSKind::Linux) && big.status(OSKind::Linux).message.find("not enough memory") == 0);
}

int main() {
    std::string t = (fs::temp_directory_path() / "triadXXXXXX").string();
    if (!mkdtemp(t.data())) return 1;
    unsetenv("TRIADOS_SHARED_DIR");
    test_focus_and_clipboard();
    test_wire();
    test_keys();
    test_config(t);
    test_plans(t);
    test_rfb(t);
    test_supervisor(t);
    fs::remove_all(t);
    std::cout << (failures ? "FAILED\n" : "all core tests passed\n");
    return failures != 0;
}
