#include "rfb_client.hpp"
#include "net_util.hpp"
#include <algorithm>
#include <chrono>
#include <zlib.h>

namespace triados::core {
namespace {

constexpr int32_t kRaw = 0, kCopyRect = 1, kDesktopSize = -223, kExtDesktopSize = -308, kExtKey = -258, kRichCursor = -239;
constexpr uint32_t kExtClipboard = 0xC0A1E5CE;
constexpr uint32_t kText = 1u << 0, kCaps = 1u << 24, kRequest = 1u << 25, kPeek = 1u << 26, kNotify = 1u << 27, kProvide = 1u << 28;
constexpr size_t   kMaxClip = 16u << 20;
constexpr int      kMaxDim = 16384;

struct Out {
    std::vector<uint8_t> b;
    Out& u8(uint32_t v) { b.push_back(uint8_t(v)); return *this; }
    Out& u16(uint32_t v) { return u8(v >> 8).u8(v); }
    Out& u32(uint32_t v) { return u16(v >> 16).u16(v); }
};

uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

// Bounded, because the length inside a compressed message is whatever the guest says it is.
bool inflate_bounded(const uint8_t* in, size_t n, std::vector<uint8_t>& out, size_t limit) {
    z_stream z{};
    if (inflateInit(&z) != Z_OK) return false;
    z.next_in = const_cast<uint8_t*>(in);
    z.avail_in = uInt(n);
    int rc = Z_OK;
    uint8_t buf[65536];
    while (rc == Z_OK) {
        z.next_out = buf;
        z.avail_out = sizeof buf;
        rc = inflate(&z, Z_SYNC_FLUSH);
        const size_t got = sizeof buf - z.avail_out;
        if (out.size() + got > limit) { rc = Z_DATA_ERROR; break; }
        out.insert(out.end(), buf, buf + got);
        if (got == 0 && z.avail_in == 0) break;
    }
    inflateEnd(&z);
    return rc == Z_OK || rc == Z_STREAM_END || rc == Z_BUF_ERROR;
}

std::string utf8_to_latin1(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        const auto c = uint8_t(s[i]);
        if (c < 0x80) out += char(c);
        else if ((c == 0xc2 || c == 0xc3) && i + 1 < s.size()) out += char(((c & 3) << 6) | (uint8_t(s[++i]) & 0x3f));
        else if ((c & 0xc0) != 0x80) out += '?';
    }
    return out;
}

std::string latin1_to_utf8(const std::string& s) {
    std::string out;
    for (char ch : s) {
        const auto c = uint8_t(ch);
        if (c < 0x80) out += ch;
        else { out += char(0xc0 | (c >> 6)); out += char(0x80 | (c & 0x3f)); }
    }
    return out;
}

} // namespace

RfbClient::RfbClient(std::string p) : path_(std::move(p)) {}
RfbClient::~RfbClient() { stop(); }

void RfbClient::start() {
    if (thread_.joinable()) return;
    quit_ = false;
    thread_ = std::thread([this] { run(); });
}

void RfbClient::stop() {
    quit_ = true;
    {
        std::lock_guard lk(send_mutex_);
        if (fd_ >= 0) shutdown(fd_, SHUT_RDWR);
    }
    if (thread_.joinable()) thread_.join();
}

