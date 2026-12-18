#!/bin/sh
# session-shot.sh PREFIX "FRAME_TAPS" "PANEL_CMD" N ["PANEL_TAPS"]
# The frame (gentoopad-ui) and one program beside it on a headless labwc;
# N screenshots a second apart.  PANEL_CMD is split on spaces: for a
# command with quotes, use a wrapper script (see many-feet.sh).
. "$(dirname "$0")/common.sh"
start_labwc
(cd "$UI" && UI_DEBUG=1 UI_TEST_TAPS="$2" ./gentoopad-ui > "$OUT/ui.log" 2>&1) & G=$!
sleep 0.5
(cd "$UI" && UI_TEST_TAPS="$5" $3 > "$OUT/panel.log" 2>&1) & P=$!
sleep 0.8; shots "$1" "${4:-1}"
kill $P $G $L 2>/dev/null; pkill -P $G 2>/dev/null; pkill -P $P 2>/dev/null; true
