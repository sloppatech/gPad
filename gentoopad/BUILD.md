# Building GentooPad

This is the path the working pad was built along, in order. Two steps were
done by hand and have no script yet: putting the root on the NAND and
creating the build image. They are marked **manual**. Commands run from the
repository's top directory unless they `cd` first. File names in the text
are relative to `gentoopad/`, except those under `devices/a5/` (Cascadia's
tree).

## 0. What you need

- **An iPad mini 1 Wi-Fi (iPad2,5)** on iOS 8.4.1 with Cascadia installed:
  jailbroken, the Linux volume on the NAND, the Cascadia app. Follow
  Cascadia's own [quickstart](../devices/a5/docs/QUICKSTART.md) first, and
  get its Alpine desktop working. Everything below builds on that.
- **Your own iOS 8.4.1 IPSW** for the iPad2,5. Cascadia derives the
  firmware from it: the Wi-Fi, the GPU microkernel, the touch screen
  calibration. That firmware is Apple's and Broadcom's, so none of it is in
  this repository.
- **A Linux x86_64 host** with:
  - docker (for `./cascadia a5 build`);
  - podman;
  - qemu-user-static with binfmt registered for arm (the `F` flag), for the
    armv7 Gentoo builds;
  - python3;
  - libimobiledevice (`iproxy`, `ideviceinfo`), to install boot files
    over iOS.
- **Disk and time:** about 15 GB of disk. The first Mesa and labwc build
  takes hours under emulation.

The addresses used below are Cascadia's defaults. Over the cable the pad is
`10.55.0.2`. On Wi-Fi it has whatever address your network gives it; this
guide writes it as `192.0.2.104`.

## 1. The kernel and the boot image (this fork's Cascadia tree)

The fork's kernel carries two more patches than upstream does:
`patches/tree/0012` (dwc2) and `0013` (brcmfmac). Its stage 2 starts the
GentooPad session at boot.

```
cd devices/a5
./cascadia a5 build                       # kernel, initramfs, staging bundle
cp -a build/pcless/out build/pcless/out.old            # keep the last set
python3 scripts/make-pcless.py --board p105 \
    --ipsw /path/to/iPad2,5_8.4.1_12H321_Restore.ipsw \
    --bundle output/staging-bundle.bin \
    --devicetree build/pcless/out/devicetree --out build/pcless/new
python3 tests/test-pcless.py              # optional check
rm -rf build/pcless/out && mv build/pcless/new build/pcless/out
```

This is the command that built the image on the working pad. It reuses
the device tree from an earlier `build/pcless/out`, the one Cascadia's NAND
install made. Without one, use `--devicetree build/firmware/DeviceTree.dec`,
the form `tools/nand-volume/install-steps.sh` uses.

Install the boot files: boot the iPad into iOS, unlock it, and plug it in.

```
bash tools/app-kernel-update.sh
```

This first backs up the app's current `/kernelcache`, `/ramdisk`,
`/devicetree` and manifest on iOS. It checks the backup, and only then
installs. To go back:
`bash tools/app-kernel-update.sh restore /var/root/cascadia/backup-<date>`.

## 2. The Gentoo root

Download the stage3 `stage3-armv7a_hardfp-openrc-*.tar.xz` from Gentoo and
verify it. Unpack Cascadia's prebuilt `desktop-root.tar.xz` into
`gentoo/alpine-stage`. Then `gentoo/assemble-root.sh` builds the root in
`gentoo/root`. Read its header for exactly where it expects the stage3;
the stage3 and both root directories are git-ignored. It takes:

- the stage3;
- Cascadia's glue, from the prebuilt Alpine `desktop-root.tar.xz`
  (`p105-stage2`, `z2-boot`, `p105-keys`, the `wifi` helper, busybox.static,
  dropbear, fbkeyboard);
