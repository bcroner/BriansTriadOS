#include "wayland_shell.hpp"
#include <cassert>
#include <iostream>

int main() {
    using namespace triados::core;
    using namespace triados::linux_host;

    TriadLinuxHost host;
    WaylandXdgCompositor compositor(host);

    assert(compositor.active_surface().os == OSKind::Linux && compositor.active_surface().activated);

    compositor.handle_libinput_key({WaylandXdgCompositor::KEY_LEFTMETA, true});
    assert(compositor.handle_libinput_key({WaylandXdgCompositor::KEY_TAB, true}));
    assert(compositor.active_surface().os == OSKind::MacOS && compositor.active_surface().activated);

    assert(compositor.handle_libinput_key({WaylandXdgCompositor::KEY_F3, true}));
    assert(compositor.active_surface().os == OSKind::Windows11 && compositor.active_surface().activated);

    std::cout << "[PASS] WaylandXdgCompositor: xdg-shell activation & libinput Super+Tab verified.\n";
    return 0;
}
