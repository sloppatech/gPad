# What Project Cascadia could take from this fork

Each item says how far it was tested, and where it is: a commit on this
branch (`git show <hash>`) or a file. "On the device" means the iPad mini 1
(iPad2,5) running a Gentoo root from NAND. Nothing here was tried on the
iPad 2 (k93) or on any other device.

The fork is based on upstream `c277add` (2026-12-06).

## Fixes to Cascadia's own code

### 1. The NFS export deletes headers from the root it seeds
**Commit `17a63c8`. Tested on the device.**

`tools/linux-nfs-export.sh` seeded the root with `rsync --exclude 'sys/*'`
(and likewise for dev, proc and newroot). An unanchored pattern matches at
any depth, so the sync also deleted `/usr/include/sys/`: 81 of glibc's
headers. The first C compile on the root then failed with
`sys/cdefs.h: No such file or directory`. Alpine's musl root happens to
survive it. The fix anchors the patterns: `'/dev/*'`, `'/sys/*'` and so on.

**Not fixed: `tools/mac-nfs-export.sh` has the same unanchored patterns**
(line 91). The same one-line fix should apply there, but it is untested
because no Mac was available.

### 2. ModemManager kills the cable link on non-Alpine roots
**Commit `1cf28da` (the stage 2 part). Tested on the device.**

ModemManager on the host probes the gadget's ACM port with `AT`. When
nothing on the pad reads `/dev/ttyGS0` (stage 2 runs no ACM console on an
ext4 root), that 1-byte packet sits in dwc2's shared receive FIFO and blocks
everything behind it, ECM traffic included. In `dmesg` this looks exactly
like the known GOUTNAKEFF stall. The way to tell them apart is `GRXSTSR` in
`/sys/kernel/debug/usb/36100000.usb/state`.

The fix has two parts:
- stage 2's `acm_drain` reads the port raw, without echo, and reopens it
  after each enumeration;
- a host udev rule, `ID_MM_DEVICE_IGNORE` for `0525:a4aa` (see BUILD.md §6).

The rule would make a good addition to Cascadia's host setup.

### 3. dwc2: a failed endpoint stop heals the core
**`patches/tree/0012-dwc2-s5l-failed-stop-resets-core.patch` (commit
`1cf28da`). Built, and running on the device since 2026-12-18. The cable
link works with it, but the heal path itself has not been seen to fire.**

When `dwc2_hsotg_ep_stop_xfr` times out (GOUTNAKEFF or EPDisable), the
patch schedules a core re-init instead of carrying on with half-disabled
endpoints. It is gated on `CONFIG_ARCH_APPLE_S5L`. The research notes
compare this with Synopsys's own driver, which never times out these waits:
`docs/research/p105-dwc2-stall.md`.

### 4. WPA2 joins die after 10 s: the firmware supplicant
**Commit `7f47831` and `patches/tree/0013-brcmfmac-hsic-no-fw-supplicant.patch`.
Tested on the device. WPA2 joins work, but with all three parts below in
place at once, so which of them is strictly needed is not isolated.**

Apple's BCM4334 firmware (6.25.65.182) boots with `sup_wpa=1`: its own
supplicant takes the EAPOL frames and almost never completes the handshake.
wpa_supplicant ≥ 2.7 also hands it the PSK, because brcmfmac advertises the
4-way-handshake offload. Alpine's older or differently built wpa_supplicant
may not have run into this.

The three parts:
- `0013`: brcmfmac sets no firmware supplicant on HSIC devices. The flag is
  set when the bus is allocated, because the post-firmware reprobe attaches
  early.
- `no_fw_supplicant` in `initramfs/usr/bin/wifi`.
- In userspace: `gentoopad/pad/usr/local/sbin/wpa_supplicant` (sets
  `sup_wpa=0` through the vendor command) and
  `gentoopad/gentoo/patches/net-wireless/wpa_supplicant/0001-no-psk-handshake-offload.patch`.

The write-up is `docs/research/p105-wifi-wpa2.md`.

