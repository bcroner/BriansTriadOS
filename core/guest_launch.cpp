#include "guest_launch.hpp"
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace fs = std::filesystem;
namespace triados::core {
namespace {

// Inside a QEMU option, a literal comma is written twice.
std::string q(const fs::path& p) {
    std::string out;
    for (char c : p.string()) { out += c; if (c == ',') out += c; }
    return out;
}

bool readable(const fs::path& p) { return access(p.c_str(), R_OK) == 0; }

} // namespace

fs::path runtime_dir() {
    fs::path dir;
    if (const char* e = std::getenv("TRIADOS_RUNTIME_DIR"); e && *e) dir = e;
    else if (const char* x = std::getenv("XDG_RUNTIME_DIR"); x && *x) dir = fs::path(x) / "triados";
    else dir = "/tmp/triados-" + std::to_string(getuid());
    fs::create_directories(dir.parent_path());
    mkdir(dir.c_str(), 0700);
    struct stat st{};
    if (lstat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != getuid())
        throw std::runtime_error("runtime directory is not ours: " + dir.string());
    chmod(dir.c_str(), 0700);
    if (dir.string().size() + 24 > sizeof(sockaddr_un{}.sun_path))
        throw std::runtime_error("runtime directory path is too long for a socket: " + dir.string());
    return dir;
}

std::string shell_quote(const std::vector<std::string>& argv) {
    std::string out;
    for (const auto& a : argv) {
        if (!out.empty()) out += ' ';
        if (!a.empty() && a.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_./=,:+@%") == std::string::npos) {
            out += a;
            continue;
        }
        out += '\'';
        for (char c : a) { if (c == '\'') out += "'\\''"; else out += c; }
        out += '\'';
    }
    return out;
}

LaunchPlan plan_guest(const Config& cfg, const HostInfo& host, OSKind os, const fs::path& run) {
    LaunchPlan p;
    const GuestConfig g = cfg.guest(os);
    const std::string s{slug(os)};
    const bool win = os == OSKind::Windows11, mac = os == OSKind::MacOS;
    p.vnc_socket = run / (s + ".vnc");
    p.qmp_socket = run / (s + ".qmp");
    p.log = run / (s + ".log");

    if (!g.enabled) p.problems.push_back("switched off in settings (" + s + ".enabled)");
    fs::path osk_file, bootloader;
    if (mac && host.is_mac) {
        p.problems.push_back("macOS guests on a Mac run in the BriansTriadOS app, not in QEMU");
    } else if (mac) {
        // Apple's licence allows macOS virtual machines only on Apple computers, and Apple silicon
        // Macs need Virtualization.framework, which only exists on macOS.
        if (!host.apple_hardware || host.is_arm) {
            p.problems.push_back("macOS can only be run on an Apple computer; use the macOS app on a Mac");
        } else {
            osk_file = cfg.get("macos.osk_file");
            bootloader = cfg.get("macos.bootloader");
            if (osk_file.empty() || !readable(osk_file))
                p.problems.push_back("set macos.osk_file to a file holding this Mac's SMC key");
            if (bootloader.empty() || !readable(bootloader))
                p.problems.push_back("set macos.bootloader to an OpenCore disk image");
        }
    }
    if (!mac || (!host.is_mac && host.apple_hardware)) {
        if (host.qemu.empty())
            p.problems.push_back(host.is_mac ? "QEMU is not installed; run: brew install qemu swtpm" : "QEMU is not installed");
        const Firmware& fw = win ? host.uefi_secure : host.uefi;
        if (!fw.ok()) p.problems.push_back(host.is_mac ? "this QEMU has no UEFI firmware; run: brew reinstall qemu"
                                                      : "UEFI firmware not found (package ovmf, edk2-ovmf or qemu-efi-aarch64)");
        if (win && host.swtpm.empty()) p.problems.push_back("swtpm is not installed; Windows 11 needs a TPM");
        if (!host.hw_accel && cfg.get("accel") != "tcg") p.problems.push_back(host.accel_problem);
    }
    if (!readable(g.disk)) p.problems.push_back("disk not found: " + g.disk.string() + "; run: triados init");
    for (const auto& iso : {g.install_iso, g.drivers_iso})
        if (!iso.empty() && !readable(iso)) p.problems.push_back("ISO not found: " + iso.string());
    if (!p.ok()) return p;

    const bool tcg = cfg.get("accel") == "tcg";
    const bool shmem = !host.is_mac;
    const std::string mem = std::to_string(g.ram_mb) + "M";
    auto& a = p.qemu;
    auto add = [&a](std::initializer_list<std::string> v) { a.insert(a.end(), v); };

    a = {host.qemu, "-nodefaults", "-no-user-config", "-name", "triados-" + s};
    const Firmware& fw = win ? host.uefi_secure : host.uefi;
    const bool smm = win && !host.is_arm;

    std::string machine = host.is_arm ? "virt" : "q35";
    machine += tcg ? ",accel=tcg" : host.is_mac ? ",accel=hvf" : ",accel=kvm";
    if (smm) machine += ",smm=on";
    if (shmem) machine += ",memory-backend=mem";
    add({"-machine", machine});
    std::string cpu = tcg ? "max" : "host";
    if (win && !tcg && !host.is_arm && !host.is_mac) cpu += ",hv_relaxed,hv_spinlocks=0x1fff,hv_vapic,hv_time";
    if (mac) cpu += ",vendor=GenuineIntel,kvm=on";
    add({"-cpu", cpu, "-smp", std::to_string(g.vcpus), "-m", mem});
    if (shmem) add({"-object", "memory-backend-memfd,id=mem,size=" + mem + ",share=on"});

    // Boot firmware: shared read-only code, plus settings that belong to this guest.
    p.nvram_template = fw.vars;
    p.nvram = cfg.guest_dir(os) / "nvram.fd";
    if (smm) add({"-global", "driver=cfi.pflash01,property=secure,value=on"});
    add({"-drive", "if=pflash,unit=0,format=raw,readonly=on,file=" + q(fw.code),
         "-drive", "if=pflash,unit=1,format=raw,file=" + q(p.nvram)});

    // Display. The workspace window connects to the VNC socket; it is not reachable by network.
    const bool gl = g.gl && host.has_gl && !win;
    if (g.gl && !gl) p.notes.push_back("3D acceleration is not available for this guest on this host");
    add({"-vnc", "unix:" + q(p.vnc_socket), "-display", gl ? "egl-headless" : "none"});
    if (host.is_arm) add({"-device", win ? "ramfb" : gl ? "virtio-gpu-gl-pci" : "virtio-gpu-pci"});
    else add({"-device", win || mac ? "VGA,vgamem_mb=64" : gl ? "virtio-vga-gl" : "virtio-vga"});
    add({"-device", "qemu-xhci,id=usb", "-device", "usb-kbd,bus=usb.0", "-device", "usb-tablet,bus=usb.0"});
    add({"-qmp", "unix:" + q(p.qmp_socket) + ",server=on,wait=off"});
    add({"-device", "virtio-rng-pci"});
    if (win) add({"-rtc", "base=localtime"});

    // Storage. Windows and macOS have no virtio disk driver at install time.
    const std::string fmt = g.disk.extension() == ".qcow2" ? "qcow2" : "raw";
    if (mac) {
        std::string osk;
        std::getline(std::ifstream(osk_file), osk);
        add({"-device", "isa-applesmc,osk=" + q(osk)});
        const std::string bf = bootloader.extension() == ".qcow2" ? "qcow2" : "raw";
        add({"-drive", "if=none,id=boot,format=" + bf + ",file=" + q(bootloader), "-device", "ide-hd,drive=boot,bus=ide.3,bootindex=1"});
    }
    add({"-drive", "if=none,id=disk,format=" + fmt + ",discard=unmap,file=" + q(g.disk)});
    add({"-device", win   ? "nvme,serial=triados,drive=disk,bootindex=1"
                    : mac ? "ide-hd,drive=disk,bus=ide.4"
                          : "virtio-blk-pci,drive=disk,bootindex=1"});
    // An empty disk does not boot, so the firmware falls through to the installer; once the OS is
    // installed the disk wins. There is no need to eject.
    int cd = 0;
    for (const auto& iso : {g.install_iso, g.drivers_iso}) {
        if (iso.empty()) continue;
        const std::string id = "cd" + std::to_string(cd);
        add({"-drive", "if=none,id=" + id + ",media=cdrom,readonly=on,file=" + q(iso)});
        add({"-device", (host.is_arm ? "usb-storage,bus=usb.0,drive=" : "ide-cd,bus=ide." + std::to_string(cd) + ",drive=") + id +
                            ",bootindex=" + std::to_string(2 + cd)});
        ++cd;
    }

    add({"-netdev", "user,id=net", "-device",
         win && !host.is_arm ? "e1000e,netdev=net" : mac ? "vmxnet3,netdev=net" : "virtio-net-pci,netdev=net"});

    std::string audio = cfg.get("audio");
    if (audio == "auto") audio = host.audio;
    if (audio != "none" && !audio.empty())
        add({"-audiodev", audio + ",id=snd", "-device", "ich9-intel-hda", "-device", "hda-output,audiodev=snd"});

    // Clipboard: the guest runs spice-vdagent (Linux) or the SPICE guest tools (Windows).
    if (host.has_vdagent && !mac) {
        add({"-chardev", "qemu-vdagent,id=vdagent,name=vdagent,clipboard=on,mouse=off", "-device", "virtio-serial-pci", "-device",
             "virtserialport,chardev=vdagent,name=com.redhat.spice.0"});
    } else if (!mac) {
        p.notes.push_back("this QEMU was built without qemu-vdagent, so the clipboard will not sync");
    }

    // Shared folder.
    if (host.is_mac) {
        if (win) p.notes.push_back("shared folder: turn on File Sharing on the Mac, then open \\\\10.0.2.2 in Windows");
        else add({"-virtfs", "local,id=share,mount_tag=triad_home,security_model=mapped-xattr,path=" + q(cfg.shared_dir())});
    } else if (!mac) {
        if (host.virtiofsd.empty()) {
            p.notes.push_back("virtiofsd is not installed, so the shared folder is not attached");
        } else {
            const fs::path sock = run / (s + ".fs");
            p.helpers.push_back({"virtiofsd",
                                 {host.virtiofsd, "--socket-path=" + sock.string(), "--shared-dir=" + cfg.shared_dir().string(),
                                  "--sandbox=none", "--cache=auto"},
                                 sock});
            add({"-chardev", "socket,id=fs,path=" + q(sock), "-device", "vhost-user-fs-pci,chardev=fs,tag=triad_home"});
        }
    }

    if (win) {
        const fs::path sock = run / (s + ".tpm");
        p.helpers.push_back({"swtpm",
                             {host.swtpm, "socket", "--tpm2", "--tpmstate", "dir=" + (cfg.guest_dir(os) / "tpm").string(), "--ctrl",
                              "type=unixio,path=" + sock.string(), "--terminate"},
                             sock});
        add({"-chardev", "socket,id=tpm,path=" + q(sock), "-tpmdev", "emulator,id=tpm0,chardev=tpm", "-device",
             // The TPM's 1 KB "physical presence" memory is smaller than a page on Apple silicon, and
             // Hypervisor.framework refuses it. Windows does not need it.
             host.is_mac ? "tpm-tis-device,tpmdev=tpm0,ppi=off" : host.is_arm ? "tpm-tis-device,tpmdev=tpm0" : "tpm-crb,tpmdev=tpm0"});
    }

    std::istringstream extra(g.extra_args);
    for (std::string w; extra >> w;) a.push_back(w);
    return p;
}

} // namespace triados::core
