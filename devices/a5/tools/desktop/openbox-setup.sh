#!/bin/sh
# tools/desktop/openbox-setup.sh -- the thin openbox desktop onto the iPad's
# Gentoo root (the NAND install, ssh over Wi-Fi).  X software-renders on
# the KMS device, modesetting (no GPU OpenGL yet: docs/research/p105-mesa.md), touch through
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

# X on Cascadia's KMS driver (apple-sgx, /dev/dri/card0) through the
# modesetting driver built into xorg-server -- the path Cascadia's own X takes,
# and the one GPU acceleration comes to once their Mesa driver is on this
# root.  Until then AccelMethod none: glamor would draw through Mesa's CPU
# renderer, slower than plain software.  The fbdev snippet from before goes.
cat > "$TMP/20-modesetting.conf" <<'END'
Section "Device"
    Identifier "apple-sgx"
    Driver     "modesetting"
    Option     "kmsdev" "/dev/dri/card0"
    Option     "AccelMethod" "none"
EndSection
END
put "$TMP/20-modesetting.conf" /etc/X11/xorg.conf.d/20-modesetting.conf
# The GPU, when Cascadia's SGX Mesa is on the root (mesa/build.sh built for
# Gentoo's glibc into /usr/local/lib/sgx-mesa): it becomes the system's GL --
# env.d puts its lib ahead of Gentoo's Mesa (glibc's RUNPATH does not reach a
# library's own dependencies, so no wrapper does it), the driver goes where
# AIGLX looks, and X draws through glamor.  Undo: rm /etc/env.d/05sgx-mesa,
# env-update, and AccelMethod back to none.
$SSH 'if [ -e /usr/local/lib/sgx-mesa/lib/dri/apple_sgx_dri.so ]; then
    printf "# Cascadia SGX Mesa ahead of Gentoo'"'"'s (openbox-setup.sh)\nLDPATH=\"/usr/local/lib/sgx-mesa/lib\"\n" > /etc/env.d/05sgx-mesa
    env-update >/dev/null 2>&1; ldconfig 2>/dev/null
    mkdir -p /usr/lib/dri
    ln -sf /usr/local/lib/sgx-mesa/lib/dri/apple_sgx_dri.so /usr/lib/dri/apple_sgx_dri.so
    sed -i "s/\"AccelMethod\" \"none\"/\"AccelMethod\" \"glamor\"/" /etc/X11/xorg.conf.d/20-modesetting.conf
    echo "the GPU: SGX Mesa, glamor"
else
    echo "the GPU: no SGX Mesa on this root, X draws on the CPU"
fi'
$SSH 'rm -f /etc/X11/xorg.conf.d/99-fbdev.conf'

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
# The system bus and elogind: stage 2 is PID 1 here and OpenRC does not run,
# so nothing else starts them.  X's systemd-logind code and anything using
# the session (polkit, a non-root X later) need both.
if command -v dbus-daemon >/dev/null && ! pidof dbus-daemon >/dev/null; then
    mkdir -p /run/dbus && dbus-uuidgen --ensure && dbus-daemon --system
fi
# elogind needs cgroup2 (stage 2 mounts it since 2026-12-18; older images not)
grep -q " /sys/fs/cgroup " /proc/mounts || mount -t cgroup2 -o nsdelegate cgroup2 /sys/fs/cgroup 2>/dev/null
for e in /lib/elogind/elogind /usr/lib/elogind/elogind; do
    if [ -x "$e" ]; then pidof elogind >/dev/null || "$e" --daemon; break; fi
done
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

# The menu: the on-screen keyboard (x11-misc/svkbd, docked, toggled) and an
# xterm.
cat > "$TMP/openbox-menu" <<'END'
<?xml version="1.0" encoding="UTF-8"?>
<openbox_menu xmlns="http://openbox.org/3.4/menu">
  <menu id="root-menu" label="Openbox">
    <item label="Keyboard"><action name="Execute"><execute>sh -c "pkill -x svkbd-mobile-intl || exec svkbd-mobile-intl -d"</execute></action></item>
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

# elogind takes the system buttons by default -- the power key powers off.
# They are p105-keys' (stage 2).
cat > "$TMP/10-ipad-buttons.conf" <<'END'
# The iPad's buttons are p105-keys' (stage 2), not elogind's: its default
# for the power key is poweroff (2026-12-18)
[Login]
HandlePowerKey=ignore
HandleSuspendKey=ignore
HandleHibernateKey=ignore
HandleLidSwitch=ignore
HandlePowerKeyLongPress=ignore
END
$SSH 'mkdir -p /etc/elogind/logind.conf.d'
put "$TMP/10-ipad-buttons.conf" /etc/elogind/logind.conf.d/10-ipad-buttons.conf
$SSH 'chmod 755 /usr/local/bin/desktop /usr/local/bin/desktop-openbox 2>/dev/null; echo "set up: desktop (openbox on the KMS device; desktop on|off|restart)"'
