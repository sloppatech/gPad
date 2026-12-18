> **Historical log**, kept as it was written, with personal details replaced.
> Paths and steps here describe an earlier stage of the project; for the
> current build follow [BUILD.md](../../BUILD.md).

# Gentoo on the iPad mini 1 — work log and writeup

**Device:** iPad mini 1 Wi-Fi (iPad2,5 / A1432 / p105ap, Apple A5 S5L892X, 512 MB,
PowerVR SGX543MP2)
**Host:** Fedora 44 x86_64, qemu-user-static with binfmt
**Status: working.** Gentoo glibc/OpenRC root, booted by Cascadia's mainline
Linux 6.12 over the device's own boot chain, root served over NFS, SSH in,
touch + on-screen keyboard up, Portage installing packages.

---

## 1. The idea

Cascadia (github.com/rzxvx/Project-Cascadia) did the near-impossible part:
mainline Linux on the A5, which nobody had ever ported to. It ships with an
Alpine musl root. The goal here: **replace the userspace with Gentoo** and keep
every piece of Cascadia's hardware enablement — the kernel, the boot chain,
and the glue that makes the glass, the touch, the radios and the cable work.

The division of labour that made it work:

| Layer | Owner | What it is |
|---|---|---|
| Kernel + DTB | Cascadia (untouched) | Linux 6.12, all drivers built-in — **no modules exist** |
| Boot chain | Cascadia (untouched) | kDFU from jailbroken iOS → patched iBSS/iBEC → payload |
| Stage 1 `/init` | Cascadia (untouched, lives in the initramfs) | mounts, USB net, chooses the root, `switch_root`s and **refreshes glue onto the root at every boot** |
| Stage 2 `p105-stage2` | Cascadia (copied into the root) | starts dropbear, z2-boot, fbkeyboard, wifi, the console — runs as PID 1 |
| Userspace | **Gentoo** | stage3 armv7a_hardfp (glibc, OpenRC), Portage, whatever we emerge |

## 2. What was built

Everything lived in one project directory (now `gentoopad/` in this fork):

```
plan.md                 OpenCode's original plan (phases A–E); followed and extended
gentoo/
  dl/                   stage3-armv7a_hardfp-openrc-20261209T233046Z.tar.xz (sha512 verified)
  alpine-stage/         Cascadia's prebuilt desktop-root.tar.xz, unpacked — source of the glue
  root/                 the assembled Gentoo root (the seed; rebuilt by the script)
  assemble-root.sh      (re)builds root/: stage3 + Cascadia glue + musl runtime + config
  chroot-enter.sh       sudo; qemu-arm chroot into the live root (bind mounts, teardown)
cascadia/               upstream clone; local changes:
  devices/a5/tools/linux-nfs-export.sh   rsync exclude patterns anchored (see §6)
  devices/a5/cascadia                    SELinux fix for docker builds on Fedora (OpenCode's)
```

### What the Gentoo root contains

- stage3 2026-12-09 (checksums verified against the signed DIGESTS)
- Cascadia glue copied from the Alpine desktop root: `p105-stage2`, `z2-boot`,
  `p105-keys`, `nandctl`, `iosnand`, `p105-nand-root`, `wifi`, `bluetooth`,
  `cascadia-board`, `ios`, `busybox.static`, `asound.conf`, `motd`
- firmware: `P105.mtprops`, `mtcal.bin`, `brcmfmac4334.bin` + nvram, `BCM4334B0.hcd`,
  `sgx543.fw`, the h4isp camera set — derived from the user's own iOS 8.4.1 IPSW
- fbkeyboard + DejaVuSans.ttf so the glass console is typable
- busybox applet symlinks stage 2 expects: `/sbin/getty`, `/bin/login`, `/usr/bin/ntpd`
- Portage `make.conf`: `-march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=hard`
- `/etc/portage/package.accept_keywords`: `*/* ~arm` (the arm stable keyword set
  is thin; testing keywords are the sane default here)

### The musl-on-glibc trick

Cascadia's glue binaries (dropbear, fbkeyboard) are musl-linked; the root is
glibc. The naive copy breaks: the musl loader searches `/lib` first and binds
glibc's same-named libs (libbz2, libpng16 — "unsupported relocation"). Fix:

