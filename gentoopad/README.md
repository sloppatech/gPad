# GentooPad

Gentoo Linux with a touch-first Wayland shell on the **iPad mini 1**
(iPad2,5 / p105ap, Apple A5, 512 MB RAM, PowerVR SGX543MP2), on top of
[Project Cascadia](https://github.com/rzxvx/Project-Cascadia)'s mainline
Linux 6.12 port.

Cascadia did the hard part: the kernel, the boot chain, and the glue for
the glass, the touch screen, the radios and the cable. This fork keeps all
of that. It replaces the Alpine userspace with Gentoo (glibc), adds its own
shell, and carries a handful of fixes to Cascadia's tree that a non-Alpine
root needed.

| ![NET panel in the frame](docs/screenshots/net.png) | ![PWR panel](docs/screenshots/pwr.png) |
|---|---|
| The frame, with the NET panel open | The PWR panel |

(The screenshots come from `tests/` on a headless compositor, with made-up
networks and battery values.)

## What it is

- **The root:** Gentoo stage3 armv7a_hardfp (glibc, OpenRC) on the iPad's
  own NAND, beside iOS 8.4.1. It starts from the Cascadia app on the home
  screen, with no computer needed.
- **The session:** labwc on Mesa's SGX driver (OpenGL ES 2), with
  `gentoopad-ui` as the frame. It starts by itself at boot.
- **The frame, `gentoopad-ui`** (C, cairo/pango, wlr-layer-shell). It has a
  "dark cockpit" look: colour only for state, and an industrial feel.
  - A rail of six programs: 01 TRM (foot), 02 FS, 03 SYS, 04 NET, 05 KBD,
    06 PWR.
  - A tab strip of open windows: drag or flick to scroll it, hold a tab to
    move it, and each end counts the tabs hidden that way.
  - The clock.
  - Its own on-screen keyboard, which folds away. It has an FN view (F-keys,
    paging, brightness, rotate, screen off). It types through
    input-method-v2 into text fields, and through virtual-keyboard into
    terminals.
- **The panels:**
  - `gentoopad-files` is the file panel.
  - `gentoopad-panel sys|net|pwr`:
    - SYS shows the gauges and the process list, with STOP and KILL.
    - NET handles Wi-Fi: scan, join with a password, forget a network,
      auto-join.
    - PWR shows the battery and brightness, has the screen controls, and
      offers session restart and power off.

  The panels share a small toolkit, `ui/src/panel.c`.
- **Programs:** foot, zsh, htop, micro, mupdf (through Xwayland), grim,
  wlr-randr.

## Layout

| Path | What |
|---|---|
| `../devices/a5/…` | Cascadia's tree, with this fork's commits on top. See [UPSTREAM.md](UPSTREAM.md). |
| `ui/` | The shell: the frame, the panels, the session scripts (`session/desktop-wayland`, labwc config, foot, zsh) |
| `overlay/` | The `::gentoopad` Portage overlay: SGX Mesa as an ebuild, plus wvkbd, wlr-randr, wlopm and micro-bin |
| `gentoo/` | Host-side scripts: assembling the root, the qemu chroot, rootless podman builds, the wpa_supplicant patch |
| `pad/` | Files that live only on the iPad: the Portage config, the world set, the wpa_supplicant wrapper, the keepalives |
| `tests/` | The headless test harness: labwc on pixman, scripted taps, screenshots, fake sysfs and a fake Wi-Fi helper |
| `docs/` | Screenshots, and `history/`: the project's earlier logs, cleaned. The UI's design notes are in `ui/docs/`. |

## Status (2026-12-18)

**Works on the device:**
- It boots from the app into the session.
- Touch and the keyboard work.
- WPA2 Wi-Fi works (needs the fixes in UPSTREAM.md).
- So does the USB cable link.
- Rotating and auto-rotating work.
- Tab scrolling works.
- The file panel works.
- The screen no longer shows the console's login prompt after waking.

**Tested headless only, not yet on the device:**
- Moving tabs (hold, then drag) and the counters on the strip's ends.
- SCREEN OFF in PWR, which now uses the backlight (`bl_power`) instead of
  DPMS.

**Known issues:**
- Joining with a wrong Wi-Fi password is still not reported properly on
  the device. The cause has not been investigated yet.
- The file panel has no copy, move, rename or trash yet.

See [BUILD.md](BUILD.md) to build it, and [UPSTREAM.md](UPSTREAM.md) for
what Cascadia could take from it.

## Licence

GPL-2.0, the same licence as Cascadia's tree (see [../LICENSE](../LICENSE)).
That covers this fork's changes to Cascadia and everything in `gentoopad/`.
The exceptions keep their own licences:
- the font `ui/fonts/Antonio-VF.ttf`, under the SIL Open Font License
  (`ui/fonts/OFL-Antonio.txt`);
- the protocol XML files in `ui/protocol/`, which carry their own licence
  headers;
- the Mesa sources the overlay's ebuild builds, which are under Mesa's
  licences.