### 5. Stage 2 on a root that is not Alpine
**Commit `a8f676a`. Tested on the device.**

Stage 2 assumed Alpine's layout. On Gentoo (glibc, eudev or systemd-udevd)
it needed three changes:
- find udevd at `/lib/systemd/systemd-udevd` too;
- create `/dev/fd` and `/dev/std{in,out,err}` (Portage refuses to run
  without them);
- mount cgroup2.

This helps any distribution's root, not just Gentoo's.

### 6. Docker builds on Fedora (SELinux)
**Commit `57e1bed`. Tested: `./cascadia a5 build` on a Fedora host.**

`./cascadia` runs its build containers with SELinux labelling off, because
otherwise the bind-mounted tree is unreadable inside the container.

### 7. `tools/app-kernel-update.sh`: this tree's kernel into the app
**Commit `a311dd1`. Tested on the device (used twice on 2026-12-18).**

With iOS up, it backs up the app's current `/kernelcache`, `/ramdisk`,
`/devicetree` and manifest to `/var/root/cascadia/backup-<date>`. It checks
the backup, then installs `build/pcless/out` with `app/install-dev.sh`;
`restore DIR` puts a backup back. It is meant for anyone who builds the
kernel themselves and wants the app to boot it.

## Things the fork does that Cascadia might want

### 8. Giving the console's framebuffer to the session
**`gentoopad/ui/session/desktop-wayland`. Tested on the device.**

fbcon stays bound to simplefb under labwc. Anything printed to the console
(for example `p105-keys`' "backlight" lines when the power button blanks
the screen) redrew the text console, login prompt included, over the
session. The script unbinds the vtconsole while the session runs and binds
it again when the session ends, so a crashed session never leaves a dead
screen. Cascadia's labwc desktop probably has the same problem.

### 9. The session started at boot from stage 2
**Commit `6804896`. Tested on the device.**

`setsid /usr/sbin/desktop-wayland on` after udev has settled. It can be
turned off with `/etc/gentoopad/desktop-boot-off`.

### 10. musl glue on a glibc root
**`gentoopad/gentoo/assemble-root.sh`. Tested on the device.**

Cascadia's glue (dropbear, fbkeyboard and so on) is musl-linked. On a glibc
root, the musl loader searches `/lib` first and binds glibc's same-named
libraries, which fails with "unsupported relocation". The fix is to put
musl's libraries in `/opt/cascadia-musl/lib` and name only that directory in
`/etc/ld-musl-armhf.path`; glibc ignores that file. This is useful for any
glibc distribution on Cascadia.

### 11. SGX Mesa as a Gentoo ebuild
**`gentoopad/overlay/media-libs/mesa/`. Tested on the device: labwc runs on
it with the gles2 renderer.**

This is Gentoo's Mesa 26.1.8 with Cascadia's SGX gallium driver
(`VIDEO_CARDS=sgx`), glvnd on, and TLS descriptors off; the ebuild says
why. `sync-sgx.sh` refreshes the driver from Cascadia's `mesa/`.

### 12. A touch shell for small screens
**`gentoopad/ui/`.**

A layer-shell frame with tabs (wlr-foreign-toplevel), its own on-screen
keyboard that is also an input method (input-method-v2 and
virtual-keyboard), and panels for files, processes, Wi-Fi and power. It is
written in C with cairo and pango only, and fits in 512 MB beside labwc.
It needs only standard wlroots protocols, so it could serve other Cascadia
devices.

## Reports, not fixes

- **DPMS rotates instead of blanking.** `wlopm --off` on the p105 under
  labwc re-sets the output, and the picture turns instead of going dark.
  The backlight's `bl_power` works.
- **The `wifi` helper keeps a network it failed to join.**
  `wifi connect SSID WRONGPASS` saves the network all the same and keeps
  trying it in the background, alone. That drops the pad off the network it
  was on. The NET panel works around this: after a failed join it forgets
  the new network and runs `wifi up`. The cleaner fix is in the helper.
  **This is still a known issue:** on the device, a wrong password is not
  reported properly yet, even with the workaround.
