#include "kvm_process_supervisor.hpp"
#include <cassert>
#include <iostream>

int main() {
    using namespace triados::core;
    using namespace triados::linux_host;

    KvmProcessSupervisor sup("/var/lib/triados/vms", "/run/user/1000/triados");
    sup.mark_all_spawned();

    const auto& specs = sup.specs();
    assert(specs[0].vsock_cid == VSOCK_CID_LINUX && specs[0].spawned);
    assert(specs[1].vsock_cid == VSOCK_CID_MACOS && specs[1].qemu_cmdline.find("isa-applesmc") != std::string::npos);
    assert(specs[2].vsock_cid == VSOCK_CID_WINDOWS11 && specs[2].qemu_cmdline.find("tpm-tis") != std::string::npos);
    assert(specs[2].qemu_cmdline.find("vhost-user-gpu-pci") != std::string::npos);
    assert(specs[2].qemu_cmdline.find("vhost-user-fs-pci") != std::string::npos);

    std::cout << "[PASS] KvmProcessSupervisor: QEMU/KVM DMA-BUF, virtio-fs, AppleSMC, TPM2, and VSOCK specs verified.\n";
    return 0;
}
