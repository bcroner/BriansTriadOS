#pragma once
#include "clipboard_bridge.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace triados::linux_host {

// AF_VSOCK Guest Context IDs (CID 0=Hypervisor, CID 2=Host, CID 3..5=TriadOS Guests)
constexpr uint32_t VSOCK_CID_HOST      = 2;
constexpr uint32_t VSOCK_CID_LINUX     = 3;
constexpr uint32_t VSOCK_CID_MACOS     = 4;
constexpr uint32_t VSOCK_CID_WINDOWS11 = 5;
constexpr uint32_t VSOCK_CLIPBOARD_PORT = 7777;

struct VsockClipboardPacket {
    uint32_t magic;        // 0x54524342 ("TRCB")
    uint32_t source_cid;
    uint32_t target_cid;
    uint32_t mime_type;
    uint64_t sequence_id;
    uint32_t payload_len;
    std::vector<uint8_t> payload;
};

// Bridges Linux Wayland wl-clipboard selection with virtio-vsock guest clipboard agents
class LinuxVsockClipboardDaemon {
public:
    static constexpr uint32_t PACKET_MAGIC = 0x54524342u;

    explicit LinuxVsockClipboardDaemon(core::CrossOSBridge& bridge) noexcept : bridge_(bridge) {}

    [[nodiscard]] static constexpr uint32_t cid_for_os(core::OSKind os) noexcept {
        switch (os) {
            case core::OSKind::Linux:     return VSOCK_CID_LINUX;
            case core::OSKind::MacOS:     return VSOCK_CID_MACOS;
            case core::OSKind::Windows11: return VSOCK_CID_WINDOWS11;
            default:                      return VSOCK_CID_HOST;
        }
    }

    // Broadcasts a clipboard update from source_os to the Linux Wayland host and all peer guest CIDs
    std::vector<VsockClipboardPacket> sync_from_guest(
        core::OSKind source_os,
        core::ClipboardMime mime,
        std::string_view text)
    {
        bridge_.publish_clipboard(source_os, mime, text);
        const uint32_t src_cid = cid_for_os(source_os);

        std::vector<VsockClipboardPacket> outbound;
        const std::array<uint32_t, 4> endpoints = {
            VSOCK_CID_HOST, VSOCK_CID_LINUX, VSOCK_CID_MACOS, VSOCK_CID_WINDOWS11
        };

        for (uint32_t dst_cid : endpoints) {
            if (dst_cid == src_cid) continue;
            outbound.push_back(VsockClipboardPacket{
                .magic       = PACKET_MAGIC,
                .source_cid  = src_cid,
                .target_cid  = dst_cid,
                .mime_type   = static_cast<uint32_t>(mime),
                .sequence_id = bridge_.sequence(),
                .payload_len = static_cast<uint32_t>(text.size()),
                .payload     = std::vector<uint8_t>(text.begin(), text.end())
            });
        }
        packets_dispatched_ += outbound.size();
        return outbound;
    }

    // Serializes a VsockClipboardPacket into a flat wire frame for AF_VSOCK write()
    [[nodiscard]] static std::vector<uint8_t> encode_wire_frame(const VsockClipboardPacket& pkt) {
        std::vector<uint8_t> frame(28 + pkt.payload.size(), 0);
        write_u32(frame, 0,  pkt.magic);
        write_u32(frame, 4,  pkt.source_cid);
        write_u32(frame, 8,  pkt.target_cid);
        write_u32(frame, 12, pkt.mime_type);
        write_u64(frame, 16, pkt.sequence_id);
        write_u32(frame, 24, pkt.payload_len);
        if (!pkt.payload.empty()) {
            std::memcpy(frame.data() + 28, pkt.payload.data(), pkt.payload.size());
        }
        return frame;
    }

    [[nodiscard]] uint64_t packets_dispatched() const noexcept { return packets_dispatched_; }

private:
    static void write_u32(std::vector<uint8_t>& b, size_t off, uint32_t v) {
        for (int i = 0; i < 4; ++i) b[off + i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
    }
    static void write_u64(std::vector<uint8_t>& b, size_t off, uint64_t v) {
        for (int i = 0; i < 8; ++i) b[off + i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
    }

    core::CrossOSBridge& bridge_;
    uint64_t             packets_dispatched_ = 0;
};

} // namespace triados::linux_host
