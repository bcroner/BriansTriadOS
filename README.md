# BriansTriadOS

**Cross-Platform Software OS Tab-Switcher for Linux, macOS, and Windows 11 Pro**

`BriansTriadOS` runs **Linux**, **macOS**, and **Windows 11 Pro** side-by-side on standard Apple Silicon (`macOS`) or `x86_64`/`ARM64` (`Linux`) hardware, providing instant `Option+Tab` / `Super+Tab` full-screen viewport switching, bidirectional clipboard sync, and a shared `virtio-fs` workspace across all three operating systems.

## Host Backends & GUI Applications

* **macOS Desktop GUI App (`hosts/macos/TriadApp.swift` & `TriadMacHost.swift`):** Native SwiftUI + AppKit window with a top OS tab bar (`Linux` | `macOS` | `Windows 11 Pro`), `Option+Tab` keyboard shortcut, `VZVirtualMachineView` viewport, and `VZVirtioFileSystemDeviceConfiguration`.
* **Linux Wayland Compositor (`hosts/linux/wayland_shell.hpp` & `triad_linux_host.hpp`):** Native `/dev/kvm`, `xdg-shell` toplevel activation, `libinput` `Super+Tab` / `Super+F1..F3` hotkey interception, and DMA-BUF / Vulkan swapchain plane flipping.
* **Unified CLI & Guest Provisioner (`cli/triados.cpp` & `cli/provision_guests.sh`):** Auto-detects macOS vs. Linux host backends and provisions QCOW2 / macOS VM bundles + `virtio-fs` shared directories.

## Build, Provision & Launch

```bash
# 1. Build C++20 CLI & Wayland/KVM test suites
mkdir -p build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . -j
./triados --self-test
./core_test
./linux_host_test
./wayland_shell_test
cd ..

# 2. Provision VM storage & shared virtio-fs workspace
./cli/provision_guests.sh

# 3. Build & launch native macOS GUI Tab-Switcher App (on macOS)
swiftc -framework SwiftUI -framework AppKit -framework Virtualization hosts/macos/TriadMacHost.swift hosts/macos/TriadApp.swift -o build/BriansTriadOSApp
./build/BriansTriadOSApp
```
