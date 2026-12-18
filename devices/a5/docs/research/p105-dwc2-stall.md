# P105 dwc2 stall — why the gadget wedges under host→device bursts

> **2026-12-18, found:** the "dead from the boot on" link on the Gentoo
> (ext4) root was not the burst stall but a wedged receive FIFO.  The
> computer's ModemManager writes `AT` to every new ttyACM; on an ext4 root
> stage 2 had the ACM console off, so nothing read `ttyGS0`, and that
> 1-byte packet for ep4 (GRXSTSR `a0840014`: ep 4, 1 byte, OUT data) sat at
> the head of the RxFIFO all OUT endpoints share.  The ECM packets queued
> behind it (10 requests armed on ep2out, never filled; the computer's
> `NETDEV WATCHDOG: transmit queue 0 timed out`), and a stop then timed out
> on GOUTNAKEFF, since global OUT NAK cannot take effect behind a blocked
> head -- which is also how a FIFO wedge looks exactly like the stall below.
> Opening `ttyGS0` drained it (`AT\n` read) and the link came up: 0 % loss,
> 64 MiB at 4 MiB/s unshaped.  Fixes: stage 2 now drains `ttyGS0` whenever
> the console is off (`acm_drain`); on the computer, a udev rule sets
> `ID_MM_DEVICE_IGNORE` for 0525:a4aa.  Patch 0012 (1 ms waits, a timed-out
> stop resets the core at the next USB reset or after 1 s) healed a wedge by
> itself in testing.

Symptom (GENTOO-ON-IPAD.md §4): under sustained NFS traffic over the ECM
gadget, the dwc2 OUT endpoints die — the serial console shows

```
dwc2_hsotg_ep_stop_xfr: timeout GINTSTS.GOUTNAKEFF
dwc2_hsotg_ep_stop_xfr: timeout DOEPCTL.EPDisable
```

and after that the device re-enumerates on replug but its data endpoints stay
dead until the cable dance recovers it.  Mitigated on the host by shaping the
link to 12 Mbit (`/etc/NetworkManager/dispatcher.d/99-cascadia-shape`); never
fixed.  This file dissects the mainline path (v6.12, what the prebuilt kernel
ships) and proposes the fix.

## What the core is here

From `/sys/kernel/debug/usb/36100000.usb/{params,hw_params}` on the device:

- arch 2 (internal DMA), **descriptor DMA on** (`g_dma=1`, `g_dma_desc=1`):
  every OUT endpoint runs a descriptor ring, `using_dma()` is true.
- g_rx_fifo_size 512 words, dev_nperio_tx_fifo 768, 14 endpoints
  (ep2out is the ECM bulk OUT).
- dr_mode peripheral; iOS only ever drives this core as a device too
  (`AppleSynopsysOTGDevice`, p105-usb-host.md), so there is no Apple
  host-side reference to compare against.

## The code path (drivers/usb/dwc2/gadget.c, v6.12)

`dwc2_hsotg_ep_stop_xfr()` (gadget.c:3917) is called from
`dwc2_hsotg_ep_disable()` (:4273) and `dwc2_hsotg_ep_dequeue()` (:4348) —
i.e. whenever the gadget framework tears down or dequeues a transfer: the
ECM link going down/up on the host, a request storm, an interface bounce.
For an OUT endpoint it does:

1. mask the `GINTSTS_GOUTNAKEFF` interrupt (gadget.c:3951);
2. if `GINTSTS.GOUTNAKEFF` is not already set, write `DCTL.SGOUTNAK`
   (:3953-3954) — *set global OUT NAK*;
3. slave mode only: pop one RX-FIFO entry (skipped here, DDMA);
4. wait for `GINTSTS.GOUTNAKEFF` — **100 µs** (:3973);
5. on timeout, warn and continue anyway: write `DOEPCTL.EPDIS|SNAK`
   (:3993);
6. wait for `DOEPINT.EPDISBLD` — **100 µs** (:3982), warn and continue;
7. clear `EPDISBLD`, then write `DCTL.CGOUTNAK` **unconditionally**
   (:4013).

The waits are `dwc2_hsotg_wait_bit_set(hsotg, reg, mask, 100)` (core.c:920),
whose unit is **µs** (`udelay(1)` loop).  100 µs is *0.8 high-speed
microframes* — less time than one 512-byte bulk transaction needs end to end
under load (8.5 µs wire time each, but the core may drain up to
`dev_token_q_depth = 8` queued tokens first).

## Why it times out, and why it dies instead of recovering

