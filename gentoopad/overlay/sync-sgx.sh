#!/bin/sh
# sync-sgx.sh [CASCADIA_MESA_DIR] -- refresh media-libs/mesa/files/sgx from
# Cascadia's driver sources
set -eu
M="${1:-$(dirname "$0")/../cascadia/devices/a5/mesa}"
D="$(dirname "$0")/media-libs/mesa/files/sgx"
rm -rf "$D/files"
cp -r "$M/files" "$D/"
cp "$M/mesa.patch" "$D/"
echo "synced from $M"
