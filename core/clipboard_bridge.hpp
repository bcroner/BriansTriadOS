#pragma once
#include "triad_orchestrator.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace triados::core {

// The one clipboard shared by the host and every guest.
//
// Each side reports what was copied on it. publish() answers whether that is news: when a guest
// echoes back the text it was just given, it is not, and nothing is forwarded. That is what
// stops copies from bouncing between operating systems forever.
class CrossOSBridge {
public:
    static constexpr size_t kMaxBytes = 16u * 1024 * 1024;

    // source == nullopt means the host desktop.
    bool publish(std::optional<OSKind> source, std::string_view text) {
        if (text.empty() || text.size() > kMaxBytes || (seq_ > 0 && text == text_)) return false;
        text_.assign(text);
        source_ = source;
        ++seq_;
        return true;
    }
    [[nodiscard]] const std::string& text() const noexcept { return text_; }
    [[nodiscard]] std::optional<OSKind> source() const noexcept { return source_; }
    [[nodiscard]] uint64_t sequence() const noexcept { return seq_; }

private:
    std::string           text_;
    std::optional<OSKind> source_;
    uint64_t              seq_ = 0;
};

} // namespace triados::core
