#include "workspace_window.hpp"
#include "font8x8.hpp"
#include "keymap.hpp"
#include <SDL.h>
#include <algorithm>
#include <iostream>
#include <set>

namespace triados {
namespace {

using namespace core;

constexpr int kBar = 36, kTabX = 8, kTabW = 200, kTabGap = 6;

struct Color { uint8_t r, g, b; };
constexpr Color kBarBg{24, 26, 32}, kTabOn{58, 64, 82}, kTabOff{34, 37, 46}, kInk{236, 238, 244}, kDim{150, 156, 172};

Color state_color(GuestState s) {
    switch (s) {
        case GuestState::Running:  return {84, 200, 120};
        case GuestState::Stopping: return {235, 180, 70};
        case GuestState::Failed:   return {230, 90, 90};
        default:                   return {110, 115, 130};
    }
}

class Window {
public:
    Window(Workspace& ws, bool fullscreen) : ws_(ws), fullscreen_(fullscreen) {}
    ~Window() {
        if (cursor_) SDL_FreeCursor(cursor_);
        if (tex_) SDL_DestroyTexture(tex_);
        if (font_) SDL_DestroyTexture(font_);
        if (ren_) SDL_DestroyRenderer(ren_);
        if (win_) SDL_DestroyWindow(win_);
        SDL_Quit();
    }

    int run() {
        SDL_SetHint(SDL_HINT_GRAB_KEYBOARD, "1");       // so Super+Tab reaches us, not the desktop
        SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
        SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
        SDL_SetHint(SDL_HINT_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR, "0");
        SDL_SetHint("SDL_APP_ID", "brianstriados");
        if (!SDL_getenv("SDL_VIDEODRIVER") && SDL_getenv("WAYLAND_DISPLAY")) SDL_setenv("SDL_VIDEODRIVER", "wayland,x11", 0);
        if (SDL_Init(SDL_INIT_VIDEO) != 0) return sdl_error("no display");
        win_ = SDL_CreateWindow("BriansTriadOS", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 800 + kBar,
                                SDL_WINDOW_RESIZABLE | (fullscreen_ ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
        if (!win_) return sdl_error("cannot open a window");
        SDL_SetWindowMinimumSize(win_, 660, 400);
        ren_ = SDL_CreateRenderer(win_, -1, SDL_RENDERER_PRESENTVSYNC);
        if (!ren_) ren_ = SDL_CreateRenderer(win_, -1, SDL_RENDERER_SOFTWARE);
        if (!ren_) return sdl_error("cannot draw");
        SDL_StopTextInput();
        make_font();
        SDL_SetWindowKeyboardGrab(win_, SDL_TRUE);
        push_host_clipboard();
        want_size();

        for (;;) {
            SDL_Event e;
            if (SDL_WaitEventTimeout(&e, 8)) {
                do handle(e); while (SDL_PollEvent(&e));
            }
            const OSKind before = shown_;
            ws_.tick();
            if (ws_.focus().active() != before) after_switch();
            if (auto t = ws_.take_clipboard_for_host()) SDL_SetClipboardText(t->c_str());
            if (resize_at_ && SDL_GetTicks64() >= resize_at_) { resize_at_ = 0; want_size(); }
            if (ws_.quitting()) {
                for (OSKind os : kAllGuests) ws_.guests().stop(os);
                if (!ws_.guests().any_running()) return 0;
            }
            draw_if_needed();
        }
    }

private:
    static int sdl_error(const char* what) {
        std::cerr << "triados: " << what << ": " << SDL_GetError() << "\n";
        return 1;
    }

    // ---- input -----------------------------------------------------------------------------

    void handle(const SDL_Event& e) {
        switch (e.type) {
            case SDL_QUIT:
                if (ws_.quitting()) for (OSKind os : kAllGuests) ws_.guests().force_stop(os); // closed twice
                ws_.request_quit();
                dirty_ = true;
                break;
            case SDL_KEYDOWN: case SDL_KEYUP: key(e.key); break;
            case SDL_MOUSEMOTION: move(e.motion.x, e.motion.y); break;
            case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: button(e.button); break;
            case SDL_MOUSEWHEEL: wheel(e.wheel); break;
            case SDL_CLIPBOARDUPDATE: push_host_clipboard(); break;
            case SDL_WINDOWEVENT:
                dirty_ = true;
                if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) resize_at_ = SDL_GetTicks64() + 250;
                if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) release_keys();
                if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) push_host_clipboard();
                break;
            default: break;
        }
    }

    RfbClient& guest() { return *ws_.display(shown_); }

