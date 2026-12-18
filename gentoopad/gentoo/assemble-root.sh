#!/usr/bin/env bash
#
# Assemble a Gentoo root for the iPad mini 1 (iPad2,5 / p105ap) on top of the
# Cascadia boot chain.
#
# Cascadia owns the kernel, the boot chain and stage 1 (/init in the
# initramfs); this script builds the userspace it hands control to.  Stage 1
# switch_roots into whatever root has /sbin/p105-stage2 and execs it, then
# refreshes the boot's own files (stage 2, z2-boot, p105-keys, busybox.static,
# the wifi helper, firmware, ssh host key, authorized_keys) onto the root at
# every boot.  The root must provide everything else stage 2 runs: dropbear,
# the getty/login applets, the shell, and the firmware stage 1 does not
# refresh.
#
#   ./assemble-root.sh            # (re)build gentoopad/gentoo/root
#
# Everything is copied from trees already on disk:
#   - stage3 (Gentoo):    gentoo/root, unpacked from gentoo/dl/stage3-*.tar.xz
#   - desktop root:       gentoo/alpine-stage, unpacked from the Cascadia
#                         prebuilt desktop-root.tar.xz (the glue's source)
#   - derived firmware:   devices/a5/build/firmware (from the user's own IPSW)
#
# Ownership: the tree stays owned by the building user; tools/linux-nfs-export.sh
# chowns it to root when it syncs it into /srv/cascadia-root.  Device nodes are
# not created: stage 1 mounts devtmpfs over /dev before anything reads it.
set -euo pipefail

GENTOOPAD="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ROOT="$GENTOOPAD/gentoo/root"
ALPINE="$GENTOOPAD/gentoo/alpine-stage"
CASCADIA="${CASCADIA:-$(dirname "$GENTOOPAD")}"	# the fork's top: devices/a5 is Cascadia's tree
FW="$CASCADIA/devices/a5/build/firmware"
PUBKEY="$HOME/.ssh/cascadia.pub"

fail() { echo "error: $*" >&2; exit 1; }
have() { [ -e "$1" ]; }

[ -d "$ROOT/etc" ]        || fail "no stage3 at $ROOT (unpack gentoo/dl/stage3-*.tar.xz there first)"
[ -d "$ALPINE/sbin" ]     || fail "no Alpine desktop root at $ALPINE"
[ -f "$FW/P105.mtprops" ] || fail "no derived firmware at $FW (run ./cascadia a5 firmware)"

echo "==> Cascadia glue: sbin helpers, wifi/bluetooth, busybox.static"
# stage 2 runs these by absolute path; all static ARM or POSIX sh scripts.
for f in sbin/p105-keys sbin/z2-boot sbin/nandctl sbin/iosnand sbin/p105-nand-root \
         usr/bin/wifi usr/bin/bluetooth usr/bin/cascadia-board usr/bin/ios \
         bin/busybox.static etc/asound.conf etc/motd; do
    [ -e "$ALPINE/$f" ] || fail "glue missing in the Alpine tree: $f"
    install -D "$ALPINE/$f" "$ROOT/$f"
done
# stage 2 itself comes from the initramfs at every boot, but the root needs a
# copy to exist: stage 1's Cascadia-root test and nfs-export's check both look
# at /sbin/p105-stage2, and the first boot execs it.
install -D "$ALPINE/sbin/p105-stage2" "$ROOT/sbin/p105-stage2"

echo "==> fbkeyboard + font: the glass console's on-screen keyboard"
# stage 2 starts it when it finds the touchscreen and a TTF font; without
# it the glass shows a shell no one can type into.  Its musl libs (freetype
# and theirs) were laid down in the musl runtime section above.
install -D "$ALPINE/usr/share/fonts/dejavu/DejaVuSans.ttf" \
    "$ROOT/usr/share/fonts/dejavu/DejaVuSans.ttf"

echo "==> firmware: tree's base + the IPSW-derived per-device files"
mkdir -p "$ROOT/lib/firmware/brcm" "$ROOT/lib/firmware/apple"
cp -a "$ALPINE/lib/firmware/." "$ROOT/lib/firmware/"
for f in P105.mtprops mtcal.bin BCM4334B0.hcd brcmfmac4334.bin brcmfmac4334-nvram.txt; do
    [ -f "$FW/$f" ] && cp -f "$FW/$f" "$ROOT/lib/firmware/$f" || true
