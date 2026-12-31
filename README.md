# BriansTriadOS

**Linux, macOS and Windows 11 Pro in one window, a tab for each.**

Each operating system runs in its own virtual machine. Switch between them with a hotkey, copy in one and paste in another, and use one shared folder from the host.

| | On a Mac (Apple silicon, macOS 14+) | On a Linux PC (x86_64 or ARM64) |
|---|---|---|
| Linux guest | Virtualization.framework | QEMU + KVM |
| macOS guest | Virtualization.framework | No: Apple licenses macOS VMs for Apple computers only ¹ |
| Windows 11 guest | QEMU + Hypervisor.framework | QEMU + KVM, Secure Boot |
| Switch tabs | `⌥Tab`, `⌥F1`–`F3`, `⌃⌥1`–`3` | `Super+Tab`, `Super+F1`–`F3`, `Ctrl+Alt+Tab`, `Ctrl+Alt+1`–`3` |
| Window | Native app | SDL2, on Wayland or X11 |

¹ Except on an Intel Mac running Linux, where you supply `macos.osk_file` and `macos.bootloader`. This route is untested.

You supply the operating systems. Windows needs its own licence.

## On a Mac

```bash
git clone --recurse-submodules https://github.com/bcroner/BriansTriadOS
cd BriansTriadOS
brew install cmake qemu swtpm      # qemu and swtpm are only for Windows
./hosts/macos/build_mac_app_bundle.sh
open build/BriansTriadOS.app
```

- **Linux:** open its tab, choose *Install from ISO…* and pick an **ARM64** desktop ISO (for example Ubuntu Desktop for ARM).
- **macOS:** open its tab and choose *Install macOS…*. It downloads the current version from Apple (about 15 GB) and installs it.
- **Windows:** open its tab, choose *Install from ISO…* and pick Microsoft's **Windows 11 ARM64** ISO. Click the window and press a key when it says "Press any key to boot from CD". See [Windows notes](#windows-notes).

## On Linux

```bash
sudo apt install build-essential cmake libsdl2-dev zlib1g-dev qemu-system-x86 ovmf swtpm virtiofsd   # Ubuntu 24.04+, Debian 13+
cmake -B build && cmake --build build -j
./build/triados doctor                                  # what works here, and what is missing
./build/triados init                                    # folders, disks, settings
./build/triados install linux ~/Downloads/ubuntu.iso
./build/triados install win11 ~/Downloads/Win11.iso --drivers ~/Downloads/virtio-win.iso
./build/triados up
```

`packaging/linux/build_linux_packages.sh` builds a `.deb`, and an AppImage if `linuxdeploy` is installed.

`Ctrl+Alt+F` toggles full screen. `Ctrl+Alt+G` lets go of the keyboard so desktop shortcuts work again. Some desktops keep `Super+Tab` for themselves; the `Ctrl+Alt` keys always work.

## Inside each guest

| Guest | Clipboard | Shared folder (`~/TriadShared` on the host) |
|---|---|---|
| Linux | `sudo apt install spice-vdagent` (most desktops have it) | `sudo mount -t virtiofs triad_home /mnt` |
| macOS | In the shared folder, open *TriadOS Guest Tools* and run `install.command` | Appears in `/Volumes/My Shared Files` |
| Windows on Linux | Install [SPICE guest tools](https://www.spice-space.org/download.html) | Install [WinFsp](https://winfsp.dev) and the virtio-win guest tools, then start the *VirtIO-FS Service* |
| Windows on a Mac | The same, if an ARM64 build is available to you | Turn on File Sharing on the Mac, then open `\\10.0.2.2` |

The clipboard carries text. Anything a password manager marks as secret stays on the Mac.

## Windows notes

- The disk is NVMe, which Windows supports out of the box. On Linux hosts so is the network card.
- On a Mac, Windows needs the network driver from the [virtio-win ISO](https://fedorapeople.org/groups/virt/virtio-win/direct-downloads/). Attach it with `triados config win11.drivers_iso /path/to/virtio-win.iso`.
- The TPM's contents and firmware settings live beside the disk. Back up the whole `win11` folder, not only the disk.

## Commands

```
triados status                  what each guest is doing
triados switch win11            change tab from a script (or: triados next)
triados stop win11              press the power button
triados kill win11              pull the plug
triados quit                    shut everything down
triados command win11           print the exact QEMU command
```

On a Mac the command is `BriansTriadOS.app/Contents/MacOS/triados`; there, `status`, `switch`, `stop` and `kill` apply only to the Windows guest.

## Settings

`triados config` lists every setting, and `triados config linux.ram_mb 8192` changes one. They are kept in `~/TriadOS_VMs/triados.conf`.

| Setting | Meaning |
|---|---|
| `autostart` | Guests started with the workspace: `linux,macos,win11` |
| `<os>.ram_mb`, `<os>.vcpus` | `auto` splits the computer's memory, leaving at least a quarter (and never less than 4 GB) for the host |
| `<os>.disk`, `<os>.disk_gb` | Disk image and its size when first made. Images use only the space they fill |
| `<os>.install_iso`, `<os>.drivers_iso` | Attached as CD or USB. The disk boots first once something is installed on it |
| `<os>.gl` | `on` gives a Linux guest 3D acceleration (Linux hosts) |
| `<os>.extra_args` | Added to the QEMU command |
| `shared_dir`, `audio`, `resize_guest`, `accel` | Shared folder, sound driver, match guest resolution to the window, `tcg` for very slow emulation without KVM |

`TRIADOS_STORAGE_DIR`, `TRIADOS_SHARED_DIR` and `TRIADOS_RUNTIME_DIR` override the folders.

With all three guests on, 24 GB of memory is a practical minimum. On a smaller computer, take one out of `autostart`.

## How it fits together

```
core/          settings, QEMU command builder, process supervisor, screen/keyboard/clipboard
               client (RFB over a private UNIX socket), and a C interface for Swift
cli/           the triados command
hosts/linux/   the workspace window
hosts/macos/   the app, and the clipboard agent for macOS guests
tests/         unit tests, and an end-to-end test that boots real virtual machines
```

Guest screens and controls are UNIX sockets in a folder only you can open; nothing listens on the network.

```bash
ctest --test-dir build        # unit tests
./tests/e2e.sh build/triados  # boots two test VMs on a virtual display; needs the tools listed in the script
```

## License

Apache-2.0 or GPL-3.0-only, at your choice. See [LICENSE](LICENSE).
