/* preview.c -- the frame as a PNG, on any machine: for the look, before it
 * goes to the iPad.
 *   preview OUT.png [W H [THEME [TABS [KBD [RAIL [PRESSED]]]]]]
 * THEME 0 graphite, 1 phosphor; TABS 0 (nothing open) or 1 (three windows,
 * a mock terminal in the first); KBD 0 full, 1 folded, 2 hidden (default);
 * RAIL 0 open (default), 1 folded to its spine;
 * PRESSED a UI_HIT_* value. */
#include "draw.h"
#include "kbd.h"

#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>

static void rgb(cairo_t *cr, unsigned c)
{
	cairo_set_source_rgb(cr, (c >> 16 & 0xff) / 255.0, (c >> 8 & 0xff) / 255.0, (c & 0xff) / 255.0);
}

/* A terminal as foot would draw it with the theme's colours: the preview's
 * stand-in for a window in the content area.  It fills the window with the
 * end of a session, the prompt at the bottom, as a shell would. */
static void mock_terminal(cairo_t *cr, const struct ui_layout *l)
{
	enum { BG, TX, DIM, ACC, OK };
	static const struct { const char *t; int c; } lines[] = {
		{ "root@gentoopad ~ # uname -a", ACC },
		{ "Linux gentoopad 6.12.0-cascadia #4 SMP armv7l GNU/Linux", TX },
		{ "root@gentoopad ~ # wifi", ACC },
		{ "wlan0: connected to HomeNet (-45 dBm), 192.0.2.104", OK },
		{ "root@gentoopad ~ # emerge -av labwc foot", ACC },
		{ "", TX },
		{ "These are the packages that would be merged, in order:", TX },
		{ "", TX },
		{ "[binary  N    ] dev-libs/libinput-1.32.0::gentoo", DIM },
		{ "[binary  N    ] gui-libs/wlroots-0.20.2:0.20::gentoo", DIM },
		{ "[binary  N    ] gui-wm/labwc-0.20.3::gentoo", DIM },
		{ "[binary  N    ] media-libs/fcft-3.3.3::gentoo", DIM },
		{ "[binary  N    ] gui-terms/foot-1.28.0-r1::gentoo", DIM },
		{ "", TX },
		{ "Total: 5 packages (5 new, 5 binaries), Size of downloads: 0 KiB", TX },
		{ "", TX },
		{ "Would you like to merge these packages? [Yes/No] y", TX },
		{ ">>> Emerging binary (1 of 5) dev-libs/libinput-1.32.0::gentoo", OK },
		{ ">>> Installing (1 of 5) dev-libs/libinput-1.32.0::gentoo", OK },
		{ ">>> Emerging binary (2 of 5) gui-libs/wlroots-0.20.2::gentoo", OK },
		{ ">>> Installing (2 of 5) gui-libs/wlroots-0.20.2::gentoo", OK },
		{ ">>> Emerging binary (3 of 5) gui-wm/labwc-0.20.3::gentoo", OK },
		{ ">>> Installing (3 of 5) gui-wm/labwc-0.20.3::gentoo", OK },
		{ ">>> Emerging binary (4 of 5) media-libs/fcft-3.3.3::gentoo", OK },
		{ ">>> Installing (4 of 5) media-libs/fcft-3.3.3::gentoo", OK },
		{ ">>> Emerging binary (5 of 5) gui-terms/foot-1.28.0-r1::gentoo", OK },
		{ ">>> Installing (5 of 5) gui-terms/foot-1.28.0-r1::gentoo", OK },
		{ ">>> Jobs: 5 of 5 complete", TX },
		{ "root@gentoopad ~ # vi /etc/xdg/gentoopad-labwc/rc.xml", ACC },
		{ "root@gentoopad ~ # desktop-wayland restart", ACC },
		{ "labwc is starting (renderer gles2; log /var/log/userland/labwc.log)", TX },
		{ "root@gentoopad ~ # dmesg | tail -3", ACC },
		{ "[  812.104311] apple-sgx: context 3 created", DIM },
		{ "[  812.211902] brcmfmac: sup_wpa 0", DIM },
		{ "[  813.009113] dwc2: ttyGS0 drained", DIM },
		{ "root@gentoopad ~ # _", ACC },
	};
	int n = sizeof lines / sizeof lines[0];
	rgb(cr, ui_theme_color(BG));
	cairo_rectangle(cr, l->win_x, l->win_y, l->win_w, l->win_h);
	cairo_fill(cr);
	PangoLayout *lay = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_from_string("Noto Sans Mono 11");
	pango_layout_set_font_description(lay, fd);
	double s = l->s, lh = 22 * s;
	int rows = (int)((l->win_h - 16 * s) / lh);
	int first = n > rows ? n - rows : 0;
	double y = l->win_y + 8 * s;
	for (int i = first; i < n; i++) {
		pango_layout_set_text(lay, lines[i].t, -1);
		rgb(cr, ui_theme_color(lines[i].c));
		cairo_move_to(cr, l->win_x + 6 * s, y);
		pango_cairo_show_layout(cr, lay);
		y += lh;
	}
	int cw, chh;
	pango_layout_set_text(lay, "0000000000", -1);
	pango_layout_get_size(lay, &cw, &chh);
	double adv = cw / (double)PANGO_SCALE / 10.0;
	printf("terminal: %d lines, %d columns (%.2f px a character)\n", rows,
	       (int)((l->win_w - 12 * s) / adv), adv);
	pango_font_description_free(fd);
	g_object_unref(lay);
}

