/* net.c -- 04 NET: Wi-Fi (docs/panels.md).  gentoopad-panel net.
 *
 * Everything goes through the iPad's wifi helper (wifi scan, connect,
 * forget, up, down, auto), so the panel and the shell never disagree; the
 * link is read from iw and ip every three seconds, the remembered networks
 * from /etc/wifi/networks.  Nothing blocks: a scan or a join runs while
 * the panel goes on.
 *
 * A tap on a network joins it -- open or remembered at once; secured and
 * new, a password field opens in its row and the keyboard comes up.  A
 * long press on a remembered one offers FORGET. */
#define _GNU_SOURCE
#include "panel.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#define M 12
#define ROW PANEL_ROW
#define NNET 48

struct net {
	char ssid[64], sec[8];
	int dbm, mhz, remembered, in_range;
};

enum { H_SCAN = 1, H_LINK, H_AUTO, H_FIELD, H_SHOW, H_JOIN, H_CANCEL, H_FORGET, H_BACK, H_ROW = 100 };

static struct {
	struct net n[NNET];
	int nn;
	struct net scan[NNET];		/* the last scan, as it came */
	int nscan;
	char remembered[NNET][64];
	int nrem, auto_on;
	/* the link */
	int linked, dbm, mhz, link_busy;
	char ssid[64], addr[64];
	/* what runs */
	int scanning, busy;		/* busy: a join, a forget, up or down */
	char doing[96], did[96];	/* what runs, and what to say when it went */
	char joining[64];		/* the network being joined */
	int join_pass;			/* ... with a password typed for it */
	char failed[64], why[64];	/* the last that would not join, and why */
	/* the screen */
	int pressed;
	char open[64];			/* the network whose password field is open */
	char pass[128];
	int show;			/* the password in clear */
	char forget[64];		/* the network offered FORGET */
	int reveal, last_h;		/* scroll the open field into view */
	double content_h;
} N = { .pressed = -1 };

static const char *root(const char *path)
{
	static char buf[4][512];
	static int i;
	const char *r = getenv("UI_ROOT");	/* for testing away from the iPad */
	i = (i + 1) % 4;
	snprintf(buf[i], sizeof buf[i], "%s%s", r ? r : "", path);
	return buf[i];
}

/* 'it' for sh: in single quotes, a quote as '\'' */
static void shq(const char *in, char *out, size_t n)
{
	size_t o = 0;
	if (n < 3)
		return;
	out[o++] = '\'';
	for (; *in && o + 5 < n; in++) {
		if (*in == '\'') {
			memcpy(out + o, "'\\''", 4);
			o += 4;
		} else
			out[o++] = *in;
	}
	out[o++] = '\'';
	out[o] = 0;
}

static int bars(int dbm)
{
	return dbm >= -55 ? 4 : dbm >= -67 ? 3 : dbm >= -78 ? 2 : dbm >= -90 ? 1 : 0;
}

/* --------------------------------------------------------------- reading */
static void read_remembered(void)
{
	N.nrem = 0;
	N.auto_on = access(root("/etc/wifi/auto"), F_OK) == 0;
	DIR *d = opendir(root("/etc/wifi/networks"));
	struct dirent *de;
	while (d && (de = readdir(d)) && N.nrem < NNET) {
		size_t l = strlen(de->d_name);
		if (l < 6 || strcmp(de->d_name + l - 5, ".conf"))
			continue;
		char path[600], line[160];
		snprintf(path, sizeof path, "%s/%s", root("/etc/wifi/networks"), de->d_name);
		FILE *f = fopen(path, "r");
		while (f && fgets(line, sizeof line, f))
			if (!strncmp(line, "# ssid: ", 8)) {
				line[strcspn(line, "\n")] = 0;
				snprintf(N.remembered[N.nrem++], 64, "%.63s", line + 8);
				break;
			}
		if (f)
			fclose(f);
	}
	if (d)
		closedir(d);
}

static int is_remembered(const char *ssid)
{
	for (int i = 0; i < N.nrem; i++)
		if (!strcmp(N.remembered[i], ssid))
			return 1;
	return 0;
}

static int net_cmp(const void *a, const void *b)
{
	const struct net *x = a, *y = b;
	int cx = N.linked && !strcmp(x->ssid, N.ssid), cy = N.linked && !strcmp(y->ssid, N.ssid);
	if (cx != cy)
		return cy - cx;		/* the joined one first */
	if (x->in_range != y->in_range)
		return y->in_range - x->in_range;
	return y->dbm - x->dbm;
}

