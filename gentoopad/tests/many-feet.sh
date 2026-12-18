#!/bin/sh
# many-feet.sh [N] -- N terminals (default 12), for the tab strip
UI=${UI:-$(cd "$(dirname "$0")/../ui" && pwd)}
for i in $(seq 1 "${1:-12}"); do foot -c "$UI/session/foot/foot.ini" sleep 60 & sleep 0.4; done; wait