int main(int argc, char **argv)
{
	const char *out = argc > 1 ? argv[1] : "preview.png";
	int w = argc > 3 ? atoi(argv[2]) : 768;
	int h = argc > 3 ? atoi(argv[3]) : 1024;
	int theme = argc > 4 ? atoi(argv[4]) : 0;
	int with_tabs = argc > 5 ? atoi(argv[5]) : 1;
	int fold = argc > 6 ? atoi(argv[6]) : KBD_HIDDEN;
	int rail_folded = argc > 7 ? atoi(argv[7]) : 0;
	int pressed = argc > 8 ? atoi(argv[8]) : UI_BTN_NONE;

	ui_init("fonts/Antonio-VF.ttf", "assets/emblem.png");
	ui_set_theme(theme);
	struct ui_layout l = { .rail_folded = rail_folded };
	ui_layout(&l, w, h);
	struct ui_status st = {
		.bat_pct = 87, .bat_state = "CHG",
		.ssid = "HOMENET", .wifi_dbm = -58, .wifi_up = 1,
		.load1 = 0.42, .mem_used_mb = 102, .mem_total_mb = 468,
		.clock = "06:52", .date = "18.12.2026",
	};
	struct ui_tabs tabs = { .n = 3, .t = { { "TRM", 1 }, { "FS", 0 }, { "SYS", 0 } } };
	if (!with_tabs)
		tabs.n = 0;
	ui_layout_tabs(&l, tabs.n);
	struct kbd_layout k;
	kbd_layout(&k, l.content_w, l.s, fold, 0);
	ui_layout_reserve_bottom(&l, k.h);

	cairo_surface_t *sf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	cairo_t *cr = cairo_create(sf);
	ui_draw(cr, &l, &st, &tabs, pressed, 0, 0);
	if (with_tabs)
		mock_terminal(cr, &l);
	kbd_draw(cr, &k, l.content_x, h - k.h, l.s, fold, -1, 0);
	cairo_surface_write_to_png(sf, out);
	cairo_destroy(cr);
	cairo_surface_destroy(sf);
	printf("%s: %dx%d, windows %d,%d %dx%d (%.0f%% of the screen)\n", out, w, h,
	       l.win_x, l.win_y, l.win_w, l.win_h, 100.0 * l.win_w * l.win_h / (w * h));
	return 0;
}
