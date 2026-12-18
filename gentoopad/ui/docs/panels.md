# 03 SYS · 04 NET · 06 PWR — the system panels (design, not yet built)

Today these three buttons open terminal programs (htop, a Wi-Fi menu, a
power menu).  They become panels in the frame's own look, built like the
file panel, so all four (FS, SYS, NET, PWR) are one family.

## Shared ground
- **One toolkit, four panels.** The file panel's window, list, scrolling
  and touch code moves into `panel.c`; `gentoopad-files` and a new
  `gentoopad-panel sys|net|pwr` both use it.  Same rows (64 px), same
  plates, same tick colours, same lift-off taps and fling.
- **Each is a window with a tab** (SYS, NET, PWR), so the frame needs
  nothing new to show, switch or close them.
- **The rail goes to a panel, it does not stack them.** Tapping SYS when a
  SYS panel is open switches to it instead of opening a second.  TRM and FS
  keep opening a new one each tap (several terminals and folders are
  normal); a long press on any button always opens a new one.
- **Colour only for state**, as everywhere: amber needs attention, red is
  an alarm, the hazard stripe only on what destroys or switches off.
- **Text entry** (the Wi-Fi password) needs the keyboard as an input
  method: input-method-v2 in the frame, text-input-v3 in the panel. That
  work moves forward from the file panel's part 2 into this one.

## 03 SYS — the machine
- **Gauges** across the top, each a plate with a bar:
  CPU (load over 1/5/15 min against the one core), MEMORY (used of 512 MB,
  amber above 80 %, red above 90 %), STORAGE (the root's used and free),
  TEMPERATURE (the SoC's thermal zone), and UPTIME as plain text.
- **Processes** below, a row each: name, CPU %, memory; the busiest first,
  refreshed every 2 s (paused while a finger is on the list).
- **Tap a process**: an action bar for it: STOP (SIGTERM) ·
  KILL (hazard, a second tap to confirm) · CANCEL.
- **HTOP** plate in the corner: the full picture in a terminal, as now.

## 04 NET — the network
- **Status plate**: the network's name, signal bars, the address, or
  OFFLINE in red.  Beside it: SCAN · DISCONNECT (or CONNECT for the
  remembered ones) · AUTO-JOIN on/off.
- **Networks in range**, a row each: signal bars as the tick, the name, a
  lock if secured, REMEMBERED if it is.  Strongest first.
- **Tap a network**: open or remembered, it joins; secured and new, a
  password field opens on the row and the keyboard comes up.  Progress
  (JOINING… · ADDRESS…) in the status line, failure in red with the reason.
- **Long press a remembered network**: FORGET.
- Everything goes through the `wifi` helper (scan, connect, forget, auto),
  so the panel and the shell never disagree.

## 06 PWR — power and the screen
- **Battery**: a large gauge (%), CHARGING / ON BATTERY, the time to full
  or to empty (from the charge and the current), voltage, temperature, and
  the battery's health (its full charge against its design, and cycles).
- **Brightness**: a full-width slider, 64 px high, drag or tap.
- **Screen**: SCREEN OFF · ROTATE · ROTATION LOCK (the pad's existing
  autorotate and rotation-lock tools).
- **Session**: RESTART SESSION (the frame and the windows; asks first).
- **POWER OFF**, last, apart, with the hazard stripe; a second tap within
  3 s confirms.  It says how to start again: the iPad mini 1 cannot
  restart itself, so it is the power button and the Cascadia app.

## The rail and the tabs scroll
- **Tabs**: as many windows as are open; when they do not fit, the tab
  strip drags sideways with a fling, the active tab scrolled into view.
  The six-tab limit goes.
- **The rail**: when there are more entries than fit (your own programs
  will come), it drags up and down the same way.  While everything fits,
  a drag does nothing.

## Order of work
1. `panel.c` out of `files.c`; the files panel on it, unchanged. **Done.**
2. PWR (no text entry needed), then SYS. **Done.**
3. Input method (the frame's keyboard) and text input; then NET. **Done.**
4. Rail: go to an open panel; long press opens a new one. **Done.**
5. Scrolling tabs and rail. **Tabs done** (drag, fling, the active tab
   kept in view, faded ends while there is more).  The rail has nothing
   to scroll yet -- its six buttons always fit -- so its drag comes with
   the first entry that does not.

As built, against the plan: SYS has no temperature (the iPad's only
thermal zone is the battery's: PWR shows it); PWR's rotation lock became
AUTO-ROTATE on/off (autorotate does not run in the session by itself).
