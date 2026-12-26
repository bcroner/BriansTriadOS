# BriansTriadOS

**Cross-Platform Software OS Tab-Switcher for Linux, macOS, and Windows 11 Pro**

`BriansTriadOS` runs **Linux**, **macOS**, and **Windows 11 Pro** side-by-side on standard Apple Silicon (`macOS`) or `x86_64`/`ARM64` (`Linux`) hardware, providing instant `Option+Tab` / `Super+Tab` full-screen viewport switching, bidirectional clipboard sync, and a shared `virtio-fs` workspace across all three operating systems.

## Host Backends

* **macOS Host (`hosts/macos/TriadMacHost.swift`):** Uses Apple `Virtualization.framework` (`VZVirtualMachine`), `Metal` viewport presentation, and `VZVirtioFileSystemDeviceConfiguration`.
* **Linux Host (`hosts/linux/triad_linux_host.hpp`):** Uses `/dev/kvm`, Wayland DMA-BUF / Vulkan swapchain plane flipping, and `virtio-fs`.
* **Unified CLI (`cli/triados.cpp`):** Auto-detects the host OS at compile time and orchestrates all three guest environments.

## Build & Verify

```bash
mkdir -p build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . -j
./triados --self-test
./core_test
./linux_host_test
```
