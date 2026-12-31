#!/usr/bin/env bash
# End-to-end test: two real virtual machines in the real window, on a virtual display.
#
# The "linux" and "win11" tabs both boot a small Linux test guest (Windows itself cannot be
# redistributed), but through each guest's own hardware: win11 uses Secure Boot, TPM 2.0 and NVMe.
# Needs: qemu-system-x86 ovmf swtpm virtiofsd shim-signed grub-efi-amd64-signed busybox-static
#        mtools dosfstools fdisk xvfb openbox xdotool xclip imagemagick, and a kernel in /boot.
# usage: e2e.sh <path-to-triados> [directory for screenshots]
set -euo pipefail
triados=$(realpath "$1") shots=${2:-}
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d /tmp/triade2e.XXXX)
export TRIADOS_STORAGE_DIR=$t/vms TRIADOS_SHARED_DIR=$t/shared TRIADOS_RUNTIME_DIR=$t/run DISPLAY=:${E2E_DISPLAY:-77} SDL_VIDEODRIVER=x11
unset WAYLAND_DISPLAY
pids=()
finish() {
  code=$?
  if [ $code != 0 ]; then
    echo "--- failed; state follows"
    "$triados" status || true
    tail -n 30 "$t"/up.log "$t"/run/*.log "$t"/shared/* 2>/dev/null || true
    [ -n "$shots" ] && import -window root "$shots/failure.png" 2>/dev/null || true
  fi
  for p in "${pids[@]}"; do kill "$p" 2>/dev/null || true; done
  wait 2>/dev/null || true
  rm -rf "$t"
  exit $code
}
trap finish EXIT
ok() { echo "ok  $*"; }
die() { echo "FAIL $*"; exit 1; }
until_ok() { # <seconds> <what> <command...>
  local end=$((SECONDS + $1)) what=$2; shift 2
  until "$@" >/dev/null 2>&1; do [ $SECONDS -lt $end ] || die "$what"; sleep 0.3; done
  ok "$what"
}
pixel() { [ "$(import -window root -crop "1x1+640+500" -depth 8 txt:- | grep -o '#[0-9A-F]\{6\}' | head -1)" = "$1" ]; }
shot() { if [ -n "$shots" ]; then import -window root "$shots/$1.png"; fi; }
in_log() { grep -q "$2" "$t/shared/$1.$3"; }

mkdir -p "$t"/vms/{linux,win11}
"$here/guest/build_disk.sh" "$t/vms/linux/disk.img" linux 2060c0
"$here/guest/build_disk.sh" "$t/vms/win11/disk.img" win11 c06020
"$triados" init >/dev/null
[ -w /dev/kvm ] || "$triados" config accel tcg
for g in linux win11; do "$triados" config $g.ram_mb 768; "$triados" config $g.vcpus 1; done

Xvfb "$DISPLAY" -screen 0 1280x836x24 >/dev/null 2>&1 & pids+=($!)
until_ok 20 "virtual display" xdotool getdisplaygeometry
openbox >/dev/null 2>&1 & pids+=($!)
sleep 1
"$triados" up --fullscreen > "$t/up.log" 2>&1 & up=$!; pids+=($up)

for g in linux win11; do
  until_ok 300 "$g boots and writes to the shared folder" in_log $g "agent ready" log
  until_ok 5 "$g has its screen" in_log $g "^screen" log
done
in_log win11 "^tpm 2" log && in_log win11 "^nvme" log && ok "win11 slot has a TPM 2.0 and an NVMe disk"
grep -iq "secure boot enabled" "$t/shared/win11.log" && ok "win11 slot booted with Secure Boot on" || die "Secure Boot is off"
in_log linux "^mode 1280x800" log && ok "linux guest was told the window's resolution (1280x800)" || die "wrong mode: $(cat "$t/shared/linux.log")"

"$triados" switch linux >/dev/null
until_ok 20 "linux tab shows the linux guest's screen" pixel "#2060C0"; shot linux
xdotool mousemove 640 500 click 1; xdotool key a
until_ok 10 "typing reaches the linux guest" in_log linux "^key 30 1" input
until_ok 10 "clicks reach the linux guest" in_log linux "^key 272 1" input

xdotool keydown super key Tab keyup super
until_ok 10 "Super+Tab moves to macOS" bash -c "'$triados' status | grep -q '^\* macos'"; shot macos
xdotool key super+F3
until_ok 20 "Super+F3 shows the win11 guest's screen" pixel "#C06020"; shot win11
! grep -q "^key 12[56] 1" "$t"/shared/*.input && ok "tab hotkeys did not press Super inside a guest" || die "Super leaked"
xdotool key b
until_ok 10 "typing now reaches the win11 guest" in_log win11 "^key 48 1" input
! in_log linux "^key 48 " input && ok "and no longer the linux guest" || die "key sent to the wrong guest"
xdotool mousemove 100 18 click 1
until_ok 10 "clicking a tab switches" pixel "#2060C0"
xdotool key ctrl+alt+3
until_ok 10 "Ctrl+Alt+3 switches" pixel "#C06020"

printf 'from linux € 日本' > "$t/shared/linux.copy.tmp"; mv "$t/shared/linux.copy.tmp" "$t/shared/linux.copy"
until_ok 15 "copy in linux, paste in win11" grep -qx 'from linux € 日本' "$t/shared/win11.pasted"
until_ok 10 "copy in linux, paste on the host" bash -c "[ \"\$(timeout 2 xclip -o -selection clipboard)\" = 'from linux € 日本' ]"
printf 'from the host ✓' | xclip -i -selection clipboard
until_ok 15 "copy on the host, paste in linux" grep -qx 'from the host ✓' "$t/shared/linux.pasted"
until_ok 15 "copy on the host, paste in win11" grep -qx 'from the host ✓' "$t/shared/win11.pasted"

"$triados" stop win11 >/dev/null
until_ok 60 "win11 shuts down from its power button" bash -c "'$triados' status | grep -q 'win11  stopped'"
in_log win11 "power button" log || die "the guest never saw the button"
"$triados" start win11 >/dev/null; until_ok 5 "win11 starts again" bash -c "'$triados' status | grep -q 'win11  running'"
"$triados" kill win11 >/dev/null
"$triados" quit >/dev/null
until_ok 100 "quit shuts everything down" bash -c "! kill -0 $up"
! pgrep -f "$t/run" >/dev/null && ok "no processes left behind" || die "left behind: $(pgrep -af "$t/run")"
echo "end-to-end test passed"
