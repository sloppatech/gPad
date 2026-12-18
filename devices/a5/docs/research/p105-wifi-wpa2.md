# P105 Wi-Fi — why every WPA2 join died after 10 seconds

Found 2026-12-18 on the Gentoo root (NAND), kernel 6.12 prebuilt
`a5-2026.12.06`, wpa_supplicant 2.12. Same kernel and firmware as the Alpine
image; Alpine's wpa_supplicant 2.11 has the same offload logic, so it is
expected there too.

## Symptom

`wifi up` joined, the link carried a few packets, then lost 70–90 % of them
and "died" until the next `wifi up`. `wlan0` stayed `operstate=dormant`.
`iw event -t` showed the pattern exactly:

```
...025.124  connected to 00:00:5e:00:53:01
...035.128  disconnected (local request) reason: 3   <- +10.004 s
...038.949  connected
...048.952  disconnected (local request) reason: 3   <- +10.003 s
```

No brcmf or ehci errors; signal −45 dBm; memory fine; USB autosuspend off.

## Cause: two supplicants, neither finishing

1. **brcmfmac advertises PSK 4-way-handshake offload**
   (`NL80211_EXT_FEATURE_4WAY_HANDSHAKE_STA_PSK`) whenever the firmware has
   a `sup_wpa` iovar (feature `FWSUP`). Apple's BCM4334 firmware
   6.25.65.182 has one.
2. **wpa_supplicant takes the offload.** It sends the PSK with
   `NL80211_CMD_CONNECT` (`* PSK` in the `-dd` log), ignores EAPOL and waits
   for the driver's "port authorized" (`ASSOC INFO: wait for driver port
   authorized indication`). After 10 s with no authorization it
   deauthenticates (`Authentication with … timed out`, reason 3).
3. **The firmware's own supplicant is on from boot** (`sup_wpa` reads 1 before
   any connect) and swallows the EAPOL frames. It almost never completes the
   handshake: with the offload patched out of wpa_supplicant, there were
   still 0 `RX EAPOL` in 7 joins.

Killing wpa_supplicant with SIGKILL after association (so it sends no
deauth) did not leave a usable link: the firmware had not keyed it.

## Fix

Both halves are needed:

- **`sup_wpa=0`** before each join, through brcmfmac's vendor dcmd (no kernel
  change): `iw dev wlan0 vendor send 0x001018 0x1 FILE` with
  `brcmf_vndr_dcmd_hdr {cmd 263 (SET_VAR), len 12, offset 20, set 1, magic 0}`
  followed by `"sup_wpa\0"` and a little-endian 0. A `GET_VAR` (262, set 0)
  reads it back. Every firmware load (boot, `wifi reset`) sets it to 1 again.
  `initramfs/usr/bin/wifi` now does this in `start()` (`no_fw_supplicant`).
- **wpa_supplicant must not hand the PSK to the firmware**, or brcmfmac turns
  `sup_wpa` back on at connect. GENTOOPAD carries a one-line patch to
  `src/drivers/driver_nl80211_capa.c` that ignores
  `4WAY_HANDSHAKE_STA_PSK` (`gentoo/patches/net-wireless/wpa_supplicant/`).

With both: 8 `RX EAPOL`, `Key negotiation completed`, `operstate=up`, and
0 % loss over 3 + 1 minutes of ping (3–9 ms), across a `wifi down`/`up`.

## The proper kernel fix (next kernel build)

In brcmfmac, for this firmware: don't advertise FWSUP, and set `sup_wpa 0`
on every connect that does not use the firmware supplicant. Either is a
small `0001`-style patch, gated on the HSIC 4334 (`brcmf_usb_is_hsic`). The
userspace workaround stays harmless after that. Until then,
`brcmfmac.feature_disable=` on the kernel command line with the `FWSUP` bit
from `feature.h` (look it up in the v6.12 tree; don't guess) also stops the
offload advertisement, though not the firmware's boot default.

## Datasheet notes (BCM4334, 4334XCT-DS1XX3-RI, 2013-02-27)

The HSIC wake lines are `WL_DEV_WAKE` = `HSIC_HOST_READY` (input, host
awake; also wakes the chip from deep sleep), `HSIC_READY` (output, ready to
CONNECT) and `WL_HOST_WAKE` (output, asks the host to wake). DEVICE_READY
(SoC GPIO 51) is in the DTS but nothing reads it. It was not the cause here.
Revisit it if the link ever dies after long idle periods.
