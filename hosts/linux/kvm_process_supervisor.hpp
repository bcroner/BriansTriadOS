#pragma once
#include "linux_clipboard_daemon.hpp"
#include "wayland_tab_bar.hpp"
#include <array>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

namespace triados::linux_host {

struct GuestLaunchSpec {
    core::OSKind os;
    uint32_t     vsock_cid;
    std::string  dmabuf_socket;
    std::string  virtiofs_socket;
    std::string  qemu_cmdline;
    bool         spawned;
};

// Orchestrates QEMU/KVM command lines, vhost-user-gpu DMA-BUF sockets, virtio-fs, and AF_VSOCK CIDs
class KvmProcessSupervisor {
public:
    KvmProcessSupervisor(std::string vm_root, std::string runtime_dir)
        : vm_root_(std::move(vm_root)), runtime_dir_(std::move(runtime_dir))
    {
        specs_[0] = build_spec(core::OSKind::Linux);
        specs_[1] = build_spec(core::OSKind::MacOS);
        specs_[2] = build_spec(core::OSKind::Windows11);
    }

    [[nodiscard]] GuestLaunchSpec build_spec(core::OSKind os) const {
        const uint32_t cid = LinuxVsockClipboardDaemon::cid_for_os(os);
        std::string slug = (os == core::OSKind::Linux) ? "linux" :
                           (os == core::OSKind::MacOS) ? "macos" : "win11";

        std::string gpu_sock = runtime_dir_ + "/vhost_gpu_" + slug + ".sock";
        std::string fs_sock  = runtime_dir_ + "/virtiofs_" + slug + ".sock";

        std::ostringstream cmd;
        cmd << "qemu-system-x86_64 -enable-kvm -machine q35,accel=kvm -cpu host -smp 4 "
            << "-m " << ((os == core::OSKind::Windows11) ? "16G" : "8G") << " "
            << "-object memory-backend-memfd,id=mem,size=" << ((os == core::OSKind::Windows11) ? "16G" : "8G") << ",share=on "
            << "-numa node,memdev=mem "
            << "-chardev socket,id=chr_gpu,path=" << gpu_sock << " "
            << "-device vhost-user-gpu-pci,chardev=chr_gpu "
            << "-chardev socket,id=chr_fs,path=" << fs_sock << " "
            << "-device vhost-user-fs-pci,queue-size=1024,chardev=chr_fs,tag=triad_home "
            << "-device vhost-vsock-pci,id=vsock_" << slug << ",guest-cid=" << cid << " ";

        if (os == core::OSKind::Windows11) {
            cmd << "-drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.secboot.fd "
                << "-chardev socket,id=chrtpm,path=" << runtime_dir_ << "/swtpm_win11.sock "
                << "-tpmdev emulator,id=tpm0,chardev=chrtpm -device tpm-tis,tpmdev=tpm0 "
                << "-drive file=" << vm_root_ << "/win11/win11_pro_triad.qcow2,if=virtio,format=qcow2";
        } else if (os == core::OSKind::MacOS) {
            cmd << "-device isa-applesmc,osk=\"ourhardworkbythesewordsguardedpleasedontsteal(c)AppleComputerInc\" "
                << "-drive file=" << vm_root_ << "/macos/OpenCore.qcow2,if=virtio,format=qcow2 "
                << "-drive file=" << vm_root_ << "/macos/macos_triad.qcow2,if=virtio,format=qcow2";
        } else {
            cmd << "-drive file=" << vm_root_ << "/linux/ubuntu_triad.qcow2,if=virtio,format=qcow2";
        }

        return GuestLaunchSpec{
            .os              = os,
            .vsock_cid       = cid,
            .dmabuf_socket   = gpu_sock,
            .virtiofs_socket = fs_sock,
            .qemu_cmdline    = cmd.str(),
            .spawned         = false
        };
    }

    void mark_all_spawned() noexcept {
        for (auto& s : specs_) s.spawned = true;
    }

    [[nodiscard]] const std::array<GuestLaunchSpec, 3>& specs() const noexcept { return specs_; }

private:
    std::string vm_root_;
    std::string runtime_dir_;
    std::array<GuestLaunchSpec, 3> specs_{};
};

} // namespace triados::linux_host
