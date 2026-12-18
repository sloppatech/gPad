# 02 FS — the file panel (design, not yet built)

mc is the stand-in. This replaces it. The rule is the frame's: one look,
touch-sized, colour only for state, nothing that is not needed.

## What it is
- **A window, not part of the frame.** `gentoopad-files`, an xdg-shell
  toplevel with app_id `gentoopad-files`. So it is a channel like any
  other: it gets a tab (label **FS**), the × closes it, labwc maximises
  it, and several can be open. The frame needs only the label mapping.
- **The frame's drawing code.** It links `draw.c` (theme, colours,
  `ui_text`, the plate shapes) so it cannot drift from the frame's look.
  The shm buffer code moves out of `main.c` into a shared `wl.c`.

## Screen
- **Path bar** (64 px): the path as plates, each a tap target
  (`HOME › docs › manuals`). The first plate is the root picker (see decision 3).
- **List**, rows 64 px (Parhi: ≥ 9.6 mm):
  - a type tick at the left edge, as on the rail:
    folder accent, text, PDF, image, executable, other — each its own
    fixed hue; the name in TEXT; size and date in DIM at the right.
  - folders first, then by name. Hidden files off (a toggle in the path
    bar's overflow).
  - drawn only for the visible rows (folders with thousands of entries).
- **Status line** at the bottom when there is something to say: an error
  in ALARM, the paste buffer (below). Otherwise nothing.

## Touch
- **Tap** (lift-off, same row): a folder opens; a file opens with its
  handler.
- **Drag** scrolls; past ~10 px of movement it is a scroll, not a tap.
  Fling with deceleration, cheap enough for the A5 (measure).
- **Long press** (400 ms, as foot): selection mode. Taps then toggle rows;
  an action bar replaces the status line: COPY · MOVE · RENAME · DELETE ·
  DONE.
- **Copy / move** puts the selection in a paste buffer shown in the status
  line: `2 ITEMS · PASTE HERE · CANCEL`. Navigate, then PASTE HERE.
- **Delete** moves to the freedesktop trash (`~/.local/share/Trash`), so it
  can be undone. Emptying the trash is the only destructive act: the
  hazard stripe, and a second tap to confirm.
- **Rename / new folder**: an inline field on the row; it enables
  text-input-v3 and the keyboard comes up full.

## Opening files
A small table, `/etc/gentoopad/open.conf` (user override in
`~/.config/gentoopad/open.conf`), by extension, then MIME via `file -b`:
- pdf → mupdf (later the KOReader-based reader)
- text, conf, source → `foot -e ${EDITOR:-nano}`
- images → an image viewer (to choose; needs a Wayland one: imv)
- executables and the rest → `foot -e less`, never run them on a tap

## Decisions (2026-12-18)
1. **Text entry the proper way: text-input-v3 + input-method-v2.** The
   panel (and later every app) asks for text input; the frame's keyboard
   becomes an input method and comes up full when a field has focus, not
   by guessing from the app_id. labwc 0.9.6 has both protocols. This also
   replaces the terminal heuristic wherever apps support text-input.
2. **No thumbnails in v1**, but keep room for them: the row's left area
   and an async loader in the design, so they slot in later.
3. **Roots: a work device.** The root picker offers **WORKSPACE**
   (`$HOME`, the default and where the panel opens), **TRASH**, and media
   only when something is mounted. `/` is there as **SYSTEM**, dimmed,
   last. To revisit once real use shows what is missing.

## Order of work
Done (2026-12-18): 2 and 3 -- `src/files.c`, the list, the path bar, taps,
drag and fling, the root picker, open.conf, the frame's FS label.  Step 1
(a shared `wl.c`) was skipped for now: the panel's Wayland code is its own
(xdg-shell, not layer-shell); worth merging once the input-method work
shows what is truly shared.  The root plate: from inside the root it goes
to the root; on the root itself it opens the picker.

1. `wl.c` out of `main.c` (shm buffers, registry, seat, touch, pointer).
2. `gentoopad-files`: xdg toplevel, list, path bar, tap, scroll.
3. Opening via open.conf; frame label FS; `UI_CMD_FILES` default.
4. Selection, paste buffer, trash.
5. The keyboard as input-method-v2; rename and new folder over text-input-v3.
6. Test with `dev/nested`, then on the pad: press latency, fling cost.
