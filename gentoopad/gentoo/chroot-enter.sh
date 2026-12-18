#!/usr/bin/env bash
#
# Enter the iPad's Gentoo root (or the staging copy) in a qemu-arm chroot on
# this x86_64 host.  Run as root (sudo); needs qemu-user-static with the
# binfmt F flag registered (Fedora's qemu-user-static does this).
#
#   sudo bash chroot-enter.sh                  # the live root the iPad boots
#   sudo bash chroot-enter.sh ~/Projects/GENTOOPAD/gentoo/root   # staging copy
#
# The default target is the live NFS root: the device reads it live, so any
# emerge lands on the iPad at once.  The bind mounts are taken down on exit.
set -euo pipefail

TARGET="${1:-/srv/cascadia-root}"
[ -d "$TARGET/etc" ] || { echo "error: no root at $TARGET" >&2; exit 1; }
command -v qemu-arm-static >/dev/null || { echo "error: no qemu-arm-static" >&2; exit 1; }

mountpoint -q "$TARGET/proc" || mount --bind /proc "$TARGET/proc"
mountpoint -q "$TARGET/sys"  || mount --bind /sys  "$TARGET/sys"
mountpoint -q "$TARGET/dev"  || mount --bind /dev  "$TARGET/dev"
mountpoint -q "$TARGET/dev/pts" || mount --bind /dev/pts "$TARGET/dev/pts"
cp -L /etc/resolv.conf "$TARGET/etc/resolv.conf"

cleanup() {
    umount "$TARGET/dev/pts" "$TARGET/dev" "$TARGET/sys" "$TARGET/proc" 2>/dev/null || true
}
trap cleanup EXIT

echo "==> chroot $TARGET (armv7 under qemu); exit to tear down"
chroot "$TARGET" /bin/bash -l
