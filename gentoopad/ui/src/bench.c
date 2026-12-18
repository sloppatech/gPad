/* bench.c -- how long a full redraw of the frame and the keyboard takes:
 * bench [N] (from the source tree), for comparing changes to draw.c and
 * kbd.c.  Prints the mean of N redraws after one to warm up. */
#include "draw.h"
#include "kbd.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

int main(int argc, char **argv)
{
	int n = argc > 1 ? atoi(argv[1]) : 50;
	ui_init("fonts/Antonio-VF.ttf", "assets/emblem.png");
	cairo_surface_t *cs = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 768, 1024);
	struct ui_layout l = { 0 };
	struct ui_status st = { .bat_pct = 87, .wifi_up = 1, .wifi_dbm = -55 };
	snprintf(st.clock, sizeof st.clock, "10:15");
	snprintf(st.date, sizeof st.date, "18.12.2026");
	struct ui_tabs none = { 0 };
	ui_layout(&l, 768, 1024);
	struct kbd_layout k;
	kbd_layout(&k, l.content_w, l.s, KBD_FULL, 0);
	double t[3] = { 0 };
	for (int i = 0; i <= n; i++) {
		cairo_t *cr = cairo_create(cs);
		double t0 = now();
		ui_draw(cr, &l, &st, &none, -1, 0, 0);
		double t1 = now();
		kbd_draw(cr, &k, l.content_x, 1024 - k.h, l.s, KBD_FULL, -1, 0);
		double t2 = now();
		cairo_surface_flush(cs);
		cairo_destroy(cr);
		if (i) {	/* the first warms the caches up */
			t[0] += t1 - t0;
			t[1] += t2 - t1;
		}
	}
	printf("frame %.2f ms, keyboard %.2f ms (mean of %d)\n", t[0] / n, t[1] / n, n);
	return 0;
}