- the firmware derived from your IPSW (Cascadia's `build/firmware`);
- Portage settings, which it writes itself. `pad/etc/portage/` is what the
  pad runs now.

Read the script's header for the paths it expects. Its main trick is
**musl beside glibc**. Cascadia's glue binaries are musl-linked, so their
libraries live in `/opt/cascadia-musl/lib`, and `/etc/ld-musl-armhf.path`
names only that directory. Without this, musl's loader binds glibc's
same-named libraries and fails.

For a first boot over the cable, Cascadia's NFS root works:
`SRC=gentoopad/gentoo/root DESKTOP=0 bash devices/a5/tools/linux-nfs-export.sh on`.
Set `DESKTOP=0`, or the tool seeds its Alpine root instead. On sustained
NFS traffic the cable link can wedge, so shape it on the host (about
12 Mbit/s with `tc tbf`); see `docs/research/p105-dwc2-stall.md`.

**Manual: onto the NAND.** The working pad's root was moved onto
Cascadia's Linux volume (`/dev/ftl0p2`, ext4) with Cascadia's NAND install
path. That path takes a root tarball (`build/desktop-root.tar`), and the
Gentoo root was given in place of Alpine's. Back up whatever is on the
volume first.

## 3. The build image (rootless, no sudo)

Everything for the pad is compiled on the host under qemu-arm, as Gentoo
binary packages.

**Manual: the image.** Make a tarball of your Gentoo root (on the pad, or
the assembled root) and import it:

```
TARBALL=/path/to/gentoo-root.tar gentoopad/gentoo/podman-build.sh --import
gentoopad/gentoo/podman-build.sh <atom>...          # e.g. net-wireless/wpa_supplicant
```

Binary packages land in `cross/pkgs/` and distfiles in `cross/distfiles/`.
Both are git-ignored, and `CROSS=` moves them. The patches in
`gentoo/patches/` are mounted as `/etc/portage/patches`.
`podman-build.sh` runs a throwaway container that only does `emerge`
against `::gentoo`. That is enough for wpa_supplicant.

Make sure the image's `/etc/portage/make.conf` is `pad/etc/portage/make.conf`
(plain native flags). An image made from a cross-built root may carry
`--sysroot=/target` and `PKG_CONFIG_*` paths under `/target`. Packages built
that way have `/target` baked in, and only run on the pad with a
`/target -> /` symlink there.

**What built the Wayland stack and the shell:** a long-lived container
from the same image. Everything in §4 and §7 was built there. Give the
`-v` paths as absolute paths:

```
podman run -d --name gentoopad-build --arch arm --network host \
    --security-opt label=disable \
    -v $PWD/gentoopad/cross/pkgs:/var/cache/binpkgs \
    -v $PWD/gentoopad/cross/distfiles:/var/cache/distfiles \
    -v $PWD/devices/a5:/cascadia \
    localhost/gentoopad-build sleep infinity
podman exec -it gentoopad-build bash
```

- The container also had a Gentoo repository mounted at
  `/var/db/repos/gentoo`; `emerge --sync` inside it works as well.
- Inside it, `/etc/portage/make.conf` was replaced by
  `pad/etc/portage/make.conf`, and the overlay was copied in and set up as
  in §4.
- emerge ran with `FEATURES="buildpkg -sandbox -usersandbox -ipc-sandbox
  -network-sandbox -pid-sandbox -mount-sandbox"`. A rootless container
  lacks the namespaces Portage's sandboxes need.
- `label=disable` was needed on Fedora, where SELinux blocked the mounted
  repository.

The older route, a sudo qemu chroot (`gentoo/chroot-enter.sh`,
`gentoo/build-*.sh`), works too. Those scripts use Cascadia's
`/srv/cascadia-root`.

## 4. Portage settings, the overlay, the packages

1. Install the overlay and its settings in the build container (§3) and on
   the pad:

   ```
   cp -r gentoopad/overlay <root>/var/db/repos/gentoopad
   sh <root>/var/db/repos/gentoopad/portage-conf/install.sh <root>
   ```

   - `media-libs/mesa::gentoopad` is Gentoo's Mesa with Cascadia's SGX
     gallium driver (`VIDEO_CARDS=sgx`, glvnd on). `overlay/sync-sgx.sh`
     refreshes the driver from Cascadia's `mesa/` tree.
   - `media-libs/mesa::gentoo` is masked.
   - `pad/etc/portage/` has the rest of the pad's settings: `*/* ~arm`, the
     foot, fcft and tllist keywords, `seatd server`, and a USE fix for
     rhash under qemu.
2. Build the world set (`pad/var/lib/portage/world`) as binary packages:

   Run this inside the build container (§3):

   ```
   emerge --buildpkg --noreplace $(cat world)
   ```

   Then copy the binary packages to the pad and run `emerge --usepkgonly`
   there.
   Compiling on the pad itself runs out of memory: 512 MB is not enough for
   C++.
3. Gentoo also publishes official armv7a_hf binary packages
   (`binrepos.conf`), which helps with the parts that need no patches.

## 5. Wi-Fi (WPA2)

Apple's BCM4334 firmware has its own supplicant turned on (`sup_wpa=1`). It
takes the WPA2 handshake and never completes it, so every join dies after
10 s. The pad runs all three of the fixes below. Nobody has tested which of
them is enough on its own: the first two were the fix when the problem was
found, and the kernel patch came after.

- `pad/usr/local/sbin/wpa_supplicant`: a wrapper, first in stage 2's PATH.
  It sets `sup_wpa=0` through brcmfmac's vendor command before each start.
- `gentoo/patches/net-wireless/wpa_supplicant/0001-no-psk-handshake-offload.patch`:
  wpa_supplicant must not hand the PSK to the firmware. Build it with
  `gentoo/podman-build.sh net-wireless/wpa_supplicant`.
- The kernel patch `0013` (brcmfmac: no firmware supplicant on HSIC) and
  `no_fw_supplicant` in Cascadia's `wifi` helper.

Networks are joined with `wifi connect SSID PASSWORD` and auto-joined at
boot with `wifi auto on`.

`pad/usr/local/bin/wifi-keepalive` pings the gateway and rejoins when the
access point has dropped the pad. Start it from labwc's autostart or
`/etc/local.d`.

## 6. The cable link

If Linux on the host runs ModemManager, it sends `AT` to the pad's serial
gadget. On a Gentoo root that byte used to block the shared USB receive
FIFO, and the network over the cable died with it. Two fixes:
- stage 2 now drains `ttyGS0` (in this fork);
- a host udev rule keeps ModemManager away:

  ```
  # /etc/udev/rules.d/38-cascadia-no-modemmanager.rules
  ATTRS{idVendor}=="0525", ATTRS{idProduct}=="a4aa", ENV{ID_MM_DEVICE_IGNORE}="1"
  ```

`pad/usr/local/bin/dwc2-watchdog` re-binds dwc2 if the link wedges anyway.
It is a fallback, and kernel patch `0012` makes it mostly unnecessary.

## 7. The shell (`ui/`)

It needs cairo, pango, fontconfig, wayland-client, wayland-protocols,
xkbcommon and wayland-scanner. On the host:

```
cd gentoopad/ui && make            # preview, gentoopad-ui, gentoopad-files, gentoopad-panel
./preview                          # the frame's look, drawn to a PNG, no compositor needed
dev/nested                         # the whole session in a window (labwc nested)
```

For the pad, build inside the arm build container (§3), which has the
libraries, then copy the result over:

```
make gentoopad-ui gentoopad-files gentoopad-panel
make install DESTDIR=/tmp/uidest
tar -C /tmp/uidest -czf ui.tar.gz .
ssh root@10.55.0.2 'tar -xzf - -C / --no-same-owner; desktop-wayland restart' < ui.tar.gz
```

The pad has no sftp: dropbear only. Pipe files through `ssh 'cat > file'`.

`make install` puts:
- the programs and `desktop-wayland` in `/usr/bin`;
- labwc's config in `/etc/xdg/gentoopad-labwc/`;
- foot's in `/etc/xdg/foot/foot.ini`;
- the font, the emblem and `zshrc` in `/usr/share/gentoopad-ui/`.

Gentoo's merged-usr layout makes `/usr/sbin` the same directory as
`/usr/bin`, which is where stage 2 looks for the session script.

The session script is `desktop-wayland` (`on|off|restart|console-on`). With this fork's stage 2 it starts at boot;
create `/etc/gentoopad/desktop-boot-off` to stop that. While the session
runs, the kernel's text console is unbound from the framebuffer, and it is
bound again when the session ends.

Root's shell is zsh: copy `/usr/share/gentoopad-ui/zshrc` to
`/root/.zshrc` by hand. `rotate`, `rotation-lock` and
`autorotate` are Cascadia's (`devices/a5/tools/desktop/*.sh`), installed
as `/usr/local/bin/<name>`.

## 8. Tests (no iPad needed)

`tests/` runs the shell on a headless labwc (pixman, 1280x720), with taps
scripted through `UI_TEST_TAPS`. It needs labwc, grim, foot and
python3-cairo on the host.

```
cd gentoopad/ui && make
cd ../tests
OUT=/tmp/gp ./panel-shot.sh /tmp/gp/pwr pwr "" 2
OUT=/tmp/gp ./session-shot.sh /tmp/gp/s "" "./gentoopad-panel net" 4
OUT=/tmp/gp ./fs-shots.sh /tmp/gp/fs                # then pixdiff.py a.png b.png
```

The tap syntax is documented next to the code that reads `UI_TEST_TAPS` in
`ui/src/main.c` and `ui/src/panel.c`:
- `x,y` is a tap;
- `x,y/dy` is a scroll;
- `x,yh` is a held tap;
- `x,y>dx` is a drag;
- `x,yp` presses and `x,ym` moves there and lifts.

The fakes:
- `fakesys/` is a battery and a backlight, through `UI_ROOT`;
- `fakebin/` stands in for `wifi`, `iw` and `ip`. The fake `wifi` rejects
  the password `wrongpas` the way the real helper reports a wrong password.

## Gotchas

- **`/dev/fd` after boot.** Without this fork's stage 2, `/dev/fd` and
  `/dev/std*` are missing, and Portage refuses to run.
- **Power.** The iPad mini cannot restart. Power off is `kill -USR2 1`
  (stage 2 is PID 1). On the charging cable, it then starts iOS again.
- **Glue is refreshed at boot.** Stage 1 copies the boot's glue (stage 2,
  the `wifi` helper, firmware) onto the root at every boot. Changes that
  must survive go in `/usr/local/sbin` or `/usr/local/bin`, which come
  first in stage 2's PATH.
- **Configure probes under qemu.** Some configure scripts run test
  binaries, and those fail under qemu. Turn the probes' features off per
  package, as `pad/etc/portage/package.use/rhash.conf` does.
- **DPMS.** `wlopm --off` does not blank this display: the output is
  re-set and the picture turns. Use the backlight's `bl_power`, as the
  power button does.
