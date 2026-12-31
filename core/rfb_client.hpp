#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace triados::core {

struct FrameView {
    const uint32_t* pixels; // 0x00RRGGBB, width * height, no padding
    int             width, height;
    uint64_t        serial; // changes whenever the picture does
};

struct GuestCursor {
    int                   width = 0, height = 0, hot_x = 0, hot_y = 0;
    std::vector<uint32_t> argb; // empty: the guest hid its pointer
    uint64_t              serial = 0;
};

// Shows and controls one guest by speaking RFB (VNC) to QEMU over a private UNIX socket:
// screen, keyboard positions, absolute pointer, UTF-8 clipboard and window-driven resolution.
// A background thread does the reading and reconnects if the guest restarts.
class RfbClient {
public:
    explicit RfbClient(std::string socket_path);
    ~RfbClient();
    RfbClient(const RfbClient&) = delete;
    RfbClient& operator=(const RfbClient&) = delete;

    // Called on the background thread. Set before start().
    void on_clipboard(std::function<void(const std::string&)> cb) { clipboard_cb_ = std::move(cb); }
    void start();
    void stop();

    [[nodiscard]] bool connected() const { return connected_; }
    // Only the guest on screen asks for pictures. The others keep their last frame, so switching
    // back shows something at once.
    void set_active(bool active);

    void key(uint8_t scancode, bool down);
    void pointer(int x, int y, uint8_t buttons); // bit 0 left, 1 middle, 2 right, 3/4 wheel
    void set_clipboard(const std::string& utf8);
    void request_size(int width, int height);

    void with_frame(const std::function<void(const FrameView&)>& fn) const;
    [[nodiscard]] uint64_t frame_serial() const { return serial_; }
    [[nodiscard]] GuestCursor cursor() const;

private:
    struct Closed {};
    void run();
    void session();
    void read(void* p, size_t n);
    uint8_t  r8();
    uint16_t r16();
    uint32_t r32();
    void skip(size_t n);
    void send(const std::vector<uint8_t>& b);
    void request_update(bool incremental);
    void framebuffer_update();
    void server_cut_text();
    void clipboard_message(uint32_t flags, const std::vector<uint8_t>& body);
    void provide_clipboard();
    void deliver(std::string text);
    void resize(int w, int h);

    std::string                             path_;
    std::function<void(const std::string&)> clipboard_cb_;
    std::thread                             thread_;
    std::atomic<bool>                       quit_{false}, connected_{false}, active_{false};
    std::atomic<bool>                       ext_key_{false}, ext_clip_{false}, ext_size_{false};
    std::atomic<uint64_t>                   serial_{0};

    std::mutex send_mutex_;
    int        fd_ = -1;                 // guarded by send_mutex_ for writers and close

    mutable std::mutex    frame_mutex_;
    std::vector<uint32_t> fb_;
    int                   w_ = 0, h_ = 0;
    GuestCursor           cursor_;

    std::mutex  clip_mutex_;
    std::string clip_;
    int         want_w_ = 0, want_h_ = 0; // guarded by clip_mutex_
};

} // namespace triados::core
