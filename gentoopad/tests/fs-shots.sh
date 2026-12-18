#!/bin/sh
# fs-shots.sh PREFIX -- five screenshots of gentoopad-files in a made-up home
# (30 notes, two folders): scroll, the crumb, a folder, back.  Compare two
# builds with pixdiff.py (e.g. before and after a refactor).
. "$(dirname "$0")/common.sh"
H=$OUT/fshome; rm -rf "$H"; mkdir -p "$H/docs" "$H/src"
for i in $(seq -w 1 30); do echo "note $i" > "$H/note-$i.txt"; done
touch -d 2026-01-01 "$H"/* "$H"
start_labwc
HOME=$H UI_TEST_TAPS="400,500/-600 100,30 300,150 300,100" "$UI/gentoopad-files" > "$OUT/files.log" 2>&1 & F=$!
sleep 0.8; shots "$1" 5
kill $F $L 2>/dev/null; true
