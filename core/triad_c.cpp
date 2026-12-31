#include "triad_c.h"
#include "clipboard_wire.hpp"
#include "keymap.hpp"
#include "workspace.hpp"
#include <cstdlib>
#include <cstring>
#include <utility>

using namespace triados::core;

namespace {
char* dup(const std::string& s) {
    auto* p = static_cast<char*>(std::malloc(s.size() + 1));
    if (p) std::memcpy(p, s.c_str(), s.size() + 1);
    return p;
}
template <class F, class T> T guarded(F f, T fallback) {
    try { return f(); } catch (const std::exception&) { return fallback; }
}
template <class F> char* str(F f) { return guarded([&] { return dup(f()); }, static_cast<char*>(nullptr)); }
GuestConfig guest(const char* os) { return Config::load().guest(parse_os(os).value()); }
} // namespace

struct triad_display {
    RfbClient                  client;
    std::mutex                 mutex;
    std::optional<std::string> copied;
    explicit triad_display(const char* p) : client(p) {}
};
struct triad_clip_decoder { ClipFrameDecoder d; };

extern "C" {

void triad_free(void* p) { std::free(p); }

char* triad_config_get(const char* k) { return str([&] { return Config::load().get(k); }); }
bool triad_config_set(const char* k, const char* v) {
    return guarded([&] { auto c = Config::load(); c.set(k, v); c.save(); return true; }, false);
}
char* triad_storage_dir(void) { return str([] { return Config::load().storage_dir().string(); }); }
char* triad_shared_dir(void) { return str([] { return Config::load().shared_dir().string(); }); }
char* triad_guest_disk(const char* os) { return str([&] { return guest(os).disk.string(); }); }
uint32_t triad_guest_vcpus(const char* os) { return guarded([&] { return guest(os).vcpus; }, 2u); }
uint64_t triad_guest_ram_mb(const char* os) { return guarded([&] { return guest(os).ram_mb; }, uint64_t(4096)); }
char* triad_provision(void) {
    try { provision(Config::load()); return nullptr; } catch (const std::exception& e) { return dup(e.what()); }
}
char* triad_vnc_socket(const char* os) { return str([&] { return (runtime_dir() / (std::string(os) + ".vnc")).string(); }); }
char* triad_send_command(const char* line) {
    return guarded([&]() -> char* {
        const auto r = send_command(runtime_dir(), line);
        return r ? dup(*r) : nullptr;
    }, static_cast<char*>(nullptr));
}

triad_display* triad_display_open(const char* p) {
    auto* d = new triad_display(p);
    d->client.on_clipboard([d](const std::string& t) {
        std::lock_guard lk(d->mutex);
        d->copied = t;
    });
    d->client.start();
    return d;
}
void triad_display_close(triad_display* d) {
    if (d) d->client.stop();
    delete d;
}
bool triad_display_connected(triad_display* d) { return d->client.connected(); }
void triad_display_set_active(triad_display* d, bool a) { d->client.set_active(a); }
uint64_t triad_display_serial(triad_display* d) { return d->client.frame_serial(); }
bool triad_display_copy(triad_display* d, uint32_t* dst, size_t cap, int* w, int* h) {
    bool ok = false;
    d->client.with_frame([&](const FrameView& f) {
        *w = f.width;
        *h = f.height;
        const size_t n = size_t(f.width) * size_t(f.height);
        if (n > 0 && n <= cap && dst) { std::memcpy(dst, f.pixels, n * 4); ok = true; }
    });
    return ok;
}
void triad_display_mac_key(triad_display* d, uint16_t k, bool down) { d->client.key(hid_to_scancode(mac_key_to_hid(k)), down); }
void triad_display_pointer(triad_display* d, int x, int y, uint8_t b) { d->client.pointer(x, y, b); }
void triad_display_resize(triad_display* d, int w, int h) { d->client.request_size(w, h); }
void triad_display_set_clipboard(triad_display* d, const char* t) { d->client.set_clipboard(t); }
char* triad_display_take_clipboard(triad_display* d) {
    std::lock_guard lk(d->mutex);
    const auto t = std::exchange(d->copied, std::nullopt);
    return t ? dup(*t) : nullptr;
}

uint8_t* triad_clip_encode(const char* t, uint64_t seq, size_t* len) {
    ClipFrame f;
    f.sequence = seq;
    f.payload = t;
    if (f.payload.size() > kClipMaxLen) return nullptr;
    const auto b = encode_frame(f);
    auto* p = static_cast<uint8_t*>(std::malloc(b.size()));
    if (p) { std::memcpy(p, b.data(), b.size()); *len = b.size(); }
    return p;
}
triad_clip_decoder* triad_clip_decoder_new(void) { return new triad_clip_decoder; }
void triad_clip_decoder_free(triad_clip_decoder* d) { delete d; }
bool triad_clip_decoder_feed(triad_clip_decoder* d, const uint8_t* p, size_t n) { return d->d.feed(p, n); }
char* triad_clip_decoder_next(triad_clip_decoder* d) {
    while (auto f = d->d.next())
        if (f->mime == 0) return dup(f->payload);
    return nullptr;
}

} // extern "C"
