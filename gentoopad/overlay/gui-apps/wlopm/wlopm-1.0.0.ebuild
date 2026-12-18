# Copyright 2026
# Distributed under the terms of the GNU General Public License v2

EAPI=8

inherit toolchain-funcs

DESCRIPTION="Wayland output power management (gentoopad-ui's SCREEN OFF)"
HOMEPAGE="https://sr.ht/~leon_plickat/wlopm/"
SRC_URI="https://git.sr.ht/~leon_plickat/wlopm/archive/v${PV}.tar.gz -> ${P}.tar.gz"
S="${WORKDIR}/${PN}-v${PV}"

LICENSE="GPL-3"
SLOT="0"
KEYWORDS="~arm"

DEPEND="dev-libs/wayland"
RDEPEND="${DEPEND}"
BDEPEND="dev-util/wayland-scanner"

src_prepare() {
	default
	# a newer compiler's new warning must not fail the build
	sed -i 's/-Werror //' Makefile || die
}

src_compile() {
	emake CC="$(tc-getCC)"
}

src_install() {
	# the Makefile installs the completion into a folder it never makes
	dobin wlopm
	doman wlopm.1
	insinto /usr/share/bash-completion/completions
	newins bash-completion wlopm
	dodoc README
}