/* the list: what is in range (each name once, its strongest), then what is
 * remembered but not in range */
static void merge(void)
{
	N.nn = 0;
	for (int i = 0; i < N.nscan; i++) {
		int j;
		for (j = 0; j < N.nn; j++)
			if (!strcmp(N.n[j].ssid, N.scan[i].ssid))
				break;
		if (j < N.nn) {
			if (N.scan[i].dbm > N.n[j].dbm)
				N.n[j] = N.scan[i];
		} else if (N.nn < NNET)
			N.n[N.nn++] = N.scan[i];
	}
	for (int i = 0; i < N.nrem && N.nn < NNET; i++) {
		int j;
		for (j = 0; j < N.nn; j++)
			if (!strcmp(N.n[j].ssid, N.remembered[i]))
				break;
		if (j == N.nn) {
			struct net *e = &N.n[N.nn++];
			memset(e, 0, sizeof *e);
			snprintf(e->ssid, sizeof e->ssid, "%s", N.remembered[i]);
			e->dbm = -200;
		}
	}
	for (int i = 0; i < N.nn; i++)
		N.n[i].remembered = is_remembered(N.n[i].ssid);
	qsort(N.n, (size_t)N.nn, sizeof N.n[0], net_cmp);
	panel_dirty();
}

static void scan_done(const char *out, int status, void *data)
{
	(void)data;
	N.scanning = 0;
	if (status) {
		panel_say(1, "SCAN FAILED");
		return;
	}
	N.nscan = 0;
	for (const char *l = out; *l && N.nscan < NNET; ) {
		struct net e = { .in_range = 1 };
		int used = 0;
		if (sscanf(l, " %d dBm %d MHz %7s %n", &e.dbm, &e.mhz, e.sec, &used) == 3 && used) {
			const char *nl = strchr(l + used, '\n');
			size_t len = nl ? (size_t)(nl - l - used) : strlen(l + used);
			if (len && len < sizeof e.ssid) {
				memcpy(e.ssid, l + used, len);
				e.ssid[len] = 0;
				N.scan[N.nscan++] = e;
			}
		}
		const char *nl = strchr(l, '\n');
		if (!nl)
			break;
		l = nl + 1;
	}
	merge();
}

static void scan(void)
{
	if (N.scanning)
		return;
	if (panel_command("exec wifi scan", scan_done, NULL) == 0)
		N.scanning = 1;
	panel_dirty();
}

static void link_done(const char *out, int status, void *data)
{
	(void)status; (void)data;
	N.link_busy = 0;
	int was = N.linked;
	char was_ssid[64];
	snprintf(was_ssid, sizeof was_ssid, "%s", N.ssid);
	N.linked = !strncmp(out, "Connected to", 12);
	N.ssid[0] = N.addr[0] = 0;
	const char *p;
	if ((p = strstr(out, "SSID: ")))
		sscanf(p + 6, "%63[^\n]", N.ssid);
	if ((p = strstr(out, "signal: ")))
		sscanf(p + 8, "%d", &N.dbm);
	if ((p = strstr(out, "freq: ")))
		sscanf(p + 6, "%d", &N.mhz);
	if ((p = strstr(out, "inet ")))
		sscanf(p + 5, "%63[^/ ]", N.addr);
	if (was != N.linked || strcmp(was_ssid, N.ssid))
		merge();
	panel_dirty();
}

static void tick(void)
{
	if (N.link_busy || panel_pressed())
		return;
	if (panel_command("iw dev wlan0 link 2>/dev/null; echo ---; ip -4 -o addr show wlan0 2>/dev/null",
			  link_done, NULL) == 0)
		N.link_busy = 1;
}

/* a join, a forget, up, down, auto: then the state again */
/* why the helper could not join, from what it said */
static const char *why_not(const char *out)
{
	if (strstr(out, "wrong one"))
		return "WRONG PASSWORD?";
	if (strstr(out, "no address from DHCP"))
		return "NO ADDRESS (DHCP)";
	if (strstr(out, "not connected after"))
		return "NO ANSWER";
	return "FAILED";
}

