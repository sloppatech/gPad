# common.sh -- sourced by the shot scripts: a headless labwc (pixman,
# 1280x720) with the frame's config, the fakes on PATH and UI_ROOT.
#   UI   the built ui/ tree (default: ../ui beside this directory)
#   OUT  where logs and the runtime dir go (default: a mktemp directory)
T=$(cd "$(dirname "$0")" && pwd)
UI=${UI:-$(cd "$T/../ui" && pwd)}
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT/xdg" && chmod 700 "$OUT/xdg"
export TEST_OUT=$OUT XDG_RUNTIME_DIR=$OUT/xdg TZ=UTC UI_ROOT=$T/fakesys PATH=$T/fakebin:$UI:$PATH
start_labwc() {
    WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_LIBINPUT_NO_DEVICES=1 \
        labwc -C "$T/zcfg" > "$OUT/labwc.log" 2>&1 & L=$!
    sleep 2
    export WAYLAND_DISPLAY=$(ls "$XDG_RUNTIME_DIR" | grep -m1 '^wayland-[0-9]*$')
}
shots() {	# shots PREFIX N: N screenshots a second apart
    i=1; while [ $i -le "${2:-1}" ]; do grim "$1-$i.png"; sleep 1; i=$((i + 1)); done
}
