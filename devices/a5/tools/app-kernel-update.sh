#!/usr/bin/env bash
# tools/app-kernel-update.sh -- make the Cascadia app boot this tree's kernel.
#
# With iOS up, unlocked and on the cable.  First the boot files the app boots
# now (/kernelcache, /ramdisk, /devicetree and the app's manifest) are copied
# to /var/root/cascadia/backup-<date>/ on iOS and checked; only then does
# app/install-dev.sh put build/pcless/out's in their place (and the release's
# app package again, the same app).  No release tag: the app's update prompt
# stays off, so it does not offer the release kernel back.
#
#   bash tools/app-kernel-update.sh            # back up, then install
#   bash tools/app-kernel-update.sh restore DIR # put a backup back
#
# Build the files first: ./cascadia a5 build, then scripts/make-pcless.py into
# build/pcless/out (as nand_install_ios does).
set -uo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
fail() { echo "error: $*" >&2; exit 1; }
. "$ROOT/tools/ios-ssh.sh"
ios_setup appupdate
ios_check_model
D=/var/root/cascadia
FILES="/kernelcache /ramdisk /devicetree $D/manifest"

if [ "${1:-}" = restore ]; then
    B=${2:?which backup dir (ls /var/root/cascadia/ on iOS)}
    ios "set -e; cd '$B'; for f in $FILES; do cp -p \"\${f##*/}\" \"\$f.new\" && mv \"\$f.new\" \"\$f\"; done; sync; sleep 5; sync; echo restored from $B" \
        </dev/null || fail "restore stopped (above)"
    exit 0
fi

OUT=${OUT:-$ROOT/build/pcless/out}
for f in kernelcache ramdisk devicetree; do [ -s "$OUT/$f" ] || fail "no $OUT/$f -- build it first"; done
B="$D/backup-$(date +%Y%m%d-%H%M%S)"
echo "==> backing up the app's current boot files to $B"
ios "set -e; mkdir -p '$B'; for f in $FILES; do cp -p \"\$f\" '$B/'; done; ls -l '$B'; sync" </dev/null \
    || fail "the backup failed; nothing was changed"
# iOS 8's userland is thin: no basename, md5, wc, maybe no cmp (Cydia's
# diffutils).  cmp if it is there; else the sizes, from ls -l, have to match.
ios "set -e; sz() { set -- \$(ls -l \"\$1\"); echo \$5; }; for f in $FILES; do b='$B/'\${f##*/}; if command -v cmp >/dev/null; then cmp \"\$f\" \"\$b\"; else [ \"\$(sz \"\$f\")\" = \"\$(sz \"\$b\")\" ]; fi; done; echo backup verified" </dev/null \
    || fail "the backup does not match; nothing was changed"
echo "==> installing this tree's boot files"
OUT="$OUT" DECK="${DECK:-$ROOT/build/prebuilt/current/cascadia.deb}" RELEASE= bash "$ROOT/app/install-dev.sh" \
    || fail "install-dev.sh stopped (above).  To go back: bash tools/app-kernel-update.sh restore $B"
echo "==> done.  Start Linux from the app.  Way back: bash tools/app-kernel-update.sh restore $B"