static void done(const char *out, int status, void *data)
{
	(void)data;
	N.busy = 0;
	if (N.joining[0]) {
		char ssid[64];
		snprintf(ssid, sizeof ssid, "%s", N.joining);
		N.joining[0] = 0;
		if (status) {
			/* said where it happened: in the network's row, red; a
			 * typed password gets its field again, to try once more */
			snprintf(N.failed, sizeof N.failed, "%s", ssid);
			snprintf(N.why, sizeof N.why, "%s", why_not(out));
			panel_say(1, "COULD NOT JOIN %s: %s", ssid, N.why);
			if (N.join_pass) {
				snprintf(N.open, sizeof N.open, "%s", ssid);
				N.reveal = 1;
				panel_text_focus(1, 1);
			}
		} else {
			N.failed[0] = 0;
			panel_say(0, "JOINED %s", ssid);
		}
		read_remembered();
		merge();
		tick();
		return;
	}
	if (status) {
		/* the helper's last line says why */
		char last[160] = "";
		const char *l = out, *nl;
		while (*l) {
			nl = strchr(l, '\n');
			size_t len = nl ? (size_t)(nl - l) : strlen(l);
			if (len)
				snprintf(last, sizeof last, "%.*s", (int)len, l);
			if (!nl)
				break;
			l = nl + 1;
		}
		panel_say(1, "%s FAILED%s%s", N.doing, last[0] ? ": " : "", last);
	} else
		panel_say(0, "%s", N.did);
	read_remembered();
	merge();
	tick();
}

static void run(const char *what, const char *did, const char *cmd)
{
	if (N.busy)
		return;
	snprintf(N.doing, sizeof N.doing, "%s", what);
	snprintf(N.did, sizeof N.did, "%s", did);
	if (panel_command(cmd, done, NULL) == 0) {
		N.busy = 1;
		panel_say(0, "%s\u2026", what);
	} else
		panel_say(1, "%s: COULD NOT START", what);
}

/* --------------------------------------------------------------- drawing */
static void draw_bars(cairo_t *cr, double x, double y, int n, unsigned on)
{
	for (int i = 0; i < 4; i++) {
		double h = 6 + i * 6;
		panel_rgb(cr, i < n ? on : ui_theme_color(UI_C_PANEL_HI));
		cairo_rectangle(cr, x + i * 8, y + 24 - h, 5, h);
		cairo_fill(cr);
	}
}

static void close_field(void)
{
	if (N.open[0])
		panel_text_focus(0, 0);
	N.open[0] = 0;
	memset(N.pass, 0, sizeof N.pass);
	N.show = 0;
}

