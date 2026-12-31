#pragma once
#include "workspace.hpp"

namespace triados {
// The workspace window: a tab per operating system above the active guest's screen. SDL runs it
// natively on Wayland or X11. Returns when the window is closed and the guests have shut down.
int run_workspace_window(core::Workspace& ws, bool fullscreen);
} // namespace triados
