/* kbd.h -- the on-screen keyboard's layout and drawing: full, folded to
 * the shell strip, or hidden.  Shared by the preview and (later) the
 * keyboard itself. */
#ifndef UI_KBD_H
#define UI_KBD_H

#include "draw.h"

enum kbd_fold { KBD_FULL, KBD_STRIP, KBD_HIDDEN };

#define KBD_KEYS_MAX 80

struct kbd_key {
	const char *label;	/* what the key shows */
	int x, y, w, h;		/* in the keyboard's own coordinates */
	int kind;		/* 0 letter, 1 modifier/function, 2 shell strip, 3 enter */
};

struct kbd_layout {
	int w, h;		/* the keyboard's size in this fold */
	int grip_h;		/* the grip bar across the top */
	int fold_x, fold_w;	/* the fold control in the grip bar */
	int n;
	struct kbd_key key[KBD_KEYS_MAX];
};

/* The latched modifiers (one-shot: they apply to the next key) */
#define KBD_MOD_SHIFT 1
#define KBD_MOD_CTRL  2
#define KBD_MOD_ALT   4
#define KBD_MOD_FN    8	/* the second legends: F-keys, paging, Del */

/* A key's FN legend ("F1", "PGUP", ...), or NULL */
const char *kbd_fn(const char *label);
/* Whether a key works in the FN view (an FN legend, or a modifier) */
int kbd_fn_live(const char *label);

/* Lay the keyboard out for a width w, scale s, in a fold; layer 0 the
 * letters, 1 the symbols (SYM). */
void kbd_layout(struct kbd_layout *k, int w, double s, enum kbd_fold fold, int layer);
/* Draw it with its top-left corner at (x, y): pressed a key's index or -1,
 * mods the latched modifiers (their keys lit, letters in capitals). */
void kbd_draw(cairo_t *cr, const struct kbd_layout *k, double x, double y, double s,
	      enum kbd_fold fold, int pressed, int mods);
/* What is at (x, y), in the keyboard's coordinates: a key's index,
 * KBD_HIT_FOLD (the fold control or the grip bar), or KBD_HIT_NONE. */
#define KBD_HIT_NONE -1
#define KBD_HIT_FOLD -2
int kbd_hit(const struct kbd_layout *k, int x, int y);

#endif