static void draw(cairo_t *cr, int w, int h)
{
	if (h != N.last_h) {		/* the keyboard came or went */
		N.last_h = h;
		N.reveal = 1;
	}
	unsigned text = ui_theme_color(UI_C_TEXT), dim = ui_theme_color(UI_C_DIM);
	unsigned line = ui_theme_color(UI_C_LINE), ok = ui_theme_color(UI_C_OK);
	unsigned acc = ui_theme_color(UI_C_ACCENT);
	panel_rgb(cr, ui_theme_color(UI_C_BG));
	cairo_paint(cr);
	double y = M - panel_scroll;
	int cw = w - 2 * M;
	char buf[160];

	/* where we are */
	panel_rgb(cr, ui_theme_color(UI_C_PANEL));
	ui_plate(cr, M, y, cw, 96, 8, 4);
	cairo_fill(cr);
	if (N.linked) {
		ui_text(cr, NULL, N.ssid, 34, 1, M + 20, y + 10, 0, text);
		snprintf(buf, sizeof buf, "%d dBm  \u00b7  %s GHz  \u00b7  %s", N.dbm,
			 N.mhz >= 4900 ? "5" : "2.4", N.addr[0] ? N.addr : "NO ADDRESS YET");
		ui_text(cr, NULL, buf, 18, 1, M + 20, y + 60, 0, dim);
		draw_bars(cr, w - M - 52, y + 34, bars(N.dbm), ok);
		if (N.joining[0] && strcmp(N.joining, N.ssid)) {
			snprintf(buf, sizeof buf, "JOINING %s\u2026", N.joining);
			ui_text(cr, NULL, buf, 18, 1, w - M - 72, y + 14, 1, ui_theme_color(UI_C_ATTN));
		}
	} else {
		ui_text(cr, NULL, "OFFLINE", 34, 1, M + 20, y + 10, 0, ui_theme_color(UI_C_ALARM));
		if (N.joining[0])
			snprintf(buf, sizeof buf, "JOINING %s\u2026", N.joining);
		ui_text(cr, NULL, N.joining[0] ? buf : "NO NETWORK JOINED", 18, 1, M + 20, y + 60, 0,
			N.joining[0] ? ui_theme_color(UI_C_ATTN) : dim);
	}
	y += 96 + 12;

	int bw = (cw - 2 * PANEL_GAP) / 3;
	panel_button(cr, M, (int)y, bw, 64, N.scanning ? "SCANNING\u2026" : "SCAN",
		     N.pressed == H_SCAN ? 1 : N.scanning ? 3 : 0);
	panel_hit(H_SCAN, M, (int)y, bw, 64);
	const char *lk = N.linked ? "DISCONNECT" : "CONNECT";
	panel_button(cr, M + bw + PANEL_GAP, (int)y, bw, 64, lk,
		     N.pressed == H_LINK ? 1 : (!N.linked && !N.nrem) || N.busy ? 3 : 0);
	panel_hit(H_LINK, M + bw + PANEL_GAP, (int)y, bw, 64);
	int ax = M + 2 * (bw + PANEL_GAP), aw = cw - 2 * (bw + PANEL_GAP);
	panel_button(cr, ax, (int)y, aw, 64, N.auto_on ? "AUTO-JOIN ON" : "AUTO-JOIN OFF",
		     N.pressed == H_AUTO ? 1 : N.auto_on ? 2 : 0);
	panel_hit(H_AUTO, ax, (int)y, aw, 64);
	y += 64 + 20;

	ui_text(cr, NULL, "NETWORKS", 16, 1, M, y, 0, dim);
	panel_rgb(cr, line);
	cairo_rectangle(cr, M, y + 24, cw, 1);
	cairo_fill(cr);
	y += 28;

	for (int i = 0; i < N.nn; i++) {
		const struct net *e = &N.n[i];
		int joined = N.linked && !strcmp(e->ssid, N.ssid);
		int open = !strcmp(N.open, e->ssid), forget = !strcmp(N.forget, e->ssid);
		int rh = open ? 2 * ROW : ROW;
		panel_hit(H_ROW + i, 0, (int)y, w, ROW);
		if (N.pressed == H_ROW + i || open || forget) {
			panel_rgb(cr, ui_theme_color(UI_C_PANEL));
			cairo_rectangle(cr, 0, y, w, rh);
			cairo_fill(cr);
		}
		/* the tick: the signal's bars */
		draw_bars(cr, M, y + 20, e->in_range ? bars(e->dbm) : 0, joined ? ok : dim);
		ui_text(cr, "Liberation Sans", e->ssid, 20, 0, M + 50, y + 19, 0, e->in_range ? text : dim);
		if (forget) {
			panel_hazard(cr, w - M - 110 - PANEL_GAP - 150, (int)y + 6, 150, ROW - 12, "FORGET",
				     N.pressed == H_FORGET);
			panel_hit(H_FORGET, w - M - 110 - PANEL_GAP - 150, (int)y + 6, 150, ROW - 12);
			panel_button(cr, w - M - 110, (int)y + 6, 110, ROW - 12, "BACK", N.pressed == H_BACK);
			panel_hit(H_BACK, w - M - 110, (int)y + 6, 110, ROW - 12);
		} else {
			int joining = !strcmp(N.joining, e->ssid), failed = !strcmp(N.failed, e->ssid);
			const char *what = joined ? "JOINED" : !e->in_range ? "NOT IN RANGE" : e->remembered ? "REMEMBERED"
					 : !strcmp(e->sec, "open") ? "OPEN" : e->sec;
			if (joining)
				snprintf(buf, sizeof buf, "JOINING\u2026");
			else if (failed && !joined)
				snprintf(buf, sizeof buf, "COULD NOT JOIN  \u00b7  %s", N.why);
			else
				snprintf(buf, sizeof buf, "%s%s%s", what, e->in_range ? "  \u00b7  " : "",
					 e->in_range ? (e->mhz >= 4900 ? "5 GHz" : "2.4 GHz") : "");
			ui_text(cr, NULL, buf, joining || failed ? 18 : 16, 1, w - M - 8, y + (joining || failed ? 21 : 23), 1,
				joining ? ui_theme_color(UI_C_ATTN) : failed && !joined ? ui_theme_color(UI_C_ALARM)
				: joined ? ok : dim);
		}
		if (open && N.reveal) {
			/* the whole of it in view, the keyboard above it or not */
			double bottom = y + rh + 8, top = y - 8, room = h - panel_status_h();
			N.reveal = 0;
			if (bottom > room || top < 0) {
				panel_scroll_to(panel_scroll + (bottom > room ? bottom - room : top));
				panel_dirty();
			}
		}
		if (open) {
			/* the password: dots, or in clear; the keyboard types into it */
			double fy = y + ROW;
			int jw = 120, sw = 100, kw = 120;
			int fw = cw - jw - sw - kw - 3 * PANEL_GAP;
			panel_rgb(cr, ui_theme_color(UI_C_BG));
			cairo_rectangle(cr, M, fy + 4, fw, ROW - 14);
			cairo_fill(cr);
			panel_rgb(cr, acc);
			cairo_rectangle(cr, M, fy + ROW - 12, fw, 2);
			cairo_fill(cr);
			char shown[sizeof N.pass * 3];
			if (N.show)
				snprintf(shown, sizeof shown, "%s", N.pass);
			else {
				size_t k = 0;
				for (const char *p = N.pass; *p && k + 4 < sizeof shown; p++)
					if ((*p & 0xc0) != 0x80) {
						memcpy(shown + k, "\u2022", 3);
						k += 3;
					}
				shown[k] = 0;
			}
			int tw = shown[0] ? ui_text(cr, "Liberation Sans", shown, 20, 0, M + 12, fy + 18, 0, text) : 0;
			if (!shown[0])
				ui_text(cr, NULL, "PASSWORD", 18, 1, M + 12, fy + 20, 0, dim);
			panel_rgb(cr, acc);
			cairo_rectangle(cr, M + 14 + tw + (shown[0] ? 2 : 0), fy + 16, 2, 28);
			cairo_fill(cr);
			panel_hit(H_FIELD, M, (int)fy, fw, ROW);
			int bx = M + fw + PANEL_GAP;
			panel_button(cr, bx, (int)fy + 4, sw, ROW - 14, N.show ? "HIDE" : "SHOW", N.pressed == H_SHOW);
			panel_hit(H_SHOW, bx, (int)fy, sw, ROW);
			bx += sw + PANEL_GAP;
			panel_button(cr, bx, (int)fy + 4, jw, ROW - 14, "JOIN",
				     N.pressed == H_JOIN ? 1 : strlen(N.pass) >= 8 ? 2 : 3);
			panel_hit(H_JOIN, bx, (int)fy, jw, ROW);
			bx += jw + PANEL_GAP;
			panel_button(cr, bx, (int)fy + 4, kw, ROW - 14, "CANCEL", N.pressed == H_CANCEL);
			panel_hit(H_CANCEL, bx, (int)fy, kw, ROW);
		}
		panel_rgb(cr, line);
		cairo_rectangle(cr, M + 50, y + rh - 1, cw - 50, 1);
		cairo_fill(cr);
		y += rh;
	}
	if (!N.nn)
		ui_text(cr, NULL, N.scanning ? "LOOKING\u2026" : "NO NETWORKS IN RANGE", 24, 1, w / 2.0, y + 30, 2, dim);
	N.content_h = y + panel_scroll + M + 60;
	panel_draw_status(cr);
}

