> **Historical log**, kept as it was written, with personal details replaced.
> Paths and steps here describe an earlier stage of the project; for the
> current build follow [BUILD.md](../../BUILD.md).

# Gentoo iPad mini (P105) — project description and session handoff

*Written 2026-12-18. The build machine is called "the build host" throughout.*

## 1. The device and the goal

An iPad mini 1 Wi-Fi (iPad2,5 / A1432 / p105ap, Apple A5 S5L8942X, 2x Cortex-A9,
512 MB RAM, PowerVR SGX543MP2, 16 GB NAND) repurposed as a Linux tablet. The
endgame is an untethered Gentoo root on the NAND beside iOS — ultimately stripped
down to an e-reader ("Scroll": KOReader + a pdf→epub figure-reference plugin) —
but the immediate goal was a working X11 desktop (Xorg + openbox + xterm) on the
glass.

## 2. Project startup and the chain of hands

**Phase 0 — jailbreak and baseline (OpenCode, "Big Pickle").** OpenCode did the
groundwork that everything since stands on:

- Reproducible jailbreak of the stock iOS (Phoenix on 9.3.5, later the Carbon
  dance after downgrades) and SSH access over usbmuxd.
- Adopted Project Cascadia (upstream mainline-Linux-on-A5 project) as the hardware
  layer: its patched Linux 6.12 kernel + DTB (all drivers built-in, no modules),
  its kDFU boot chain (jailbroken iOS → patched iBSS/iBEC → payload), and its
  userspace glue (stage-1 init, `p105-stage2`, `p105-keys`, `fbkeyboard`, wifi
  helpers, dropbear key injection).
- Wrote the original plan (phases A–E: baseline NFS boot → armv7a cross env →
  Gentoo-over-NFS → real Gentoo → NAND install) and drove it to a stable
  Gentoo glibc/OpenRC root served over NFS: touch, on-screen keyboard, SSH,
  Portage installing packages. Key inventions from this phase:
  - the **musl-on-glibc trick** — Cascadia's glue binaries are musl-linked, the
    root is glibc; all musl libs live in `/opt/cascadia-musl/lib/` with a
    dedicated `ld-musl-armhf.path`, so the loaders never cross-contaminate;
  - the **rsync exclude-anchor fix** — unanchored `sys/*` excludes in the NFS
    seeding script deleted `/usr/include/sys/` (81 glibc headers), found only at
    the first real compile;
  - the **dwc2 stall mitigation** — the device's dwc2 USB controller wedges its
    OUT endpoints in global NAK under sustained host→device bursts; a
    NetworkManager dispatcher script shapes the gadget link to 12 Mbit/s, and
    hard-mounted NFS recovers on replug after 15–30 min of TCP backoff.
- Full writeup of that era: `GENTOO-ON-IPAD.md` in the repo root.

**Phase 1 — desktop binpkgs (Mistral Vibe, 2026-12-17/18).** Handed over from
OpenCode with the NFS Gentoo root working and the dwc2 stall mitigated-but-not-
fixed. This phase's work, in order:

1. **Native builds on the pad OOM'd.** cc1plus OOM-kills took wifi down twice
   (468 MB RAM + 2 GB swap is not enough for X11 dependency trees). Rootfs
   also moved from NFS to the pad's own NAND ext4 in this window.
2. **Cross-compile rig.** Moved the entire build to the build host (Fedora x86_64,
   12 cores / 62 GB) using the armv7a chroot `/srv/cascadia-root` under
   `qemu-arm-static`. Fixes that made the chroot usable:
   - `/target` symlink inside the chroot → `/` (make.conf uses cross-emerge
     `--sysroot=/target`; in-chroot compiles died on missing stdio.h);
   - `/dev/shm` tmpfs mount (mode 1777) in the build script — python-3.15.3
     died on "Broken sem_open (bug 496328)";
   - `MAKEOPTS="-j4"` in the emerge line, `--jobs=4 --load-average=12` in
     make.conf.
3. **LLVM double-build root cause** (saved ~15 h): the dep graph pulled BOTH
   llvm-22 and llvm-23, because mesa pins LLVM_SLOT=22 while llvm-22's unslotted
   `llvmgold` dependency resolved to llvmgold-23 → the entire second LLVM.
   Fix: chroot `/etc/portage/package.use/llvm` = `llvm-core/llvm
   -binutils-plugin`, make.conf `LLVM_TARGETS="ARM"` (one backend, not ~20).
4. **Result: 60/60 packages built as binpkgs, zero failures.** x11-base/
   xorg-server (3.4 MB gpkg), x11-wm/openbox, x11-terms/xterm + full dep tree.
   195 MB of binpkgs live in `/srv/cascadia-root/var/cache/binpkgs/` on the build host
   and were rsynced (`--partial --append-verify`, surviving many link drops) to
   `/var/cache/binpkgs/` on the pad. Build log: `/tmp/desktop-build.log` on
   the build host (appends across runs).
