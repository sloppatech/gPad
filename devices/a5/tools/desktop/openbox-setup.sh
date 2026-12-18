#!/bin/sh
# tools/desktop/openbox-setup.sh -- the thin openbox desktop onto the iPad's
# Gentoo root (the NAND install, ssh over Wi-Fi).  X software-renders on
# /dev/fb0 (no GPU OpenGL yet: docs/research/p105-mesa.md), touch through
# libinput, the session is openbox -- no panel, no session manager, xterm for
# a terminal.  Needs xorg-server, openbox and xterm on the root first
# (build-desktop-binpkgs.sh on the host chroot, or the same emerge on the
# device).  Running it again changes nothing that is already right.
#
#   SSH="ssh -i ~/.ssh/cascadia -o ServerAliveInterval=5" \
#       sh tools/desktop/openbox-setup.sh
#
#   desktop                 openbox on the glass, in the background
#   desktop off             X and openbox gone, text console back
#
set -eu
D="$(cd "$(dirname "$0")" && pwd)"
DEVICE="${DEVICE:-root@192.0.2.104}"
SSH="ssh -i ${KEY:-$HOME/.ssh/cascadia} -o ConnectTimeout=10 -o ServerAliveInterval=5 $DEVICE"
put() {  # FILE DEST [MODE]
    $SSH "cat > '$2' && chmod ${3:-644} '$2'" < "$1"
}
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

$SSH 'mkdir -p /etc/X11/xorg.conf.d /usr/local/bin /usr/local/libexec'

# X on the framebuffer: the same snippet xfce-setup.sh walked on the iPad.
cat > "$TMP/99-fbdev.conf" <<'END'
Section "Device"
    Identifier "Framebuffer Card"
    Driver     "fbdev"
    Option     "fbdev" "/dev/fb0"
EndSection

Section "Screen"
    Identifier "Framebuffer Screen"
    Device     "Framebuffer Card"
EndSection
END
put "$TMP/99-fbdev.conf" /etc/X11/xorg.conf.d/99-fbdev.conf

# The session xinit runs: a background colour (no wallpaper to rasterise),
# rotation helpers when present, then the window manager -- openbox-session
# runs ~/.config/openbox/autostart too.
cat > "$TMP/openbox-xinitrc" <<'END'
#!/bin/sh
xsetroot -solid "#1d323f"
[ -x /usr/local/bin/autorotate ] && /usr/local/bin/autorotate >/dev/null 2>&1 &
exec openbox-session
END
put "$TMP/openbox-xinitrc" /usr/local/libexec/openbox-xinitrc 755

# desktop-openbox: the session on the glass, in the background, from the
# glass shell or ssh -- the desktop-xfce skeleton, minus the XFCE parts.
# setsid, so the session outlives the ssh connection that started it; when
# it ends the text console is back, and fbkeyboard with it.
cat > "$TMP/desktop-openbox" <<'END'
#!/bin/sh
# Start openbox on the glass, in the background, from the glass shell or ssh.
if pidof Xorg >/dev/null; then echo "X is already running"; exit 1; fi
if pidof labwc >/dev/null; then echo "the Wayland desktop (labwc) is running: log out of it first"; exit 1; fi
# fbkeyboard draws straight onto the framebuffer and would paint over X.
pkill -x fbkeyboard 2>/dev/null
# The session's PATH is whatever started it; ssh's lacks /usr/local/bin.
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export XDG_RUNTIME_DIR=/tmp/xdg-$(id -u)
mkdir -p -m 700 "$XDG_RUNTIME_DIR"
setsid sh -c '
    xinit /usr/local/libexec/openbox-xinitrc -- /usr/bin/Xorg :0 -noreset \
        >/tmp/desktop.log 2>&1 </dev/null
    if [ -s /run/fbkeyboard.args ] && ! pidof fbkeyboard >/dev/null; then
        exec fbkeyboard $(cat /run/fbkeyboard.args) >/tmp/fbkeyboard.log 2>&1 </dev/null
    fi
' </dev/null >/dev/null 2>&1 &
echo "openbox is starting (log: /tmp/desktop.log)"
END
put "$TMP/desktop-openbox" /usr/local/bin/desktop-openbox 755

# The dispatcher this root has instead of desktop.sh's labwc/xfce one.
cat > "$TMP/desktop" <<'END'
#!/bin/sh
# The desktop: openbox on X, software-rendered on /dev/fb0.  Started from the
# glass shell or ssh; runs in the background and survives the connection.
case "${1:-on}" in
    on|openbox) exec /usr/local/bin/desktop-openbox ;;
    off)  pkill -x openbox 2>/dev/null; sleep 1; pkill -x Xorg 2>/dev/null
          echo "the desktop is off; the text console is on the glass" ;;
    restart) "$0" off; sleep 1; "$0" on ;;
    *) echo "usage: desktop [on|off|restart]" >&2; exit 2 ;;
esac
END
put "$TMP/desktop" /usr/local/bin/desktop 755

# A menu that is not empty: an xterm entry needs nothing but xterm.
cat > "$TMP/openbox-menu" <<'END'
<?xml version="1.0" encoding="UTF-8"?>
<openbox_menu xmlns="http://openbox.org/3.4/menu">
  <menu id="root-menu" label="Openbox">
    <item label="Terminal"><action name="Execute"><execute>xterm</execute></action></item>
    <item label="Reload"><action name="Reconfigure"/></item>
    <item label="Restart"><action name="Restart"/></item>
    <separator/>
    <item label="Log Out"><action name="Exit"/></item>
  </menu>
</openbox_menu>
END
$SSH 'mkdir -p /etc/xdg/openbox /root/.config/openbox'
put "$TMP/openbox-menu" /etc/xdg/openbox/menu.xml
put "$TMP/openbox-menu" /root/.config/openbox/menu.xml

# The rotation helpers from install.sh -- used by the xinitrc when present.
# They need xrandr/xinput: emerge x11-apps/xrandr x11-apps/xinput if wanted.
for f in rotate autorotate rotation-lock; do
    [ -f "$D/$f.sh" ] && put "$D/$f.sh" "/usr/local/bin/$f" 755
done

$SSH 'chmod 755 /usr/local/bin/desktop /usr/local/bin/desktop-openbox 2>/dev/null; echo "set up: desktop (openbox on /dev/fb0)"'