static double scroll_max(void)
{
	return N.content_h + panel_status_h() - panel_h();
}

/* ----------------------------------------------------------------- input */
static void join(const struct net *e, const char *pass)
{
	char q[200], qp[400] = "", cmd[900], what[100], did[100];
	if (N.busy)
		return;
	shq(e->ssid, q, sizeof q);
	if (pass)
		shq(pass, qp, sizeof qp);
	if (!e->remembered)
		/* a new one that will not join: the helper would remember it all
		 * the same, and keep trying it alone -- off the network that
		 * worked.  So it is forgotten, and the remembered ones joined
		 * again (in the background: the failure is said at once). */
		snprintf(cmd, sizeof cmd, "wifi connect %s %s; r=$?; [ $r = 0 ] || "
			 "{ wifi forget %s >/dev/null 2>&1; setsid wifi up >/dev/null 2>&1 </dev/null & }; exit $r",
			 q, qp, q);
	else
		snprintf(cmd, sizeof cmd, "exec wifi connect %s %s", q, qp);
	snprintf(what, sizeof what, "JOINING %s", e->ssid);
	snprintf(did, sizeof did, "JOINED %s", e->ssid);
	snprintf(N.joining, sizeof N.joining, "%s", e->ssid);
	N.join_pass = pass != NULL;
	if (!strcmp(N.failed, e->ssid))
		N.failed[0] = 0;
	run(what, did, cmd);
	memset(qp, 0, sizeof qp);
	memset(cmd, 0, sizeof cmd);
}

