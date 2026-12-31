#pragma once
// "TRCB" clipboard frames, exchanged over AF_VSOCK port 7777 between the macOS app and the
// agent inside a macOS guest. (Linux and Windows guests use the standard SPICE vdagent instead.)
//
//   0  u32 magic   4  u32 source cid   8  u32 target cid   12 u32 mime (0 = UTF-8 text)
//   16 u64 sequence                    24 u32 length       28 payload        little-endian
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace triados::core {

inline constexpr uint32_t kClipMagic   = 0x54524342u;
inline constexpr uint32_t kClipPort    = 7777;
inline constexpr size_t   kClipHeader  = 28;
inline constexpr uint32_t kClipMaxLen  = 16u * 1024 * 1024;

struct ClipFrame {
    uint32_t    source_cid = 0;
    uint32_t    target_cid = 0;
    uint32_t    mime = 0;
    uint64_t    sequence = 0;
    std::string payload;
};

inline std::vector<uint8_t> encode_frame(const ClipFrame& f) {
    std::vector<uint8_t> b;
    b.reserve(kClipHeader + f.payload.size());
    auto put = [&](uint64_t v, int n) { for (int i = 0; i < n; ++i) b.push_back(uint8_t(v >> (8 * i))); };
    put(kClipMagic, 4); put(f.source_cid, 4); put(f.target_cid, 4); put(f.mime, 4);
    put(f.sequence, 8); put(f.payload.size(), 4);
    b.insert(b.end(), f.payload.begin(), f.payload.end());
    return b;
}

// Stream decoder: feed bytes as they arrive, take whole frames out.
class ClipFrameDecoder {
public:
    // Returns false once the stream is corrupt; the connection should then be dropped.
    bool feed(const uint8_t* data, size_t len) {
        if (bad_) return false;
        buf_.insert(buf_.end(), data, data + len);
        return check();
    }
    std::optional<ClipFrame> next() {
        if (bad_ || buf_.size() < kClipHeader) return std::nullopt;
        const size_t len = get(24, 4);
        if (buf_.size() < kClipHeader + len) return std::nullopt;
        ClipFrame f;
        f.source_cid = uint32_t(get(4, 4));
        f.target_cid = uint32_t(get(8, 4));
        f.mime       = uint32_t(get(12, 4));
        f.sequence   = get(16, 8);
        f.payload.assign(buf_.begin() + kClipHeader, buf_.begin() + long(kClipHeader + len));
        buf_.erase(buf_.begin(), buf_.begin() + long(kClipHeader + len));
        check();
        return f;
    }

private:
    uint64_t get(size_t off, int n) const {
        uint64_t v = 0;
        for (int i = 0; i < n; ++i) v |= uint64_t(buf_[off + size_t(i)]) << (8 * i);
        return v;
    }
    bool check() {
        if (buf_.size() >= kClipHeader && (get(0, 4) != kClipMagic || get(24, 4) > kClipMaxLen)) {
            bad_ = true;
            buf_.clear();
        }
        return !bad_;
    }
    std::vector<uint8_t> buf_;
    bool bad_ = false;
};

} // namespace triados::core
