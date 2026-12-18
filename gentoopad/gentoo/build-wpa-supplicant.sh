#!/usr/bin/env bash
#
# build-wpa-supplicant.sh -- rebuild net-wireless/wpa_supplicant for the iPad
# with gentoo/patches/net-wireless/wpa_supplicant/ applied (no PSK 4-way
# handshake offload: Apple's BCM4334 firmware supplicant never completes it,
# so every join died after 10 s).  Builds in the qemu-arm chroot as a binpkg.
# Run as root:
#
#   sudo bash build-wpa-supplicant.sh [/srv/cascadia-root]
#
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TARGET="${1:-/srv/cascadia-root}"
LOG=/tmp/wpa-build.log
[ -d "$TARGET/etc" ] || { echo "error: no root at $TARGET" >&2; exit 1; }

mkdir -p "$TARGET/etc/portage/patches/net-wireless/wpa_supplicant"
cp "$HERE"/patches/net-wireless/wpa_supplicant/*.patch \
   "$TARGET/etc/portage/patches/net-wireless/wpa_supplicant/"

mountpoint -q "$TARGET/proc" || mount --bind /proc "$TARGET/proc"
mountpoint -q "$TARGET/sys"  || mount --bind /sys  "$TARGET/sys"
mountpoint -q "$TARGET/dev"  || mount --bind /dev  "$TARGET/dev"
mountpoint -q "$TARGET/dev/pts" || mount --bind /dev/pts "$TARGET/dev/pts"
cp -L /etc/resolv.conf "$TARGET/etc/resolv.conf"
trap 'umount "$TARGET/dev/pts" "$TARGET/dev" "$TARGET/sys" "$TARGET/proc" 2>/dev/null || true' EXIT

echo "==> building wpa_supplicant (log: $LOG)"
chroot "$TARGET" /bin/bash -lc 'MAKEOPTS="-j4" emerge --oneshot --buildpkg net-wireless/wpa_supplicant' \
    </dev/null >"$LOG" 2>&1 || { tail -30 "$LOG"; exit 1; }

grep -q 'no-psk-handshake-offload' "$LOG" \
    && echo "==> user patch applied" \
    || { echo "error: the user patch was NOT applied, see $LOG" >&2; exit 1; }
ls -l "$TARGET"/var/cache/binpkgs/net-wireless/wpa_supplicant/
