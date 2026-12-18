#!/bin/sh
# panel-shot.sh PREFIX MODE "TAPS" N -- gentoopad-panel MODE (sys, net, pwr)
# alone on a headless labwc; N screenshots a second apart.
. "$(dirname "$0")/common.sh"
start_labwc
UI_TEST_TAPS="$3" "$UI/gentoopad-panel" "$2" > "$OUT/panel.log" 2>&1 & P=$!
sleep 0.8; shots "$1" "${4:-1}"
kill $P $L 2>/dev/null; true