static const struct net *row(int id)
{
	int i = id - H_ROW;
	return id >= H_ROW && i < N.nn ? &N.n[i] : NULL;
}

static void press(int x, int y)
{
	N.pressed = panel_hit_at(x, y);
}

static void cancel(void)
{
	N.pressed = -1;
}

static void hold(int x, int y)
{
	const struct net *e = row(panel_hit_at(x, y));
	N.pressed = -1;
	if (e && e->remembered) {
		close_field();
		snprintf(N.forget, sizeof N.forget, "%s", e->ssid);
	}
}

static void submit(void)
{
	const struct net *e = NULL;
	for (int i = 0; i < N.nn; i++)
		if (!strcmp(N.n[i].ssid, N.open))
			e = &N.n[i];
	if (!e || strlen(N.pass) < 8) {
		panel_say(1, "A WPA PASSWORD HAS 8 CHARACTERS OR MORE");
		N.reveal = 1;	/* the status line took room */
		return;
	}
	join(e, N.pass);
	close_field();
}

static void key(const char *text, uint32_t sym)
{
	if (!N.open[0])
		return;
	if (text) {
		size_t n = strlen(N.pass);
		if (n + strlen(text) < 64)	/* WPA: 63 at most */
			snprintf(N.pass + n, sizeof N.pass - n, "%s", text);
	} else if (sym == XKB_KEY_BackSpace) {
		size_t n = strlen(N.pass);
		while (n && (N.pass[n - 1] & 0xc0) == 0x80)
			N.pass[--n] = 0;	/* a whole character */
		if (n)
			N.pass[n - 1] = 0;
	} else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter)
		submit();
	else if (sym == XKB_KEY_Escape)
		close_field();
	panel_dirty();
}

static void release(int x, int y, int tap)
{
	int was = N.pressed;
	N.pressed = -1;
	if (!tap || was < 0 || panel_hit_at(x, y) != was)
		return;
	const struct net *e;
	char q[200], cmd[300], what[100], did[100];
	switch (was) {
	case H_SCAN:
		scan();
		return;
	case H_LINK:
		if (N.linked)
			run("DISCONNECTING", "DISCONNECTED", "exec wifi down");
		else if (N.nrem)
			run("JOINING", "JOINED", "exec wifi up");
		return;
	case H_AUTO:
		run(N.auto_on ? "AUTO-JOIN OFF" : "AUTO-JOIN ON",
		    N.auto_on ? "NO LONGER JOINING AT BOOT" : "JOINING AT BOOT",
		    N.auto_on ? "exec wifi auto off" : "exec wifi auto on");
		return;
	case H_FIELD:
		panel_text_focus(1, 1);	/* again, should the keyboard have gone */
		return;
	case H_SHOW:
		N.show = !N.show;
		return;
	case H_JOIN:
		submit();
		return;
	case H_CANCEL:
		close_field();
		return;
	case H_FORGET:
		shq(N.forget, q, sizeof q);
		snprintf(cmd, sizeof cmd, "exec wifi forget %s", q);
		snprintf(what, sizeof what, "FORGETTING %s", N.forget);
		snprintf(did, sizeof did, "FORGOT %s", N.forget);
		N.forget[0] = 0;
		run(what, did, cmd);
		return;
	case H_BACK:
		N.forget[0] = 0;
		return;
	}
	if (!(e = row(was)))
		return;
	N.forget[0] = 0;
	if (N.linked && !strcmp(e->ssid, N.ssid))
		return;		/* joined already */
	if (!strcmp(N.open, e->ssid)) {
		close_field();	/* a second tap: closed again */
		return;
	}
	close_field();
	if (e->remembered || !strcmp(e->sec, "open"))
		join(e, NULL);
	else if (e->in_range) {
		snprintf(N.open, sizeof N.open, "%s", e->ssid);
		N.reveal = 1;
		panel_text_focus(1, 1);
	}
}

int net_main(int argc, char **argv)
{
	static const struct panel_ops ops = {
		.app_id = "gentoopad-net", .title = "network",
		.draw = draw, .press = press, .release = release, .cancel = cancel, .hold = hold,
		.scroll_max = scroll_max, .tick = tick, .tick_ms = 3000, .key = key,
	};
	read_remembered();
	tick();
	scan();
	return panel_main(&ops, argc, argv);
}