- all musl libs in `/opt/cascadia-musl/lib/` (loader itself stays in `/lib`,
  it's the ELF interpreter)
- `/etc/ld-musl-armhf.path` contains only that directory — glibc ignores the
  file, so nothing else is affected

Verified by running both binaries under `qemu-arm-static -L` before ever
flashing. Do this for every glue binary you add.

## 3. Booting (the repeatable cycle)

1. NFS export (host, sudo — includes the NFS pointer in the next bundle):
   ```
   SRC=gentoopad/gentoo/root DESKTOP=0 [FORCE_SYNC=1] \
     bash devices/a5/tools/linux-nfs-export.sh on
   ```
   (`DESKTOP=0` is essential: without it the tool seeds its Alpine desktop root
   instead of the Gentoo root.)
2. `./cascadia a5 build` — embeds `build/keep/etc/nfsroot` into the bundle
3. On the iPad: reboot (mini has no restart — it powers off), hold Power, unlock
   into iOS, re-jailbreak, then from the host:
   ```
   ./cascadia a5 flash --kdfu
   ```
4. Stage 1 tries the NFS mount (10 × ~13 s) and hands stage 2 the root it finds.

**Jailbreak re-activation (Carbon, Phoenix's successor):** after every reboot,
install the certificates, then click the exploit button — when it greys out for
a long enough time, that means the exploit is working. Wait it out; don't tap
again.

## 4. The dwc2 stall (the big one)

**Symptom:** mid-boot, NFS reads wedge — the glass says
`nfs server 10.55.0.1 not responding, still trying` forever. On the host the
TCP connection shows the device ACK-ing then going silent (lastrcv climbing,
RTO backing off to 25–50 s, dozens of lost segments).

**Diagnosis,** via the device's serial console during a replug:
```
dwc2_hsotg_ep_stop_xfr: timeout GINTSTS.GOUTNAKEFF
dwc2_hsotg_ep_stop_xfr: timeout DOEPCTL.EPDisable
```
The device's dwc2 USB controller wedges its OUT endpoints in global NAK under
sustained host→device bursts. The gadget re-enumerates on replug but its data
endpoints are dead. A device-kernel bug, not a host or NFS problem.

**The recipe that works:**

1. **Shape the host link** so the device never eats a max-rate burst. The
   gadget netdev is destroyed/recreated on every enumeration, so a NetworkManager
   dispatcher script (not udev — its `RUN+=` never fired on Fedora):
   ```
   /etc/NetworkManager/dispatcher.d/99-cascadia-shape
   #!/bin/bash
   # enp0s20f0u1: your host's name for the gadget link
   [ "$1" = "enp0s20f0u1" ] && [ "$2" = "up" ] || exit 0
   exec /usr/sbin/tc qdisc replace dev "$1" root tbf rate 12mbit burst 64k latency 100ms
   ```
   12 Mbit ≈ 1.5 MB/s; boot paging takes a couple of minutes instead of seconds.
2. **When it wedges anyway:** unplug the cable, count to five, plug back in,
   and **be patient**. The root is hard-mounted (`timeo=50,retrans=1`); the
   device's TCP eventually gives up on the dead connection, reconnects, and the
   boot *resumes mid-stream* — no re-flash needed. Observed recovery time:
   15–30 minutes of kernel backoff. Walking away and coming back is a valid
   strategy.

Higher rates are untested; find the breaking point later and raise the shaper.

## 5. Gotchas catalogued so far

- **No armv7 binhost exists** (Gentoo officially serves amd64/arm64/x86/riscv
  only) — everything compiles in the qemu chroot. It's fast enough.
- **`DESKTOP=0`** on every nfs-export call, or the tool seeds Alpine.
- **The rsync exclude bug** (§6) — fixed in the tree, but remember if you ever
  re-seed with an older copy of the tool.
- **`libz.so.1` was lost** when an early version of `assemble-root.sh` copied
  musl's libz over the stage3 symlink, then the cleanup removed it. Symptom:
  `ImportError: libz.so.1` from python/emerge. Fix: `ln -sfn libz.so.1.4
  /usr/lib/libz.so.1`. The script now restores it defensively.
- **Configure probes that run test binaries fail under qemu** (rhash's gettext
  and OpenSSL checks). Per-package USE disables:
  `echo "app-crypt/rhash -nls -ssl" >> /etc/portage/package.use/rhash.conf`.
  Expect this class again; `~arm` keyword + USE tweaks is the loop.
- **dropbear has no SFTP** — `scp` fails with `sftp-server: No such file or
  directory`. Pipe instead: `ssh root@10.55.0.2 'cat > /path' < file`.
- **No passwordless sudo on the host** — steps needing root are handed to the
  user as explicit commands.
- **ping to 10.55.0.2 fails even when everything is fine** — firewalld's public
  zone drops ICMP. The gadget link is in the `trusted` zone now (see §3's
  export step); don't trust ping as a health check. Use `ss -tn sport = :2049`
  on the host or SSH.

## 6. The rsync exclude bug (found by fastfetch)

`tools/linux-nfs-export.sh` seeded the NFS root with:

```
rsync -a --delete --exclude 'dev/*' --exclude 'proc/*' --exclude 'sys/*' ...
```

rsync exclude patterns without a leading `/` match at **any depth**, so
`sys/*` also deleted `/usr/include/sys/` — 81 files of glibc's headers — and
`/usr/lib/dhcpcd/dev`. Nothing failed until the first real C compile
(`fatal error: sys/cdefs.h: No such file or directory`).

Fixed in the tree: patterns anchored to the root (`'/dev/*' '/proc/*'
'/sys/*' '/newroot'`). The live root was repaired with two rsyncs from the
intact staging tree. **The same unanchored patterns exist in
`mac-nfs-export.sh`** — upstream PR material.

## 7. Where we are

- Gentoo over NFS, booted and stable across several sessions
- neofetch installed (single POSIX script — the instant-gratification path):
  `OS: Gentoo Linux armv7l · Host: Apple iPad mini (iPad2,5) · 33MiB / 468MiB used`
- fastfetch building through the qemu chroot (first real Portage workflow:
  webrsync → `~arm` keywords → USE fixes → compile on the host → binary lands
  in the live root)
- Wi-Fi chip enumerates with firmware; wlan0 down until a network is configured
  (`wifi` helper is in place; needs wpa config + `wifi auto on`)

## 8. Roadmap

1. **Phase D — real Gentoo:** finish fastfetch; OpenRC runlevels (sshd, udev,
   network) so services survive without stage 2 babysitting everything; Wi-Fi
   join; binpkg cache (`FEATURES=buildpkg`) so rebuilds after re-seeds are free
2. **The e-reader — "Scroll":** KOReader on the framebuffer (pure Lua + crengine,
   fits 512 MB comfortably), then Scroll as a KOReader plugin: the pdf→epub
   pipeline gives every figure/table a canonical ID and a JSON manifest;
   KOReader's `readerlink` intercepts in-text references and opens the figure
   in a floating, resizable widget instead of navigating away. The panel is
   IPS, not e-ink — widget redraws are clean.
3. **Phase D stretch — GPU:** Mesa SGX543 cross-built against glibc
   (Cascadia's driver exists but its prebuilt is musl-linked), then labwc
   + waybar + wvkbd; Phosh/LXQt only if memory numbers allow
4. **Phase E — NAND:** downgrade to iOS 8.4.1 (wipes the device), then the
   Gentoo root onto Cascadia's Linux volume beside iOS — untethered, with the
   Cascadia app booting it from the home screen. Keep the NFS root as rescue.

## 9. Honest caveats

- The dwc2 stall is mitigated, not fixed. A proper fix means patching dwc2 in
  Cascadia's kernel tree (the `ep_stop_xfr` timeout path) and building the
  kernel from source (`./cascadia a5 kernel`, ~1 h). Worth doing before Phase E.
- The current boot still depends on the jailbreak each power cycle (Carbon
  dance, §3). The NAND install (Phase E) plus the Cascadia app changes that.
- Gentoo's `/srv/cascadia-root` is the live root: back it up before risky
  emerges (`tar` on the host while the iPad idles).

*Written 2026-12-16, after ~2 h of Gentoo-on-glass.*