    void send_key(uint32_t hid, bool down) {
        if (down) held_.insert(hid);
        else if (!held_.erase(hid)) return;
        guest().key(hid_to_scancode(hid), down);
    }
    void release_keys() {
        for (uint32_t k : held_) guest().key(hid_to_scancode(k), false);
        held_.clear();
        super_waiting_ = 0;
    }

    void key(const SDL_KeyboardEvent& k) {
        const auto sc = k.keysym.scancode;
        const bool down = k.type == SDL_KEYDOWN;
        const auto mod = k.keysym.mod;
        const bool super = mod & KMOD_GUI;
        const bool ctrl_alt = (mod & KMOD_CTRL) && (mod & KMOD_ALT);

        if (down && !k.repeat) {
            std::optional<OSKind> to;
            // Some desktops keep Super+Tab for themselves; Ctrl+Alt+Tab and Ctrl+Alt+1..3 always work.
            if ((super && sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F3)) to = static_cast<OSKind>(sc - SDL_SCANCODE_F1);
            if (ctrl_alt && sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_3) to = static_cast<OSKind>(sc - SDL_SCANCODE_1);
            if ((super || ctrl_alt) && sc == SDL_SCANCODE_TAB) {
                TriadOrchestrator o = ws_.focus();
                to = o.cycle_tab(mod & KMOD_SHIFT ? -1 : 1);
            }
            if (to) { swallow_ = sc; go(*to); return; }
            if (ctrl_alt && sc == SDL_SCANCODE_F) { swallow_ = sc; toggle_fullscreen(); return; }
            if (ctrl_alt && sc == SDL_SCANCODE_G) {
                swallow_ = sc;
                grab_ = !grab_;
                SDL_SetWindowKeyboardGrab(win_, grab_ ? SDL_TRUE : SDL_FALSE);
                return;
            }
        }
        if (sc == swallow_) { if (!down) swallow_ = 0; return; }

        if (ws_.guests().status(shown_).state != GuestState::Running) {
            if (down && !k.repeat && (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER)) { ws_.start(shown_); dirty_ = true; }
            return;
        }
        // Hold Super back until we know it is not the start of a tab switch; otherwise every
        // switch would pop up the Start menu in Windows.
        if (sc == SDL_SCANCODE_LGUI || sc == SDL_SCANCODE_RGUI) {
            if (down && !k.repeat) super_waiting_ = sc;
            else if (!down) {
                if (super_waiting_ == uint32_t(sc)) send_key(sc, true); // tapped alone
                super_waiting_ = 0;
                send_key(sc, false);
            }
            return;
        }
        if (down && super_waiting_) { send_key(super_waiting_, true); super_waiting_ = 0; }
        send_key(sc, down);
    }

    int tab_at(int x, int y) const {
        if (y >= kBar) return -1;
        for (int i = 0; i < int(kGuestCount); ++i) {
            const int l = kTabX + i * (kTabW + kTabGap);
            if (x >= l && x < l + kTabW) return i;
        }
        return -1;
    }

    void button(const SDL_MouseButtonEvent& b) {
        const bool down = b.type == SDL_MOUSEBUTTONDOWN;
        if (down && b.y < kBar) {
            if (const int t = tab_at(b.x, b.y); t >= 0 && b.button == SDL_BUTTON_LEFT) go(static_cast<OSKind>(t));
            return;
        }
        if (ws_.guests().status(shown_).state != GuestState::Running) {
            if (down && b.button == SDL_BUTTON_LEFT) { ws_.start(shown_); dirty_ = true; }
            return;
        }
        const uint8_t bit = b.button == SDL_BUTTON_LEFT ? 1 : b.button == SDL_BUTTON_MIDDLE ? 2 : b.button == SDL_BUTTON_RIGHT ? 4 : 0;
        if (!bit) return;
        buttons_ = down ? buttons_ | bit : buttons_ & ~bit;
        SDL_CaptureMouse(buttons_ ? SDL_TRUE : SDL_FALSE); // a drag may leave the window
        move(b.x, b.y);
    }

    void move(int x, int y) {
        mx_ = x; my_ = y;
        const SDL_Rect v = view_;
        const bool inside = y >= kBar && v.w > 0;
        if (inside != over_guest_) { over_guest_ = inside; cursor_serial_ = ~0ull; }
        if ((!inside && !buttons_) || v.w <= 0) return;
        const int gx = std::clamp((x - v.x) * gw_ / v.w, 0, gw_ - 1), gy = std::clamp((y - v.y) * gh_ / v.h, 0, gh_ - 1);
        guest().pointer(gx, gy, buttons_);
        px_ = gx; py_ = gy;
    }

