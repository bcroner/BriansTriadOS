#!/usr/bin/env bash
# Builds a small bootable UEFI disk: signed shim + GRUB + this distribution's signed kernel, and an
# initramfs with BusyBox and agent.c. It boots under Secure Boot, just as an installed Linux does.
# usage: build_disk.sh <out.img> <slug> <color-hex>
set -euo pipefail
out=$1 slug=$2 color=$3
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
kver=${KVER:-$(ls /lib/modules | sort -V | while read -r k; do [ -r "/boot/vmlinuz-$k" ] && echo "$k"; done | tail -1)}
root=$work/root; mkdir -p "$root"/{bin,dev,proc,sys,mnt,lib,run}
cp /bin/busybox "$root/bin/"
gcc -O1 -static -Wall -o "$root/bin/agent" "$here/agent.c"

mods=(nvme xhci-pci usbhid hid-generic virtio-gpu virtiofs efi-pstore)
list=()
for m in "${mods[@]}"; do
  while read -r kind p _; do
    [ "$kind" = insmod ] || continue
    b=$(basename "${p%.zst}"); b=${b%.xz}
    [[ " ${list[*]-} " == *" $b "* ]] && continue
    case $p in *.zst) zstd -qdc "$p" ;; *.xz) xz -dc "$p" ;; *) cat "$p" ;; esac > "$root/lib/$b"
    list+=("$b")
  done < <(modprobe -S "$kver" --show-depends "$m" 2>/dev/null)
done
cat > "$root/init" <<I
#!/bin/busybox sh
/bin/busybox --install -s /bin
export PATH=/bin
mount -t devtmpfs dev /dev; mount -t proc p /proc; mount -t sysfs s /sys
for m in ${list[*]}; do insmod /lib/\$m; done
for i in 1 2 3 4 5 6 7 8 9 10; do mount -t virtiofs triad_home /mnt && break; sleep 1; done
sleep 1
for p in /sys/class/virtio-ports/*; do
  [ "\$(cat \$p/name)" = com.redhat.spice.0 ] && ln -s /dev/\$(basename \$p) /dev/spice
done
{ echo "booted \$(uname -r)"
  [ -e /dev/tpm0 ] && echo "tpm \$(cat /sys/class/tpm/tpm0/tpm_version_major)"
  [ -b /dev/nvme0n1 ] && echo nvme
  [ -b /dev/vda ] && echo virtio-disk
  dmesg | grep -i 'secure boot'
  cat /sys/class/drm/card*-*/modes 2>/dev/null | head -1 | sed 's/^/mode /'
} > /mnt/$slug.log
echo 0 > /proc/sys/kernel/printk; echo 0 > /sys/class/graphics/fbcon/cursor_blink 2>/dev/null
agent $slug $color
umount /mnt; sync; poweroff -f
I
chmod +x "$root/init"
(cd "$root" && find . | cpio -oH newc --quiet | gzip -1) > "$work/initrd"
cat > "$work/grub.cfg" <<'G'
search --file --set=root /triados-test
linux /vmlinuz quiet vt.global_cursor_default=0
initrd /initrd
boot
G
touch "$work/mark"
truncate -s 220M "$work/esp"
mkfs.vfat -F32 "$work/esp" >/dev/null
export MTOOLS_SKIP_CHECK=1
mmd -i "$work/esp" ::/EFI ::/EFI/BOOT ::/EFI/ubuntu
shim=/usr/lib/shim/shimx64.efi.signed; [ -e "$shim" ] || shim=/usr/lib/shim/shimx64.efi.signed.latest
mcopy -i "$work/esp" "$shim" ::/EFI/BOOT/BOOTX64.EFI
mcopy -i "$work/esp" /usr/lib/grub/x86_64-efi-signed/grubx64.efi.signed ::/EFI/BOOT/grubx64.efi
mcopy -i "$work/esp" "$work/grub.cfg" ::/EFI/ubuntu/grub.cfg
mcopy -i "$work/esp" "$work/grub.cfg" ::/EFI/BOOT/grub.cfg
mcopy -i "$work/esp" "/boot/vmlinuz-$kver" ::/vmlinuz
mcopy -i "$work/esp" "$work/initrd" ::/initrd
mcopy -i "$work/esp" "$work/mark" ::/triados-test
rm -f "$out"; truncate -s 224M "$out"
printf 'label: gpt\nstart=2048, size=%s, type=U\n' $((220*2048)) | sfdisk -q "$out"
dd if="$work/esp" of="$out" bs=1M seek=1 conv=notrunc status=none
