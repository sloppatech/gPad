/* pwr.c -- 06 PWR: the battery, the screen's brightness and turn, the
 * session, and powering off (docs/panels.md).  gentoopad-panel pwr.
 *
 * Read from sysfs every two seconds: the battery (power_supply/battery:
 * charge in µAh, current in µA, voltage in µV, temperature in tenths of a
 * degree) and the backlight.  What switches off asks twice: the second tap
 * within three seconds does it. */
#define _GNU_SOURCE
#include "panel.h"

#include <dirent.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* UI_ROOT=DIR: read DIR/sys/... instead, for testing away from the iPad */
static const char *sys(const char *path)
{
	static char buf[4][512];
	static int i;
	const char *r = getenv("UI_ROOT");
	i = (i + 1) % 4;
	snprintf(buf[i], sizeof buf[i], "%s%s", r ? r : "", path);
	return buf[i];
}
#define BAT(f) sys("/sys/class/power_supply/battery/" f)
#define M 12			/* the margin */
#define ARMED_S 3		/* the second tap, within this */

enum { H_SLIDER, H_SCREEN_OFF, H_ROTATE, H_AUTOROTATE, H_RESTART, H_POWER_OFF };

static struct {
	/* the battery */
	int have_bat, capacity;
	char state[24];
	long charge_now, charge_full, charge_design, current, voltage, temp, cycles;
	/* the backlight */
	char bl[600];
	long bright, bright_max;
	int autorotate;
	/* the screen's state */
	int pressed;			/* the H_ under the finger, or -1 */
	int armed;			/* H_RESTART or H_POWER_OFF, asking again; or -1 */
	time_t armed_at;
	int sliding, going;		/* going: powering off or restarting */
	double content_h;
} W = { .pressed = -1, .armed = -1 };

static long read_long(const char *path, long fallback)
{
	FILE *f = fopen(path, "r");
	long v;
	if (!f)
		return fallback;
	if (fscanf(f, "%ld", &v) != 1)
		v = fallback;
	fclose(f);
	return v;
}

static void read_str(const char *path, char *out, size_t n)
{
	FILE *f = fopen(path, "r");
	out[0] = 0;
	if (!f)
		return;
	if (fgets(out, (int)n, f))
		out[strcspn(out, "\n")] = 0;
	fclose(f);
}

/* is a program called COMM running; with sig, send it that */
static int running(const char *comm, int sig)
{
	DIR *d = opendir("/proc");
	struct dirent *de;
	int found = 0;
	if (!d)
		return 0;
	while ((de = readdir(d))) {
		char path[300], name[64];
		if (de->d_name[0] < '0' || de->d_name[0] > '9')
			continue;
		snprintf(path, sizeof path, "/proc/%s/comm", de->d_name);
		read_str(path, name, sizeof name);
		if (!strcmp(name, comm)) {
			found = 1;
			if (sig)
				kill(atoi(de->d_name), sig);
		}
	}
	closedir(d);
	return found;
}

static void read_all(void)
{
	W.have_bat = access(BAT("capacity"), R_OK) == 0;
	W.capacity = (int)read_long(BAT("capacity"), 0);
	read_str(BAT("status"), W.state, sizeof W.state);
	W.charge_now = read_long(BAT("charge_now"), 0);
	W.charge_full = read_long(BAT("charge_full"), 0);
	W.charge_design = read_long(BAT("charge_full_design"), 0);
	W.current = labs(read_long(BAT("current_now"), 0));
	W.voltage = read_long(BAT("voltage_now"), 0);
	W.temp = read_long(BAT("temp"), -1000);
	W.cycles = read_long(BAT("cycle_count"), -1);
	if (!W.bl[0]) {
		DIR *d = opendir(sys("/sys/class/backlight"));
		struct dirent *de;
		while (d && (de = readdir(d)))
			if (de->d_name[0] != '.') {
				snprintf(W.bl, sizeof W.bl, "%s/%.64s/", sys("/sys/class/backlight"), de->d_name);
				break;
			}
		if (d)
			closedir(d);
	}
	if (W.bl[0] && !W.sliding) {
		char p[700];
		snprintf(p, sizeof p, "%smax_brightness", W.bl);
		W.bright_max = read_long(p, 0);
		snprintf(p, sizeof p, "%sbrightness", W.bl);
		W.bright = read_long(p, 0);
	}
	W.autorotate = running("autorotate", 0);
}

