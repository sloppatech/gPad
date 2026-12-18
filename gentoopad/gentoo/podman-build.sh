#!/usr/bin/env bash
#
# podman-build.sh -- build armv7 Gentoo binpkgs for the iPad in a ROOTLESS
# podman container (qemu-arm via binfmt, flag F).  No sudo: root inside the
# container is this user outside.  Replaces the sudo chroot builds.
#
#   gentoo/podman-build.sh --import            # once: image from the NAND root tarball
#   gentoo/podman-build.sh <atom> [<atom>...]   # e.g. net-wireless/wpa_supplicant
#
# Binpkgs land in gentoopad/cross/pkgs/ (PKGDIR), distfiles in gentoopad/cross/distfiles/,
# user patches come read-only from gentoo/patches/ (/etc/portage/patches).
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(dirname "$HERE")"
IMAGE=localhost/gentoopad-build:latest
CROSS="${CROSS:-$TOP/cross}"	# binpkgs and distfiles (git-ignored)
TARBALL="${TARBALL:-$CROSS/binpkgs/gentoo-root.tar}"

if [ "${1:-}" = "--import" ]; then
    podman import --arch arm --variant v7 \
        --change 'CMD ["/bin/bash"]' "$TARBALL" "$IMAGE"
    exit 0
fi
[ $# -ge 1 ] || { sed -n 2,12p "$0"; exit 2; }
podman image exists "$IMAGE" || { echo "no image: run $0 --import first" >&2; exit 1; }

mkdir -p "$CROSS/pkgs" "$CROSS/distfiles"
# Portage's own sandboxes need namespaces a rootless container does not give.
podman run --rm --arch arm --network host \
    -e FEATURES="buildpkg -sandbox -usersandbox -ipc-sandbox -network-sandbox -pid-sandbox -mount-sandbox" \
    -e MAKEOPTS="-j$(nproc)" \
    -v "$HERE/patches:/etc/portage/patches:ro,Z" \
    -v "$CROSS/pkgs:/var/cache/binpkgs:Z" \
    -v "$CROSS/distfiles:/var/cache/distfiles:Z" \
    "$IMAGE" emerge --oneshot --buildpkg "$@"