    void wheel(const SDL_MouseWheelEvent& w) {
        if (my_ < kBar || view_.w <= 0) return;
        const uint8_t bit = w.y > 0 ? 8 : 16;
        for (int i = std::min(std::abs(w.y), 10); i > 0; --i) {
            guest().pointer(px_, py_, buttons_ | bit);
            guest().pointer(px_, py_, buttons_);
        }
    }

    void push_host_clipboard() {
        if (!SDL_HasClipboardText()) return;
        char* t = SDL_GetClipboardText();
        if (t && *t) ws_.host_copied(t);
        SDL_free(t);
    }

    // ---- switching -------------------------------------------------------------------------

    void go(OSKind os) {
        release_keys();
        ws_.switch_to(os);
        after_switch();
    }
    void after_switch() {
        if (!held_.empty()) release_keys();
        if (buttons_) { guest().pointer(px_, py_, 0); buttons_ = 0; SDL_CaptureMouse(SDL_FALSE); }
        shown_ = ws_.focus().active();
        frame_ = ~0ull;
        cursor_serial_ = ~0ull;
        dirty_ = true;
        want_size();
    }
    void want_size() {
        if (ws_.guests().config().get("resize_guest") != "on") return;
        int w, h;
        SDL_GetWindowSize(win_, &w, &h);
        guest().request_size(w & ~7, (h - kBar) & ~1);
    }
    void toggle_fullscreen() {
        fullscreen_ = !fullscreen_;
        SDL_SetWindowFullscreen(win_, fullscreen_ ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    }

    // ---- drawing ---------------------------------------------------------------------------

    void make_font() {
        SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, 128 * 8, 8, 32, SDL_PIXELFORMAT_ARGB8888);
        for (int c = 0; c < 128; ++c)
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 8; ++x)
                    reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(s->pixels) + y * s->pitch)[c * 8 + x] =
                        kFont8x8[c][y] >> x & 1 ? 0xffffffffu : 0u;
        font_ = SDL_CreateTextureFromSurface(ren_, s);
        SDL_SetTextureScaleMode(font_, SDL_ScaleModeNearest);
        SDL_FreeSurface(s);
    }
    void text(const std::string& s, int x, int y, Color c, int scale = 1) {
        SDL_SetTextureColorMod(font_, c.r, c.g, c.b);
        for (char ch : s) {
            const SDL_Rect src{(uint8_t(ch) < 128 ? ch : '?') * 8, 0, 8, 8}, dst{x, y, 8 * scale, 8 * scale};
            SDL_RenderCopy(ren_, font_, &src, &dst);
            x += 8 * scale;
        }
    }
    void centered(const std::string& s, int cx, int y, Color c, int scale = 1) { text(s, cx - int(s.size()) * 4 * scale, y, c, scale); }
    void fill(SDL_Rect r, Color c) {
        SDL_SetRenderDrawColor(ren_, c.r, c.g, c.b, 255);
        SDL_RenderFillRect(ren_, &r);
    }
    static std::vector<std::string> wrap(const std::string& s, size_t width) {
        std::vector<std::string> out;
        std::string line, word;
        auto flush = [&] {
            if (word.empty()) return;
            if (!line.empty() && line.size() + 1 + word.size() > width) { out.push_back(line); line.clear(); }
            if (!line.empty()) line += ' ';
            line += word;
            word.clear();
        };
        for (char c : s) { if (c == ' ') flush(); else word += c; }
        flush();
        if (!line.empty()) out.push_back(line);
        return out;
    }

    void update_cursor() {
        const GuestCursor c = guest().cursor();
        const uint64_t want = over_guest_ ? c.serial : 0;
        if (want == cursor_serial_) return;
        cursor_serial_ = want;
        SDL_Cursor* next = nullptr;
        if (over_guest_ && !c.argb.empty()) {
            SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom(const_cast<uint32_t*>(c.argb.data()), c.width, c.height, 32,
                                                                c.width * 4, SDL_PIXELFORMAT_ARGB8888);
            if (s) next = SDL_CreateColorCursor(s, std::min(c.hot_x, c.width - 1), std::min(c.hot_y, c.height - 1));
            SDL_FreeSurface(s);
        }
        // With no guest shape the ordinary arrow stays, so there is always something to aim with.
        SDL_SetCursor(next ? next : SDL_GetDefaultCursor());
        if (cursor_) SDL_FreeCursor(cursor_);
        cursor_ = next;
    }

    void draw_if_needed() {
        update_cursor();
        std::string look; // everything outside the picture that affects what is drawn
        for (OSKind os : kAllGuests) look += std::string(state_name(ws_.guests().status(os).state)) + ws_.guests().status(os).message + "|";
        look += guest().connected() ? "c" : "-";
        look += ws_.quitting() ? "q" : "-";
        if (look != look_) { look_ = look; dirty_ = true; }
        if (!dirty_ && guest().frame_serial() == frame_) return;
        dirty_ = false;

        int w, h;
        SDL_GetWindowSize(win_, &w, &h);
        SDL_SetRenderDrawColor(ren_, 0, 0, 0, 255);
        SDL_RenderClear(ren_);
        draw_guest(w, h);
        draw_bar(w);
        SDL_RenderPresent(ren_);
    }

    void draw_guest(int w, int h) {
        const auto& st = ws_.guests().status(shown_);
        view_ = {0, 0, 0, 0};
        const bool alive = st.state == GuestState::Running || st.state == GuestState::Stopping;
        if (alive && guest().connected()) {
            guest().with_frame([&](const FrameView& f) {
                frame_ = f.serial;
                if (f.width <= 0) return;
                if (!tex_ || f.width != gw_ || f.height != gh_) {
                    if (tex_) SDL_DestroyTexture(tex_);
                    tex_ = SDL_CreateTexture(ren_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, f.width, f.height);
                    gw_ = f.width;
                    gh_ = f.height;
                }
                if (tex_) SDL_UpdateTexture(tex_, nullptr, f.pixels, f.width * 4);
            });
            if (tex_ && gw_ > 0) {
                const double k = std::min(double(w) / gw_, double(h - kBar) / gh_);
                view_ = {0, 0, std::max(1, int(gw_ * k)), std::max(1, int(gh_ * k))};
                view_.x = (w - view_.w) / 2;
                view_.y = kBar + (h - kBar - view_.h) / 2;
                SDL_RenderCopy(ren_, tex_, nullptr, &view_);
            }
            return;
        }
        const int cx = w / 2;
        int y = kBar + (h - kBar) / 2 - 60;
        centered(std::string(display_name(shown_)), cx, y, kInk, 3);
        y += 48;
        const std::string line = alive ? "Starting..." : st.message.empty() ? "Not running" : st.message;
        for (const auto& l : wrap(line, size_t(std::max(20, w / 8 - 8)))) { centered(l, cx, y, st.message.empty() ? kDim : state_color(st.state)); y += 14; }
        if (!alive) centered("Press Enter or click to start", cx, y + 14, kInk);
    }

    void draw_bar(int w) {
        fill({0, 0, w, kBar}, kBarBg);
        for (OSKind os : kAllGuests) {
            const int i = int(index_of(os)), x = kTabX + i * (kTabW + kTabGap);
            const bool on = os == shown_;
            fill({x, 5, kTabW, kBar - 10}, on ? kTabOn : kTabOff);
            fill({x + 10, kBar / 2 - 4, 8, 8}, state_color(ws_.guests().status(os).state));
            text(std::string(display_name(os)), x + 26, kBar / 2 - 4, on ? kInk : kDim);
        }
        const std::string hint = ws_.quitting() ? "Shutting down (close again to force)" : "Super+Tab / Ctrl+Alt+1-3";
        const int hx = w - int(hint.size()) * 8 - 10;
        if (hx > kTabX + 3 * (kTabW + kTabGap)) text(hint, hx, kBar / 2 - 4, kDim);
    }

    Workspace&    ws_;
    bool          fullscreen_, grab_ = true, dirty_ = true, over_guest_ = false;
    OSKind        shown_ = ws_.focus().active();
    SDL_Window*   win_ = nullptr;
    SDL_Renderer* ren_ = nullptr;
    SDL_Texture*  tex_ = nullptr;
    SDL_Texture*  font_ = nullptr;
    SDL_Cursor*   cursor_ = nullptr;
    uint64_t      cursor_serial_ = ~0ull, frame_ = ~0ull, resize_at_ = 0;
    int           gw_ = 0, gh_ = 0, mx_ = 0, my_ = 0, px_ = 0, py_ = 0;
    SDL_Rect      view_{0, 0, 0, 0};
    uint8_t       buttons_ = 0;
    std::string   look_;
    std::set<uint32_t> held_;
    uint32_t      super_waiting_ = 0;
    int           swallow_ = 0;
};

} // namespace

int run_workspace_window(core::Workspace& ws, bool fullscreen) { return Window(ws, fullscreen).run(); }

} // namespace triados