done
[ -f "$FW/brcmfmac4334-nvram.txt" ] && cp -f "$FW/brcmfmac4334-nvram.txt" "$ROOT/lib/firmware/brcm/" || true
cp -f "$FW"/apple/* "$ROOT/lib/firmware/apple/" 2>/dev/null || true
rm -f "$ROOT/lib/firmware/BCM4334B0.hcd" "$ROOT/lib/firmware/brcmfmac4334.bin" \
      "$ROOT/lib/firmware/brcmfmac4334-nvram.txt" 2>/dev/null || true

echo "==> ssh: Alpine's dropbear + its musl runtime (stage 2 starts it by name)"
# Cascadia's musl binaries (dropbear, fbkeyboard) live on a glibc root.  The
# musl loader searches /lib first and would bind glibc's same-named libs
# (libbz2, libpng16: "unsupported relocation"), so all musl libs go into
# their own directory, and /etc/ld-musl-armhf.path -- which only the musl
# loader reads -- points there.  The loader itself stays in /lib: it is the
# ELF interpreter named in each binary's header.
MUSL="$ROOT/opt/cascadia-musl/lib"
mkdir -p "$MUSL"
cp -f "$ALPINE/lib/ld-musl-armhf.so.1" "$ROOT/lib/"
ln -sf ld-musl-armhf.so.1 "$MUSL/libc.musl-armhf.so.1"
for lib in usr/sbin/dropbear usr/bin/fbkeyboard; do
    [ -e "$ALPINE/$lib" ] || fail "musl binary missing in the Alpine tree: $lib"
    install -D "$ALPINE/$lib" "$ROOT/$lib"
done
# every non-libc DT_NEEDED of those binaries, out of the Alpine tree
for lib in usr/lib/libz.so.1 usr/lib/libutmps.so.0.1 usr/lib/libfreetype.so.6 \
           usr/lib/libbz2.so.1 usr/lib/libpng16.so.16 usr/lib/libbrotlidec.so.1 usr/lib/libbrotlicommon.so.1 usr/lib/libskarnet.so.2.15; do
    [ -e "$ALPINE/$lib" ] || fail "musl lib missing in the Alpine tree: $lib"
    cp -f "$ALPINE/$lib" "$MUSL/"
done
mkdir -p "$ROOT/etc"
echo "/opt/cascadia-musl/lib" > "$ROOT/etc/ld-musl-armhf.path"
# the stage3's zlib soname symlink, restored if a previous run's musl copy
# clobbered it (the musl libs now live apart, so this is just belt and braces)
[ -e "$ROOT/usr/lib/libz.so.1" ] || ln -s libz.so.1.4 "$ROOT/usr/lib/libz.so.1"

echo "==> busybox applets stage 2 calls by absolute path"
# /sbin/getty and /bin/login: busybox multi-calls by argv[0].  /bin/login is
# what getty's -l wrapper runs (`login -f root`, already authenticated).
ln -sf /bin/busybox.static "$ROOT/sbin/getty"
ln -sf /bin/busybox.static "$ROOT/bin/login"
# The clock loop runs `ntpd -n -q -p pool.ntp.org`; busybox's ntpd does that.
ln -sf /bin/busybox.static "$ROOT/usr/bin/ntpd"
# Fills for anything the stage3 base leaves out, so stage 2 never hits a
# missing command.  Only added when the root does not have the tool already.
for applet in ip hostname awk; do
    case $applet in
        ip)       p=usr/sbin/ip ;;
        hostname) p=bin/hostname ;;
        awk)      p=usr/bin/awk ;;
    esac
    if [ ! -e "$ROOT/$p" ]; then
        mkdir -p "$(dirname "$ROOT/$p")"
        ln -sf /bin/busybox.static "$ROOT/$p"
        echo "    $p -> busybox ($applet was missing)"
    fi
done

echo "==> Gentoo config"
cat > "$ROOT/etc/conf.d/hostname" <<'EOF'
# Set to the hostname of this machine
hostname="p105ap"
EOF
grep -q p105ap "$ROOT/etc/hosts" 2>/dev/null || \
    echo "127.0.0.1     p105ap localhost" >> "$ROOT/etc/hosts"
# Root on NFS: no swap, no local filesystems.  /run and /tmp are tmpfs'd by
# stage 2 itself.
printf '# p105ap root: NFS for now (stage 1 mounts everything)\n' > "$ROOT/etc/fstab"
# Portage: the device is a 512 MB dual-core Cortex-A9; nothing heavy compiles
# on it.  Cross work happens on the host through a qemu chroot (see
# chroot-enter.sh); these flags are what that chroot and the device agree on.
cat > "$ROOT/etc/portage/make.conf" <<'EOF'
CHOST="armv7a-unknown-linux-gnueabihf"
CFLAGS="-O2 -pipe -march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=hard"
CXXFLAGS="${CFLAGS}"
MAKEOPTS="-j2"
EMERGE_DEFAULT_OPTS="--jobs=2 --load-average=2 --with-bdeps=y"
FEATURES="buildpkg -userfetch"
USE="-X -gtk -qt5"
INPUT_DEVICES="libinput"
VIDEO_CARDS=""
EOF

echo "==> root login: the image's authorized_keys, preseeded for the first boot"
install -d -m 700 "$ROOT/root/.ssh"
if [ -f "$PUBKEY" ]; then cp -f "$PUBKEY" "$ROOT/root/.ssh/authorized_keys"; chmod 600 "$ROOT/root/.ssh/authorized_keys"; fi
# busybox `login -f root` skips auth; dropbear runs with -s (keys only).
# Root's password stays locked.

echo "==> root: $(du -sh "$ROOT" | cut -f1)  (glue + stage3, glibc/OpenRC)"
echo "    next: SRC=$ROOT bash $CASCADIA/devices/a5/tools/linux-nfs-export.sh on"
