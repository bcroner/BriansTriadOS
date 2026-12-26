#pragma once
#include "triad_orchestrator.hpp"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace triados::core {

enum class ClipboardMime : uint8_t {
    PlainText,
    Html,
    PngImage,
    FileUriList
};

struct ClipboardPayload {
    OSKind               source_os;
    ClipboardMime        mime;
    uint64_t             sequence_id;
    std::vector<uint8_t> bytes;
};

struct VirtioFsShare {
    std::string tag;       // e.g. "triad_home"
    std::string host_path; // e.g. "/Users/briancroner/TriadShared"
    bool        read_only;
};

// Synchronizes clipboard buffers and shared host directory mounts across Linux, macOS, and Windows 11 Pro
class CrossOSBridge {
public:
    void mount_shared_folder(std::string tag, std::string host_path, bool read_only = false) {
        shares_.push_back(VirtioFsShare{std::move(tag), std::move(host_path), read_only});
    }

    void publish_clipboard(OSKind source, ClipboardMime mime, std::string_view text) {
        seq_++;
        latest_ = ClipboardPayload{
            .source_os   = source,
            .mime        = mime,
            .sequence_id = seq_,
            .bytes       = std::vector<uint8_t>(text.begin(), text.end())
        };
    }

    [[nodiscard]] std::string read_clipboard_text() const {
        return std::string(latest_.bytes.begin(), latest_.bytes.end());
    }

    [[nodiscard]] uint64_t sequence() const noexcept { return seq_; }
    [[nodiscard]] const std::vector<VirtioFsShare>& shares() const noexcept { return shares_; }

private:
    uint64_t                   seq_ = 0;
    ClipboardPayload           latest_{OSKind::Linux, ClipboardMime::PlainText, 0, {}};
    std::vector<VirtioFsShare> shares_;
};

} // namespace triados::core
