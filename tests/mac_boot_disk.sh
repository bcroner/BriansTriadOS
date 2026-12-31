#!/usr/bin/env bash
# Makes a small bootable ARM64 disk on a Mac, for the app's --self-test. usage: mac_boot_disk.sh <out.img>
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
mkdir -p "$t/files/EFI/BOOT"
python3 "$here/tiny_efi.py" "$t/files/EFI/BOOT/BOOTAA64.EFI"
hdiutil create -quiet -size 64m -fs "MS-DOS FAT32" -volname TRIADTEST -layout GPTSPUD "$t/d.dmg"
mkdir "$t/mnt"
hdiutil attach -quiet -nobrowse -mountpoint "$t/mnt" "$t/d.dmg"
cp -RX "$t/files/EFI" "$t/mnt/" || { hdiutil detach -quiet "$t/mnt"; exit 1; }
hdiutil detach -quiet "$t/mnt"
hdiutil convert -quiet "$t/d.dmg" -format UDTO -o "$t/raw"
mv "$t/raw.cdr" "$1"