5. **Pad-side portage fix:** `/dev/fd`, `/dev/stdin/out/err` symlinks were
   missing ("failed to validate a sane /dev", "process substitution doesn't
   work") — symlinked to `/proc/self/fd*`.
6. The install was **deliberately paused** before the emerge ran, pending the
   wifi/dwc2 fixes below. Budget handoff: Vibe session ended ~$8.50 of $10 used;
   the project moved to Claude.

## 3. Current state (Claude, 2026-12-18)

**Wi-Fi: working.** Original fault: two conflicting wpa_supplicant instances
(one in-kernel, one userspace) fought over the chip; every connection was dropped
exactly 10 s in, WPA2 handshake never completed. Userspace workaround in place.

**Wi-Fi patch: fixed, not yet flashed.** The kernel driver still advertised an
offload flag; after firmware load the chip re-enumerates as a new USB device and
the driver attached before the flag was set. The flag is now set where the bus is
created, so both attach paths get it. Patch 0013 regenerated; incremental build
running. **Needs one more `flash --kdfu` when the build finishes.**

**USB cable: working again on Gentoo (this session's headline fix).** Why it
died after moving to the ext4 NAND root:

1. the build host's ModemManager probes every new serial device with `AT` — including the
   pad's gadget serial console (ttyACM0 on the host side).
2. On ext4, Cascadia's stage 2 turns the console off, so nothing on the pad
   reads `/dev/ttyGS0`.
3. The unread `AT\n` byte wedges itself at the front of the receive queue the
   USB controller shares between all endpoints. Every network packet queued
   behind it waits forever — pings 100 % loss, NETDEV WATCHDOG timeouts.
4. On Alpine/NFS a console always read ttyGS0, so this never fired there.
5. Retroactively explains the "stalls": the controller's stop sequence cannot
   finish behind a blocked queue, so the 100 µs `ep_stop_xfr` timeouts fired.

What was tested and verified:

- A reader loop on the pad swallowing ttyGS0 + a software gadget re-plug:
  **0 % ping loss**, SSH over the cable, **64 MiB host→pad at 4.1 MiB/s** with
  no stall and no shaper active on either side (the 12 Mbit workaround is
  obsolete).
- The AT probes kept arriving and were swallowed by the loop.
- The dwc2 kernel patch earned its keep: a stop timed out during the soft
  disconnect, the core reset itself, and the gadget came back with no help.

**Caveat:** the fix took one manual step on the pad, so it does not survive a
reboot or replug yet. Real fixes to land: keep something reading ttyGS0 from
stage 2, and/or disable ModemManager on the host (`systemctl disable --now
ModemManager`) or udev-skip the pad's ACM port so the probe never fires.

## 4. The one remaining desktop step (run on the pad)

```
emerge -k --noreplace x11-base/xorg-server x11-wm/openbox x11-terms/xterm \
  x11-apps/xrandr x11-apps/xinput x11-apps/xauth
rc-update add elogind boot && rc-service elogind start
desktop        # /usr/local/bin/desktop: X + openbox via xinit, log /tmp/desktop.log
```

Portage dep resolution on the pad sits minutes on "Calculating dependencies" —
normal. Verify with `pidof Xorg; pidof openbox`; if Xorg fails, read
`/tmp/desktop.log` (common causes: elogind seat, missing module).

## 5. Access

- Pad: `root@<its Wi-Fi address>` or `root@10.55.0.2` (cable), with the
  key Cascadia installed. Link flaps: `ping -c1 -W2` first, retry 3-4x.
- Boot: `./cascadia a5 flash --kdfu` from jailbroken iOS; re-jailbreak (Carbon)
  after every power cycle until the NAND phase removes the dependency.

## 6. Parked / roadmap

- **USB host mode:** kernel supports it (otg_role sysfs switch, EHCI Lightning
  host, ACM/CH341/FTDI/CP210x/PL2303, mass storage). Unverified whether the
  shipped kernelcache exposes otg_role. USB keyboard/mouse would help X testing.
- **Camera:** `/tmp/snap` V4L2 mmap program; DQBUF hangs — ISP needs subdevice
  setup (media-ctl/v4l-utils not installed). Parked by user.
- **labwc/Wayland phase 2:** Cascadia's apple-sgx KMS driver exists in the
  kernel tree; Mesa SGX543 cross-build for glibc.
- **Phase E — NAND endgame:** untethered boot from the Cascadia app; e-reader
  ("Scroll") strip-down afterwards.

## 8. Lessons that carry forward

- 512 MB devices cannot build X11 stacks; binhost-first cross-compile from a
  chroot is the only sane path (at the time no armv7 binhost was known; Gentoo does publish armv7a_hf binary packages).
- Unslotted package deps (llvmgold) can silently double a dependency tree;
  audit with `equery depgraph` before big emerges.
- A shared-queue USB controller turns any unread byte into a total link stall —
  the host side (ModemManager) can be the culprit for a "device bug".
- Hard-mounted NFS + patience recovers from dwc2 wedges without re-flash.
