/* panel.h -- what the panels (files, sys, net, pwr) have in common: a
 * maximised xdg window drawn with the frame's code, touch and the pointer,
 * a content that scrolls with a fling, a long press, a tick, and commands
 * run without blocking (docs/panels.md).
 *
 * A panel fills in struct panel_ops and calls panel_main().  It draws the
 * whole window each time (draw); a finger goes down (press), maybe stays
 * (hold), maybe drags -- then the content scrolls and the press is
 * cancelled -- and comes up (release, tap = it neither dragged nor held). */
#ifndef PANEL_H
#define PANEL_H

#include "draw.h"

#include <stdint.h>

#define PANEL_ROW  64	/* a row of a list (Parhi et al. 2006) */
#define PANEL_GAP   6
#define PANEL_SLOP 10	/* a finger moving less than this still taps */
#define PANEL_HOLD 500	/* ms: a long press */

struct panel_ops {
	const char *app_id, *title;
	void (*draw)(cairo_t *cr, int w, int h);
	void (*press)(int x, int y);
	void (*release)(int x, int y, int tap);
	void (*hold)(int x, int y);		/* optional */
	void (*motion)(int x, int y);		/* optional: down, not scrolling */
	void (*cancel)(void);			/* optional: a drag took the press */
	int (*drags)(int x, int y);		/* optional: may a drag from here scroll */
	double (*scroll_max)(void);		/* optional: how far the content scrolls */
	void (*tick)(void);			/* optional, every tick_ms */
	int tick_ms;
	/* optional: typing, while panel_text_focus is on -- text (UTF-8) or,
	 * with text NULL, a key that is not text (an xkb keysym: BackSpace,
	 * Return, Escape, ...) */
	void (*key)(const char *text, uint32_t sym);
};

extern double panel_scroll;	/* how far the content is scrolled, px */

int panel_main(const struct panel_ops *ops, int argc, char **argv);
void panel_dirty(void);
void panel_quit(void);
int panel_w(void);
int panel_h(void);
int panel_pressed(void);	/* a finger (or the button) is down */
void panel_scroll_clamp(void);
void panel_scroll_to(double y);	/* and the fling stops */
void panel_set_title(const char *title);

/* A text field has the focus (on) or not: the frame's keyboard comes up
 * for it (text-input-v3), and what is typed goes to ops->key. */
void panel_text_focus(int on, int password);

/* The status line: a panel draws it with panel_draw_status (it returns the
 * height it took, 0 when there is nothing to say). */
void panel_say(int alarm, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
int panel_status_h(void);
void panel_draw_status(cairo_t *cr);

/* Start CMD (sh -c, $1 = ARG if given) on its own, in DIR if given. */
int panel_spawn(const char *cmd, const char *arg, const char *dir);
/* Run CMD (sh -c) and hand its output and exit status to DONE when it
 * ends; the panel goes on meanwhile.  At most 8 at a time. */
int panel_command(const char *cmd, void (*done)(const char *out, int status, void *data), void *data);

/* drawing */
void panel_rgb(cairo_t *cr, unsigned c);
/* a plate with a label: state 0 normal, 1 pressed, 2 lit (the accent), 3 off */
void panel_button(cairo_t *cr, int x, int y, int w, int h, const char *label, int state);
/* a plate with the hazard stripe, for what destroys or switches off */
void panel_hazard(cairo_t *cr, int x, int y, int w, int h, const char *label, int pressed);
/* a gauge: a bar FRAC full, in colour C */
void panel_bar(cairo_t *cr, int x, int y, int w, int h, double frac, unsigned c);
/* where in a list: a thin bar at the right, when it scrolls */
void panel_scrollbar(cairo_t *cr, int x, int y, int h, double content_h);
/* Tap targets, as drawn: a panel adds them while it draws (they are
 * forgotten at the start of each draw) and finds them on a press. */
void panel_hit(int id, int x, int y, int w, int h);
int panel_hit_at(int x, int y);		/* -1: none */
int panel_hit_rect(int id, int *x, int *y, int *w, int *h);

/* is (x,y) in the rectangle */
static inline int panel_in(int x, int y, int rx, int ry, int rw, int rh)
{
	return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

#endif