static void tick(void)
{
	if (W.armed >= 0 && time(NULL) - W.armed_at >= ARMED_S) {
		W.armed = -1;		/* it was not meant */
		panel_dirty();
	}
	if (panel_pressed())
		return;			/* nothing moves under a finger */
	char was[sizeof W];
	memcpy(was, &W, sizeof W);
	read_all();
	if (memcmp(was, &W, sizeof W))
		panel_dirty();
}

/* ---------------------------------------------------------------- drawing */
static double section(cairo_t *cr, const char *name, double y, int w)
{
	ui_text(cr, NULL, name, 16, 1, M, y, 0, ui_theme_color(UI_C_DIM));
	panel_rgb(cr, ui_theme_color(UI_C_LINE));
	cairo_rectangle(cr, M, y + 24, w - 2 * M, 1);
	cairo_fill(cr);
	return y + 36;
}

/* a label above, a value below */
static void cell(cairo_t *cr, double x, double y, const char *label, const char *value)
{
	ui_text(cr, NULL, label, 14, 1, x, y, 0, ui_theme_color(UI_C_DIM));
	ui_text(cr, NULL, value, 24, 1, x, y + 20, 0, ui_theme_color(UI_C_TEXT));
}

static void hm(double hours, char *out, size_t n)
{
	int m = (int)lround(hours * 60);
	snprintf(out, n, "%d:%02d", m / 60, m % 60);
}

