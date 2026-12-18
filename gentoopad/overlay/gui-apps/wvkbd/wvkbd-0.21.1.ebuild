# Copyright 2026 GentooPad
# Distributed under the terms of the GNU General Public License v3

EAPI=8

inherit toolchain-funcs

DESCRIPTION="On-screen keyboard for wlroots compositors (wlr-layer-shell)"
HOMEPAGE="https://github.com/jjsullivan5196/wvkbd"
SRC_URI="https://github.com/jjsullivan5196/wvkbd/archive/refs/tags/v${PV}.tar.gz -> ${P}.tar.gz"

LICENSE="GPL-3 MIT"
SLOT="0"
KEYWORDS="~arm"

RDEPEND="
	dev-libs/wayland
	x11-libs/cairo
	x11-libs/libxkbcommon
	x11-libs/pango
"
DEPEND="${RDEPEND}"
BDEPEND="
	dev-util/wayland-scanner
	virtual/pkgconfig
"

# config.mk sets CFLAGS outright: ours go in with its own
src_prepare() {
	default
	# config.mk assigns CFLAGS outright: append, so ours survive
	sed -i 's/^CFLAGS = /CFLAGS += /' config.mk || die
}

src_compile() {
	# the Makefile appends its own flags (pkg-config's include paths among
	# them) to CFLAGS: give ours through the environment, not the command
	# line, which would replace every "CFLAGS +=" in it
	CFLAGS="${CFLAGS}" LDFLAGS="${LDFLAGS}" \
		emake CC="$(tc-getCC)" PKG_CONFIG="$(tc-getPKG_CONFIG)" LAYOUT=mobintl wvkbd-mobintl
}

src_install() {
	dobin wvkbd-mobintl
	dodoc README.md CHANGELOG.md
}