void RfbClient::run() {
    while (!quit_) {
        const int fd = connect_unix(path_);
        if (fd >= 0) {
            {
                std::lock_guard lk(send_mutex_);
                fd_ = fd;
            }
            if (!quit_) {
                try { session(); } catch (const Closed&) {}
            }
            connected_ = false;
            std::lock_guard lk(send_mutex_);
            close(fd_);
            fd_ = -1;
        }
        for (int i = 0; i < 5 && !quit_; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

void RfbClient::read(void* p, size_t n) {
    auto* d = static_cast<uint8_t*>(p);
    while (n > 0) {
        const ssize_t r = recv(fd_, d, n, 0); // fd_ only changes on this thread
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) throw Closed{};
        d += r;
        n -= size_t(r);
    }
}
uint8_t  RfbClient::r8() { uint8_t v; read(&v, 1); return v; }
uint16_t RfbClient::r16() { uint8_t b[2]; read(b, 2); return uint16_t(b[0] << 8 | b[1]); }
uint32_t RfbClient::r32() { uint8_t b[4]; read(b, 4); return be32(b); }
void RfbClient::skip(size_t n) {
    uint8_t b[4096];
    while (n > 0) { const size_t k = std::min(n, sizeof b); read(b, k); n -= k; }
}
void RfbClient::send(const std::vector<uint8_t>& b) {
    std::lock_guard lk(send_mutex_);
    if (fd_ >= 0 && !send_all(fd_, b.data(), b.size())) shutdown(fd_, SHUT_RDWR); // reader notices
}

void RfbClient::session() {
    ext_key_ = ext_clip_ = ext_size_ = false;
    char ver[12];
    read(ver, 12);
    if (std::memcmp(ver, "RFB 003.", 8) != 0) throw Closed{};
    const std::string v = "RFB 003.008\n";
    send({v.begin(), v.end()});
    std::vector<uint8_t> types(r8());
    if (types.empty()) throw Closed{};
    read(types.data(), types.size());
    if (std::find(types.begin(), types.end(), uint8_t(1)) == types.end()) throw Closed{};
    send({1});
    if (r32() != 0) throw Closed{};
    send({1}); // shared
    const int w = r16(), h = r16();
    skip(16);
    const uint32_t name = r32();
    if (name > 4096) throw Closed{};
    skip(name);

    Out o;
    o.u8(0).u8(0).u8(0).u8(0);                                                 // SetPixelFormat
    o.u8(32).u8(24).u8(0).u8(1).u16(255).u16(255).u16(255).u8(16).u8(8).u8(0).u8(0).u8(0).u8(0);
    const uint32_t enc[] = {uint32_t(kCopyRect), uint32_t(kRaw), uint32_t(kExtDesktopSize), uint32_t(kDesktopSize),
                            uint32_t(kExtKey), uint32_t(kRichCursor), kExtClipboard};
    o.u8(2).u8(0).u16(std::size(enc));                                         // SetEncodings
    for (uint32_t e : enc) o.u32(e);
    send(o.b);
    resize(w, h);
    connected_ = true;
    // One request even when hidden: it makes the server announce what it supports.
    request_update(false);

    while (!quit_) {
        switch (r8()) {
            case 0: framebuffer_update(); break;
            case 1: { skip(3); skip(size_t(r16()) * 6); break; }
            case 2: break;
            case 3: server_cut_text(); break;
            default: throw Closed{};
        }
    }
}

void RfbClient::resize(int w, int h) {
    if (w <= 0 || h <= 0 || w > kMaxDim || h > kMaxDim) throw Closed{};
    std::lock_guard lk(frame_mutex_);
    if (w == w_ && h == h_) return;
    w_ = w; h_ = h;
    fb_.assign(size_t(w) * size_t(h), 0);
    ++serial_;
}

void RfbClient::request_update(bool incremental) {
    int w, h;
    { std::lock_guard lk(frame_mutex_); w = w_; h = h_; }
    send(Out{}.u8(3).u8(incremental).u16(0).u16(0).u16(uint32_t(w)).u16(uint32_t(h)).b);
}

void RfbClient::set_active(bool a) {
    if (active_.exchange(a) != a && a && connected_) request_update(false);
}

void RfbClient::framebuffer_update() {
    skip(1);
    const int n = r16();
    bool full = false;
    std::vector<uint32_t> tmp;
    for (int i = 0; i < n; ++i) {
        const int x = r16(), y = r16(), w = r16(), h = r16();
        const auto enc = int32_t(r32());
        // w_ and h_ are written only on this thread, so reading them here needs no lock.
        const bool inside = x + w <= w_ && y + h <= h_;
        if (enc == kRaw) {
            if (!inside) throw Closed{};
            tmp.resize(size_t(w) * size_t(h));
            read(tmp.data(), tmp.size() * 4);
            std::lock_guard lk(frame_mutex_);
            for (int r = 0; r < h; ++r)
                std::copy_n(tmp.data() + size_t(r) * size_t(w), w, fb_.data() + size_t(y + r) * size_t(w_) + x);
        } else if (enc == kCopyRect) {
            const int sx = r16(), sy = r16();
            if (!inside || sx + w > w_ || sy + h > h_) throw Closed{};
            std::lock_guard lk(frame_mutex_);
            for (int k = 0; k < h; ++k) {
                const int r = sy < y ? h - 1 - k : k; // the rectangles may overlap
                std::memmove(fb_.data() + size_t(y + r) * size_t(w_) + x, fb_.data() + size_t(sy + r) * size_t(w_) + sx, size_t(w) * 4);
            }
        } else if (enc == kDesktopSize) {
            resize(w, h);
            full = true;
        } else if (enc == kExtDesktopSize) {
            const int screens = r8();
            skip(3 + size_t(screens) * 16);
            const bool first = !ext_size_.exchange(true);
            if (y == 0) { resize(w, h); full = true; } // y is the status; 0 = accepted
            if (first) {
                int ww, wh;
                { std::lock_guard lk(clip_mutex_); ww = want_w_; wh = want_h_; }
                if (ww > 0) request_size(ww, wh);
            }
        } else if (enc == kExtKey) {
            ext_key_ = true;
        } else if (enc == kRichCursor) {
            if (w > 1024 || h > 1024) throw Closed{};
            GuestCursor c;
            c.width = w; c.height = h; c.hot_x = x; c.hot_y = y;
            std::vector<uint32_t> px(size_t(w) * size_t(h));
            read(px.data(), px.size() * 4);
            const size_t stride = (size_t(w) + 7) / 8;
            std::vector<uint8_t> mask(stride * size_t(h));
            read(mask.data(), mask.size());
            bool any = false;
            for (size_t r = 0; r < size_t(h); ++r)
                for (size_t k = 0; k < size_t(w); ++k) {
                    auto& p = px[r * size_t(w) + k];
                    const bool on = mask[r * stride + k / 8] >> (7 - k % 8) & 1;
                    any |= on;
                    p = on ? p | 0xff000000u : 0;
                }
            if (any) c.argb = std::move(px);
            std::lock_guard lk(frame_mutex_);
            c.serial = cursor_.serial + 1;
            cursor_ = std::move(c);
        } else {
            throw Closed{}; // we never asked for it, so its length is unknown
        }
    }
    ++serial_;
    if (active_) request_update(!full);
}

void RfbClient::with_frame(const std::function<void(const FrameView&)>& fn) const {
    std::lock_guard lk(frame_mutex_);
    fn(FrameView{fb_.data(), w_, h_, serial_});
}

GuestCursor RfbClient::cursor() const {
    std::lock_guard lk(frame_mutex_);
    return cursor_;
}

void RfbClient::key(uint8_t sc, bool down) {
    if (sc == 0 || !connected_ || !ext_key_) return;
    send(Out{}.u8(255).u8(0).u16(down).u32(0).u32(sc).b);
}

void RfbClient::pointer(int x, int y, uint8_t buttons) {
    if (!connected_) return;
    send(Out{}.u8(5).u8(buttons).u16(uint32_t(std::clamp(x, 0, 65535))).u16(uint32_t(std::clamp(y, 0, 65535))).b);
}

void RfbClient::request_size(int w, int h) {
    if (w < 320 || h < 200 || w > kMaxDim || h > kMaxDim) return;
    { std::lock_guard lk(clip_mutex_); want_w_ = w; want_h_ = h; }
    if (!connected_ || !ext_size_) return;
    { std::lock_guard lk(frame_mutex_); if (w == w_ && h == h_) return; }
    send(Out{}.u8(251).u8(0).u16(uint32_t(w)).u16(uint32_t(h)).u8(1).u8(0).u32(0).u16(0).u16(0).u16(uint32_t(w)).u16(uint32_t(h)).u32(0).b);
}

// ---- clipboard ---------------------------------------------------------------------------------

namespace {
std::vector<uint8_t> cut_text(uint32_t flags, const std::vector<uint8_t>& body) {
    Out o;
    o.u8(6).u8(0).u8(0).u8(0).u32(uint32_t(-int32_t(4 + body.size()))).u32(flags);
    o.b.insert(o.b.end(), body.begin(), body.end());
    return o.b;
}
} // namespace

void RfbClient::set_clipboard(const std::string& utf8) {
    if (utf8.size() > kMaxClip) return;
    { std::lock_guard lk(clip_mutex_); clip_ = utf8; }
    if (!connected_) return;
    if (ext_clip_) {
        send(cut_text(kNotify | kText, {})); // the guest asks for the text when something pastes
    } else {
        const std::string l = utf8_to_latin1(utf8);
        Out o;
        o.u8(6).u8(0).u8(0).u8(0).u32(uint32_t(l.size()));
        o.b.insert(o.b.end(), l.begin(), l.end());
        send(o.b);
    }
}

void RfbClient::provide_clipboard() {
    std::string text;
    { std::lock_guard lk(clip_mutex_); text = clip_; }
    Out plain;
    plain.u32(uint32_t(text.size() + 1));
    plain.b.insert(plain.b.end(), text.begin(), text.end());
    plain.u8(0);
    uLongf n = compressBound(uLong(plain.b.size()));
    std::vector<uint8_t> z(n);
    if (compress(z.data(), &n, plain.b.data(), uLong(plain.b.size())) != Z_OK) return;
    z.resize(n);
    send(cut_text(kProvide | kText, z));
}

void RfbClient::deliver(std::string t) {
    while (!t.empty() && t.back() == '\0') t.pop_back();
    std::string out;
    out.reserve(t.size());
    for (size_t i = 0; i < t.size(); ++i)
        if (!(t[i] == '\r' && i + 1 < t.size() && t[i + 1] == '\n')) out += t[i];
    if (!out.empty() && clipboard_cb_) clipboard_cb_(out);
}

void RfbClient::server_cut_text() {
    skip(3);
    const auto len = int32_t(r32());
    const uint64_t n = len < 0 ? uint64_t(-int64_t(len)) : uint64_t(len);
    if (n > kMaxClip) throw Closed{};
    std::vector<uint8_t> b(n);
    read(b.data(), b.size());
    if (len >= 0) { deliver(latin1_to_utf8({b.begin(), b.end()})); return; }
    if (n < 4) return;
    const uint32_t flags = be32(b.data());
    b.erase(b.begin(), b.begin() + 4);
    clipboard_message(flags, b);
}

void RfbClient::clipboard_message(uint32_t flags, const std::vector<uint8_t>& body) {
    if (flags & kCaps) {
        ext_clip_ = true;
        bool have;
        { std::lock_guard lk(clip_mutex_); have = !clip_.empty(); }
        send(cut_text(kCaps | kRequest | kPeek | kNotify | kProvide | kText, Out{}.u32(uint32_t(kMaxClip)).b));
        if (have) send(cut_text(kNotify | kText, {})); // a guest that starts late still gets the clipboard
    } else if ((flags & kNotify) && (flags & kText)) {
        send(cut_text(kRequest | kText, {}));
    } else if ((flags & kRequest) && (flags & kText)) {
        provide_clipboard();
    } else if ((flags & kProvide) && (flags & kText)) {
        std::vector<uint8_t> plain;
        if (!inflate_bounded(body.data(), body.size(), plain, kMaxClip + 5) || plain.size() < 4) return;
        const size_t n = std::min<size_t>(be32(plain.data()), plain.size() - 4);
        deliver({plain.begin() + 4, plain.begin() + 4 + long(n)});
    }
}

} // namespace triados::core