`GOUTNAKEFF` asserts only after the core has finished every transaction
already in flight and is NAKing all OUT endpoints.  Under a host→device
burst the core is mid-reception with a token queue up to 8 deep, so 100 µs
is a coin toss — hence the first warning exactly when NFS paging peaks.

The failure is the *continue anyway* on step 5.  The DWC_otg programming
guide only allows setting `EPDIS` once the endpoint is in NAK state; setting
it on a core still mid-transaction means `EPDISBLD` never asserts (second
timeout), and now:

- `DOEPCTL.EPDIS` is stuck pending in the core;
- `DCTL.CGOUTNAK` (step 7) is written while the disable is pending —
  mixing the two commands is what the databook's global-NAK sequence
  forbids;
- the gadget framework believes the endpoint is stopped, so the next
  `usb_ep_enable()` writes `EPENA` onto a core with unprocessed `EPDIS` —
  from then on the endpoint pair is dead.

A replug does not help: `dwc2_gadget_reset_intr` handles the bus reset but
performs no core soft reset, so the half-disabled endpoint state and the
latched global NAK survive re-enumeration.  Only unbinding/binding dwc2
(a full `dwc2_hsotg_core_init`) clears it.

The latch also explains the "wedged in global NAK" reading: the driver
never clears `GINTSTS.GOUTNAKEFF` itself — the bit goes away only when the
core leaves the NAK-effective state, which in v6.12 happens in
`dwc2_gadget_handle_ep_disabled()` (gadget.c:2848: `DCTL.GOUTNAKSTS` set →
write `CGOUTNAK`).  If the disable that should have fired `EPDISBLD`
timed out, nothing consumes the state.

## Upstream history

- Synopsys, 2016, "[PATCH 25/30] usb: dwc2: gadget: Correct
  dwc2_hsotg_ep_stop_xfr()": fixed the shared/dedicated-fifo handling, the
  missing `EPDISBLD` clear and the wrong NAK clear — all already in v6.12.
  The µs-scale give-up-and-continue survived it.
- The same two warnings are the signature of the long-running Raspberry Pi
  Zero g_ether wedge (raspberrypi/linux #4181, #7188); with no kernel-side
  fix, rpi-usb-gadget PR #31 ships a userspace watchdog that detects the
  lockup and re-binds the UDC.  That is the honest upstream state: the
  stop path cannot be made safe, only avoided or recovered from.

## Fixes, in order of cost

1. **Watchdog (no kernel rebuild; on the Gentoo root but never started -- stage 2 is PID 1, OpenRC does not run; superseded by patch 0012):** `dwc2-watchdog` on the root —
   every 30 s, if `DCTL` (bit 3, `GOUTNAKSTS`) is latched, or `usb0` has
   carrier with a frozen RX counter for 5 minutes, unbind and re-bind dwc2:
   a full core init, which is the only thing that clears the wedge.  The
   device is unreachable over the gadget network when this fires, so the
   watchdog must run on the iPad itself (as this one does), not the host.
2. **Kernel patch, when `./cascadia a5 kernel` is built from source:** in
   `dwc2_hsotg_ep_stop_xfr`, (a) raise the two waits to the millisecond
   range (they are µs; 10 ms is still nothing for a path called once per
   link flap); (b) on `GOUTNAKEFF` timeout, do **not** write `EPDIS` —
   schedule `dwc2_hsotg_core_init_disconnected()` + gadget re-init instead
   (in-kernel version of the watchdog); (c) write `CGOUTNAK` only if
   `SGOUTNAK` was written and `GOUTNAKEFF` was observed (mirror
   `dwc2_gadget_handle_ep_disabled`).
3. **Traffic shaping (existing mitigation):** keep the host at 12 Mbit —
   it prevents the burst that makes step 4 lose the race.

## Open questions for the kernel rebuild

- Does the wedge track DDMA?  Run the same load with `g-dma-desc=0`
  (slave mode): slave has its own stop-path bug (single RX-FIFO pop,
  gadget.c:3958-3973), so it may be worse — worth one run to know.
- Does `usb0` traffic actually resume after a watchdog heal while the
  host keeps the shaped link up?  (Expected: yes, without replug.)
- `USB_CTL` clock-gating bits (p105-usb-host.md, 0x10/0x20/0x40): if the
  arbitrator ever drops the gadget's clock claim mid-burst, register writes
  stall with the same symptoms.  The watchdog heal would mask it; if the
  wedge recurs *immediately* after every heal, suspect the arbitrator
  instead of the stop path.