static void draw(cairo_t *cr, int w, int h)
{
	unsigned text = ui_theme_color(UI_C_TEXT), dim = ui_theme_color(UI_C_DIM);
	unsigned ok = ui_theme_color(UI_C_OK), attn = ui_theme_color(UI_C_ATTN);
	unsigned alarm = ui_theme_color(UI_C_ALARM), acc = ui_theme_color(UI_C_ACCENT);
	panel_rgb(cr, ui_theme_color(UI_C_BG));
	cairo_paint(cr);
	double y = M - panel_scroll;
	int cw = w - 2 * M;
	char buf[96], v[4][32];

	/* the battery */
	y = section(cr, "BATTERY", y, w);
	if (W.have_bat) {
		int charging = !strcmp(W.state, "Charging"), full = !strcmp(W.state, "Full");
		snprintf(buf, sizeof buf, "%d%%", W.capacity);
		unsigned lvl = W.capacity <= 10 ? alarm : W.capacity <= 20 ? attn : text;
		ui_text(cr, NULL, buf, 72, 1, M, y - 6, 0, lvl);
		const char *st = full ? "FULL" : charging ? "CHARGING" : !strcmp(W.state, "Discharging") ? "ON BATTERY"
			       : "NOT CHARGING";
		ui_text(cr, NULL, st, 26, 1, w - M, y + 4, 1, charging || full ? ok : text);
		/* the time to full or to empty: only when the current says anything */
		if (!full && W.current > 20000) {
			char t[16];
			if (charging && W.charge_full > W.charge_now) {
				hm((double)(W.charge_full - W.charge_now) / W.current, t, sizeof t);
				snprintf(buf, sizeof buf, "FULL IN %s", t);
			} else if (!charging) {
				hm((double)W.charge_now / W.current, t, sizeof t);
				snprintf(buf, sizeof buf, "%s LEFT", t);
			} else
				buf[0] = 0;
		} else
			snprintf(buf, sizeof buf, "%s", full ? "" : "\u2014");
		ui_text(cr, NULL, buf, 18, 1, w - M, y + 40, 1, dim);
		y += 90;
		/* colour for state only: charging (or full), low, very low */
		panel_bar(cr, M, (int)y, cw, 20, W.capacity / 100.0,
			  W.capacity <= 10 ? alarm : W.capacity <= 20 ? attn : charging || full ? ok : dim);
		y += 36;
		snprintf(v[0], sizeof v[0], "%.2f V", W.voltage / 1e6);
		if (W.temp > -1000)
			snprintf(v[1], sizeof v[1], "%.1f \u00b0C", W.temp / 10.0);
		else
			snprintf(v[1], sizeof v[1], "\u2014");
		if (W.charge_design > 0)
			snprintf(v[2], sizeof v[2], "%ld %%", W.charge_full * 100 / W.charge_design);
		else
			snprintf(v[2], sizeof v[2], "\u2014");
		if (W.cycles >= 0)
			snprintf(v[3], sizeof v[3], "%ld", W.cycles);
		else
			snprintf(v[3], sizeof v[3], "\u2014");
		static const char *const L[] = { "VOLTAGE", "TEMPERATURE", "HEALTH", "CYCLES" };
		for (int i = 0; i < 4; i++)
			cell(cr, M + i * cw / 4.0, y, L[i], v[i]);
		y += 72;
	} else {
		ui_text(cr, NULL, "NO BATTERY FOUND", 22, 1, M, y, 0, dim);
		y += 48;
	}

	/* the brightness: drag or tap along it */
	y = section(cr, "BRIGHTNESS", y, w);
	if (W.bright_max > 0) {
		double f = (double)W.bright / W.bright_max;
		panel_rgb(cr, ui_theme_color(UI_C_PANEL));
		ui_plate(cr, M, y, cw, 64, 8, 4);
		cairo_fill(cr);
		panel_rgb(cr, ui_theme_color(UI_C_PANEL_HI));
		cairo_rectangle(cr, M, y, round(cw * f), 64);
		cairo_fill(cr);
		panel_rgb(cr, acc);
		cairo_rectangle(cr, M + round(cw * f) - 3, y, 6, 64);
		cairo_fill(cr);
		snprintf(buf, sizeof buf, "%d %%", (int)lround(f * 100));
		ui_text(cr, NULL, buf, 24, 1, M + 18, y + 17, 0, text);
		panel_hit(H_SLIDER, M, (int)y, cw, 64);
	} else
		ui_text(cr, NULL, "NO BACKLIGHT FOUND", 22, 1, M, y, 0, dim);
	y += 64 + 24;

	/* the screen */
	y = section(cr, "SCREEN", y, w);
	int bw = (cw - 2 * PANEL_GAP) / 3;
	panel_button(cr, M, (int)y, bw, 64, "SCREEN OFF", W.pressed == H_SCREEN_OFF);
	panel_hit(H_SCREEN_OFF, M, (int)y, bw, 64);
	panel_button(cr, M + bw + PANEL_GAP, (int)y, bw, 64, "ROTATE", W.pressed == H_ROTATE);
	panel_hit(H_ROTATE, M + bw + PANEL_GAP, (int)y, bw, 64);
	panel_button(cr, M + 2 * (bw + PANEL_GAP), (int)y, cw - 2 * (bw + PANEL_GAP), 64,
		     W.autorotate ? "AUTO-ROTATE ON" : "AUTO-ROTATE OFF",
		     W.pressed == H_AUTOROTATE ? 1 : W.autorotate ? 2 : 0);
	panel_hit(H_AUTOROTATE, M + 2 * (bw + PANEL_GAP), (int)y, cw - 2 * (bw + PANEL_GAP), 64);
	y += 64 + 24;

	/* the session */
	y = section(cr, "SESSION", y, w);
	panel_button(cr, M, (int)y, cw, 64,
		     W.armed == H_RESTART ? "TAP AGAIN TO RESTART THE SESSION" : "RESTART SESSION",
		     W.pressed == H_RESTART ? 1 : W.armed == H_RESTART ? 2 : 0);
	panel_hit(H_RESTART, M, (int)y, cw, 64);
	y += 64 + 48;

	/* powering off: last, apart */
	panel_hazard(cr, M, (int)y, cw, 72,
		     W.going ? "POWERING OFF" : W.armed == H_POWER_OFF ? "TAP AGAIN TO POWER OFF" : "POWER OFF",
		     W.pressed == H_POWER_OFF);
	panel_hit(H_POWER_OFF, M, (int)y, cw, 72);
	y += 72 + 12;
	ui_text(cr, NULL, "TO START AGAIN: THE POWER BUTTON, THEN THE CASCADIA APP", 15, 1,
		w / 2.0, y, 2, dim);
	y += 36;

	W.content_h = y + panel_scroll + M;
	(void)h;
	panel_draw_status(cr);
}

