#!/usr/bin/env bash
set -euo pipefail

# BriansTriadOS Guest VM Provisioning Helper (Linux + macOS + Windows 11 Pro)
TRIAD_DIR="${TRIADOS_STORAGE_DIR:-${HOME}/TriadOS_VMs}"
SHARED_DIR="${TRIADOS_SHARED_DIR:-${HOME}/TriadShared}"

mkdir -p "${TRIAD_DIR}/linux" "${TRIAD_DIR}/macos" "${TRIAD_DIR}/win11/tpm" "${SHARED_DIR}"

echo "[1/3] Provisioning Linux (Ubuntu Cloud / Wayland) disk image..."
if command -v qemu-img >/dev/null 2>&1; then
    [ -f "${TRIAD_DIR}/linux/ubuntu_triad.qcow2" ] || qemu-img create -f qcow2 "${TRIAD_DIR}/linux/ubuntu_triad.qcow2" 64G
    [ -f "${TRIAD_DIR}/win11/win11_pro_triad.qcow2" ] || qemu-img create -f qcow2 "${TRIAD_DIR}/win11/win11_pro_triad.qcow2" 128G
else
    touch "${TRIAD_DIR}/linux/ubuntu_triad.qcow2" "${TRIAD_DIR}/win11/win11_pro_triad.qcow2"
fi

echo "[2/3] Configuring macOS guest bundle directory (${TRIAD_DIR}/macos)..."
cat << JSON > "${TRIAD_DIR}/macos/guest_manifest.json"
{
  "linux": { "disk": "${TRIAD_DIR}/linux/ubuntu_triad.qcow2", "vcpus": 4, "ram_mb": 8192 },
  "macos": { "bundle": "${TRIAD_DIR}/macos", "vcpus": 4, "ram_mb": 8192 },
  "win11": { "disk": "${TRIAD_DIR}/win11/win11_pro_triad.qcow2", "tpm_dir": "${TRIAD_DIR}/win11/tpm", "vcpus": 4, "ram_mb": 16384 },
  "shared_virtiofs": "${SHARED_DIR}"
}
JSON

echo "[3/3] Provisioning complete. Manifest written to ${TRIAD_DIR}/macos/guest_manifest.json"
