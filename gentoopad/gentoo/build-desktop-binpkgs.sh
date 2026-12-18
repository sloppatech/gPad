#!/usr/bin/env bash
#
# build-desktop-binpkgs.sh -- cross-build the X11 desktop stack (xorg-server,
# openbox, xterm and their deps) for the iPad's armv7 Gentoo root as binary
# packages, in the qemu-arm chroot on this x86_64 host.  Run as root:
#
#   sudo bash build-desktop-binpkgs.sh
#
# Binpkgs land in $TARGET/var/cache/binpkgs; the full log in
# /tmp/desktop-build.log.  Safe to re-run: emerge resumes where it stopped.
# Afterwards tools/push-desktop-binpkgs.sh installs them on the iPad.
#
set -euo pipefail

TARGET="${1:-/srv/cascadia-root}"
LOG=/tmp/desktop-build.log
[ -d "$TARGET/etc" ] || { echo "error: no root at $TARGET" >&2; exit 1; }
command -v qemu-arm-static >/dev/null || { echo "error: no qemu-arm-static" >&2; exit 1; }

mountpoint -q "$TARGET/proc" || mount --bind /proc "$TARGET/proc"
mountpoint -q "$TARGET/sys"  || mount --bind /sys  "$TARGET/sys"
mountpoint -q "$TARGET/dev"  || mount --bind /dev  "$TARGET/dev"
mountpoint -q "$TARGET/dev/pts" || mount --bind /dev/pts "$TARGET/dev/pts"
mountpoint -q "$TARGET/dev/shm" || mount -t tmpfs -o mode=1777 shm "$TARGET/dev/shm"
cp -L /etc/resolv.conf "$TARGET/etc/resolv.conf"
cleanup() {
    umount "$TARGET/dev/shm" "$TARGET/dev/pts" "$TARGET/dev" "$TARGET/sys" "$TARGET/proc" 2>/dev/null || true
}
trap cleanup EXIT

# X on globally (pango, cairo and friends want it for openbox); the GPU has no
# OpenGL driver, so X renders software on /dev/fb0: no glamor, fbdev video,
# libinput touch.
sed -i 's/^USE="-X /USE="X /; s/^USE="\(.*\) -X /USE="\1 X /' "$TARGET/etc/portage/make.conf"
grep -q '^INPUT_DEVICES=' "$TARGET/etc/portage/make.conf" || \
    printf '\nINPUT_DEVICES="libinput"\nVIDEO_CARDS="fbdev"\n' >> "$TARGET/etc/portage/make.conf"
mkdir -p "$TARGET/etc/portage/package.use"
grep -q glamor "$TARGET/etc/portage/package.use/desktop" 2>/dev/null || \
    echo "x11-base/xorg-server -glamor" >> "$TARGET/etc/portage/package.use/desktop"

echo "==> chroot $TARGET: sync + desktop binpkgs (log: $LOG)"
chroot "$TARGET" /bin/bash -lc '
    set -e
    emaint sync -a
    FEATURES="${FEATURES} autounmask-continue" MAKEOPTS="-j4" emerge --buildpkg --noreplace \
        --autounmask-write --autounmask-continue \
        x11-base/xorg-server x11-wm/openbox x11-terms/xterm
' </dev/null >>"$LOG" 2>&1

echo "==> done.  binpkgs:"
ls -l "$TARGET"/var/cache/binpkgs/x11-base/ "$TARGET"/var/cache/binpkgs/x11-wm/ 2>/dev/null || true
tail -5 "$LOG"
