#include "wayland_tab_bar.hpp"
#include <cassert>
#include <iostream>

int main() {
    using namespace triados::core;
    using namespace triados::linux_host;

    TriadLinuxHost       host;
    WaylandXdgCompositor compositor(host);
    WaylandLayerTabBar   tab_bar(compositor, 3840);

    assert(tab_bar.layer_state().mapped && tab_bar.layer_state().exclusive_zone == 36);
    assert(tab_bar.tabs()[0].active && !tab_bar.tabs()[1].active);

    // Click second tab (macOS @ x=300, y=18) -> switches active guest OS to macOS
    assert(tab_bar.handle_pointer_click(300, 18));
    assert(compositor.active_surface().os == OSKind::MacOS && tab_bar.tabs()[1].active);

    // Click third tab (Windows 11 Pro @ x=520, y=18) -> switches active guest OS to Windows 11 Pro
    assert(tab_bar.handle_pointer_click(520, 18));
    assert(compositor.active_surface().os == OSKind::Windows11 && tab_bar.tabs()[2].active);

    // Click outside bar (y=120) -> ignored so guest viewport receives pointer event
    assert(!tab_bar.handle_pointer_click(300, 120));

    std::cout << "[PASS] WaylandLayerTabBar: wlr-layer-shell top tab bar & pointer routing verified.\n";
    return 0;
}
