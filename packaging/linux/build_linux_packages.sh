#!/usr/bin/env bash
# Builds a .deb, and an AppImage when linuxdeploy is available.
# usage: build_linux_packages.sh [build directory] [output directory]
set -euo pipefail
repo=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
build=$(cd "${1:-$repo/build}" && pwd)
mkdir -p "${2:-$repo/dist}"; out=$(cd "${2:-$repo/dist}" && pwd)
version=$(sed -n 's/^project(BriansTriadOS VERSION \([0-9.]*\).*/\1/p' "$repo/CMakeLists.txt")
arch=$(dpkg --print-architecture)
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT

root=$work/deb
DESTDIR=$root cmake --install "$build" --prefix /usr --strip >/dev/null
install -Dm644 "$repo/LICENSE" "$root/usr/share/doc/brianstriados/copyright"
mkdir -p "$root/DEBIAN" "$work/debian"
echo "Source: brianstriados" > "$work/debian/control"
libs=$(cd "$work" && dpkg-shlibdeps -O "$root/usr/bin/triados" | sed -n 's/^shlibs:Depends=//p')
case $arch in
  arm64) vm="qemu-system-arm, qemu-efi-aarch64" ;;
  *)     vm="qemu-system-x86, ovmf" ;;
esac
cat > "$root/DEBIAN/control" <<C
Package: brianstriados
Version: $version
Section: otherosfs
Priority: optional
Architecture: $arch
Maintainer: Brian Edward Croner <brian@rznai.com>
Depends: $libs, $vm, swtpm, virtiofsd
Homepage: https://github.com/bcroner/BriansTriadOS
Description: Linux, macOS and Windows 11 Pro in one window
 Runs each operating system in its own virtual machine with a tab for each,
 a shared clipboard and a shared folder. macOS guests need a Mac.
C
deb=$out/brianstriados_${version}_$arch.deb
dpkg-deb --build --root-owner-group "$root" "$deb" >/dev/null
echo "Built $deb"

if command -v linuxdeploy >/dev/null; then
  app=$work/AppDir
  DESTDIR=$app cmake --install "$build" --prefix /usr >/dev/null
  (cd "$out" && LINUXDEPLOY_OUTPUT_VERSION=$version APPIMAGE_EXTRACT_AND_RUN=1 linuxdeploy --appdir "$app" \
     -d "$repo/packaging/linux/brianstriados.desktop" -i "$repo/assets/brianstriados.svg" --output appimage >"$work/log" 2>&1) || { tail -20 "$work/log"; exit 1; }
  ls "$out"/*.AppImage
else
  echo "No AppImage: linuxdeploy is not installed"
fi
