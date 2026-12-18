#!/bin/sh
# install.sh [ROOT] -- the overlay's Portage settings into ROOT/etc/portage
# (the overlay itself goes to ROOT/var/db/repos/gentoopad)
set -eu
R="${1:-}"; D="$(dirname "$0")"
mkdir -p "$R/etc/portage/repos.conf" "$R/etc/portage/package.mask" "$R/etc/portage/package.use" "$R/etc/portage/package.accept_keywords"
cp "$D/repos.conf-gentoopad.conf" "$R/etc/portage/repos.conf/gentoopad.conf"
cp "$D/package.mask-gentoopad" "$R/etc/portage/package.mask/gentoopad"
cp "$D/package.use-gentoopad" "$R/etc/portage/package.use/gentoopad"
cp "$D/package.accept_keywords-gentoopad" "$R/etc/portage/package.accept_keywords/gentoopad"
