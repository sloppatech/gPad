# ::gentoopad

Local Gentoo overlay for the GentooPad (iPad mini 1, Apple A5).

- `media-libs/mesa-26.1.8-r100`: Gentoo's mesa-26.1.8-r1 with `VIDEO_CARDS=sgx`,
  Cascadia's PowerVR SGX543MP2 gallium driver (`files/sgx`, refreshed by
  `sync-sgx.sh`), and TLS descriptors kept off (see the ebuild).
- `portage-conf/`: the Portage settings that go with it (`install.sh [ROOT]`):
  the repo, `media-libs/mesa::gentoo` masked, Mesa's USE, the Wayland stack's
  keywords.

Install: copy this directory to `/var/db/repos/gentoopad`, then
`sh /var/db/repos/gentoopad/portage-conf/install.sh`.
