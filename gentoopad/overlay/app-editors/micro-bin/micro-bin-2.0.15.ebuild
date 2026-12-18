# Copyright 2026
# Distributed under the terms of the GNU General Public License v2

EAPI=8

DESCRIPTION="Terminal text editor with familiar keys (the upstream static ARM build)"
HOMEPAGE="https://micro-editor.github.io/"
SRC_URI="arm? ( https://github.com/micro-editor/micro/releases/download/v${PV}/micro-${PV}-linux-arm.tar.gz )"
S="${WORKDIR}/micro-${PV}"

LICENSE="MIT BSD Apache-2.0 MPL-2.0"
SLOT="0"
# ::gentoo's app-editors/micro is not keyworded for arm, and building it
# means building Go under emulation: upstream's static binary instead
KEYWORDS="~arm"
RESTRICT="strip"
QA_PREBUILT="usr/bin/micro"

RDEPEND="!app-editors/micro"

src_install() {
	dobin micro
	doman micro.1
	dodoc README.md
}