static double scroll_max(void)
{
	return W.content_h - panel_h();
}

/* ----------------------------------------------------------------- input */
static void set_brightness(int x)
{
	int sx, sy, sw, sh;
	if (!panel_hit_rect(H_SLIDER, &sx, &sy, &sw, &sh) || W.bright_max <= 0)
		return;
	double f = (double)(x - sx) / sw;
	/* never quite dark: a black screen looks like a dead one */
	if (f < 0.05)
		f = 0.05;
	if (f > 1)
		f = 1;
	W.bright = lround(f * W.bright_max);
	char p[700];
	snprintf(p, sizeof p, "%sbrightness", W.bl);
	FILE *fp = fopen(p, "w");
	if (fp) {
		fprintf(fp, "%ld\n", W.bright);
		if (fclose(fp) != 0)
			panel_say(1, "BRIGHTNESS: NOT ALLOWED");
	} else
		panel_say(1, "BRIGHTNESS: NOT ALLOWED");
	panel_dirty();
}

static void press(int x, int y)
{
	W.pressed = panel_hit_at(x, y);
	if (W.pressed == H_SLIDER) {
		W.sliding = 1;
		set_brightness(x);
	}
}

static void motion(int x, int y)
{
	(void)y;
	if (W.sliding)
		set_brightness(x);
}

/* the slider takes the finger: it does not scroll the panel */
static int drags(int x, int y)
{
	return panel_hit_at(x, y) != H_SLIDER;
}

static void cancel(void)
{
	W.pressed = -1;
	W.sliding = 0;
}

static void ask_twice(int what, const char *cmd)
{
	if (W.armed != what) {
		W.armed = what;
		W.armed_at = time(NULL);
		return;
	}
	W.armed = -1;
	W.going = what == H_POWER_OFF;
	if (panel_spawn(cmd, NULL, "/") < 0)
		panel_say(1, "COULD NOT START: %s", cmd);
}

static void release(int x, int y, int tap)
{
	int was = W.pressed;
	W.pressed = -1;
	W.sliding = 0;
	if (!tap || was < 0 || panel_hit_at(x, y) != was)
		return;
	if (was != W.armed)
		W.armed = -1;
	switch (was) {
	case H_SCREEN_OFF:
		/* the frame's shade: its next touch wakes the screen */
		if (!running("gentoopad-ui", SIGUSR1))
			panel_spawn("wlopm --off '*'", NULL, "/");
		break;
	case H_ROTATE:
		panel_spawn("case $(rotate) in normal) rotate left ;; *) rotate normal ;; esac", NULL, "/");
		break;
	case H_AUTOROTATE:
		if (W.autorotate)
			running("autorotate", SIGTERM);
		else
			panel_spawn("exec autorotate", NULL, "/");
		W.autorotate = !W.autorotate;
		break;
	case H_RESTART:
		ask_twice(H_RESTART, "exec desktop-wayland restart");
		break;
	case H_POWER_OFF:
		/* a second for the panel to say so; PID 1 (stage 2) powers off */
		ask_twice(H_POWER_OFF, "sleep 1; exec kill -USR2 1");
		break;
	}
}

int pwr_main(int argc, char **argv)
{
	static const struct panel_ops ops = {
		.app_id = "gentoopad-pwr", .title = "power",
		.draw = draw, .press = press, .release = release, .motion = motion,
		.cancel = cancel, .drags = drags, .scroll_max = scroll_max,
		.tick = tick, .tick_ms = 1000,
	};
	read_all();
	return panel_main(&ops, argc, argv);
}
