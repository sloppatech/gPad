/* kbd.c -- the on-screen keyboard, laid out for a shell: the strip of keys
 * a terminal needs (Esc, Tab, Ctrl, Alt, the pipe and tilde, the arrows) is
 * the top row, and stays when the keyboard folds; the letters fold away
 * under it, giving the terminal its lines back.  Keys about 10 mm across
 * (Parhi et al. 2006) at the iPad mini's 6.4 px a mm. */
#include "kbd.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

struct keydef {
	const char *label;
	double units;		/* width, in key units */
	int kind;
};

#define END { NULL, 0, 0 }
static const struct keydef ROWS[][12] = {
	/* the shell strip: survives the fold */
	{ { "ESC", 1, 2 }, { "TAB", 1, 2 }, { "CTRL", 1, 2 }, { "ALT", 1, 2 }, { "|", 1, 2 },
	  { "~", 1, 2 }, { "\u2190", 1, 2 }, { "\u2193", 1, 2 }, { "\u2191", 1, 2 }, { "\u2192", 1, 2 }, END },
	{ { "1", 1, 0 }, { "2", 1, 0 }, { "3", 1, 0 }, { "4", 1, 0 }, { "5", 1, 0 },
	  { "6", 1, 0 }, { "7", 1, 0 }, { "8", 1, 0 }, { "9", 1, 0 }, { "0", 1, 0 }, END },
	{ { "q", 1, 0 }, { "w", 1, 0 }, { "e", 1, 0 }, { "r", 1, 0 }, { "t", 1, 0 },
	  { "y", 1, 0 }, { "u", 1, 0 }, { "i", 1, 0 }, { "o", 1, 0 }, { "p", 1, 0 }, END },
	{ { "a", 1, 0 }, { "s", 1, 0 }, { "d", 1, 0 }, { "f", 1, 0 }, { "g", 1, 0 },
	  { "h", 1, 0 }, { "j", 1, 0 }, { "k", 1, 0 }, { "l", 1, 0 }, { "-", 1, 0 }, END },
	{ { "\u21e7", 1.5, 1 }, { "z", 1, 0 }, { "x", 1, 0 }, { "c", 1, 0 }, { "v", 1, 0 },
	  { "b", 1, 0 }, { "n", 1, 0 }, { "m", 1, 0 }, { "\u232b", 1.5, 1 }, END },
	{ { "SYM", 1.5, 1 }, { "FN", 1, 1 }, { "/", 1, 0 }, { "", 3, 0 }, { ".", 1, 0 }, { "\u23ce", 2.5, 3 }, END },
};
/* SYM: the same strip, digits, then the symbols a shell wants */
static const struct keydef SYMS[][12] = {
	{ { "ESC", 1, 2 }, { "TAB", 1, 2 }, { "CTRL", 1, 2 }, { "ALT", 1, 2 }, { "|", 1, 2 },
	  { "~", 1, 2 }, { "\u2190", 1, 2 }, { "\u2193", 1, 2 }, { "\u2191", 1, 2 }, { "\u2192", 1, 2 }, END },
	{ { "1", 1, 0 }, { "2", 1, 0 }, { "3", 1, 0 }, { "4", 1, 0 }, { "5", 1, 0 },
	  { "6", 1, 0 }, { "7", 1, 0 }, { "8", 1, 0 }, { "9", 1, 0 }, { "0", 1, 0 }, END },
	{ { "!", 1, 0 }, { "@", 1, 0 }, { "#", 1, 0 }, { "$", 1, 0 }, { "%", 1, 0 },
	  { "^", 1, 0 }, { "&", 1, 0 }, { "*", 1, 0 }, { "(", 1, 0 }, { ")", 1, 0 }, END },
	{ { "[", 1, 0 }, { "]", 1, 0 }, { "{", 1, 0 }, { "}", 1, 0 }, { "<", 1, 0 },
	  { ">", 1, 0 }, { "=", 1, 0 }, { "+", 1, 0 }, { "_", 1, 0 }, { "\\", 1, 0 }, END },
	{ { "'", 1, 0 }, { "\"", 1, 0 }, { "`", 1, 0 }, { ":", 1, 0 }, { ";", 1, 0 },
	  { "?", 1, 0 }, { ",", 1, 0 }, { "\u232b", 3, 1 }, END },
	{ { "ABC", 1.5, 1 }, { "FN", 1, 1 }, { "/", 1, 0 }, { "", 3, 0 }, { ".", 1, 0 }, { "\u23ce", 2.5, 3 }, END },
};
#define N_ROWS (int)(sizeof ROWS / sizeof ROWS[0])

/* FN: the second legend of a key, printed in its corner.  The F-keys on
 * the letter row, which both orientations have (landscape drops digits). */
static const struct { const char *label, *fn; } FN[] = {
	{ "q", "F1" }, { "w", "F2" }, { "e", "F3" }, { "r", "F4" }, { "t", "F5" },
	{ "y", "F6" }, { "u", "F7" }, { "i", "F8" }, { "o", "F9" }, { "p", "F10" },
	{ "a", "F11" }, { "s", "F12" },
	/* groups, a blank key between them: the clipboard, the terminal's
	 * font, the screen's brightness */
	{ "d", "COPY" }, { "f", "PASTE" }, { "h", "A\u2212" }, { "j", "A+" },
	{ "l", "\u263c\u2212" }, { "-", "\u263c+" },
	/* the shell's most used Ctrl keys, one tap each */
	{ "z", "^C" }, { "x", "^D" }, { "c", "^Z" }, { "v", "^R" }, { "b", "^L" },
	{ "n", "^A" }, { "m", "^E" },
	{ "|", "INS" }, { "~", "PRTSC" },
	/* the bottom row: the screen and foot's search and link hints; the
	 * Enter key's place stays blank (a stray tap there does nothing) */
	{ "SYM", "ROTATE" }, { "/", "FIND" }, { "", "SCREEN OFF" }, { ".", "URL" },
	{ "\u2191", "PGUP" }, { "\u2193", "PGDN" }, { "\u2190", "HOME" }, { "\u2192", "END" },
	{ "\u232b", "DEL" },
};

const char *kbd_fn(const char *label)
{
	for (unsigned i = 0; i < sizeof FN / sizeof FN[0]; i++)
		if (!strcmp(label, FN[i].label))
			return FN[i].fn;
	return NULL;
}

int kbd_fn_live(const char *label)
{
	static const char *const LIVE[] = { "ESC", "TAB", "CTRL", "ALT", "\u21e7", "FN" };
	for (unsigned i = 0; i < sizeof LIVE / sizeof LIVE[0]; i++)
		if (!strcmp(label, LIVE[i]))
			return 1;
	return kbd_fn(label) != NULL;
}

void kbd_layout(struct kbd_layout *k, int w, double s, enum kbd_fold fold, int layer)
{
	const struct keydef (*tab)[12] = layer ? SYMS : ROWS;
	memset(k, 0, sizeof(*k));
	k->w = w;
	if (fold == KBD_HIDDEN)
		return;
	int pad = (int)lround(6 * s), gap = (int)lround(5 * s);
	/* landscape: the keys are wide (13 mm), so they can be lower, and the
	 * number row goes to SYM -- the terminal keeps its lines */
	int wide = w / s > 800;
	int kh = (int)lround((wide ? 46 : 56) * s);	/* 7.2 / 8.8 mm */
	k->grip_h = (int)lround(44 * s);
	k->fold_w = (int)lround(120 * s);
	k->fold_x = w - pad - k->fold_w;
	double unit = (w - 2 * pad - 9 * gap) / 10.0;
	int rows = fold == KBD_STRIP ? 1 : N_ROWS;
	int y = k->grip_h;
	for (int r = 0; r < rows; r++) {
		if (wide && r == 1 && !layer)
			continue;	/* the number row: on SYM */
		if (wide && r == 4 && layer)
			continue;	/* SYM in landscape: digits instead of the quotes row */
		double x = pad;
		for (int i = 0; tab[r][i].label && k->n < KBD_KEYS_MAX; i++) {
			const struct keydef *d = &tab[r][i];
			double kw = d->units * unit + (d->units - 1) * gap;
			struct kbd_key *key = &k->key[k->n++];
			key->label = d->label;
			key->x = (int)lround(x);
			key->y = y;
			key->w = (int)lround(kw);
			key->h = kh;
			key->kind = d->kind;
			x += kw + gap;
		}
		y += kh + gap;
	}
	k->h = y - gap + pad;
}

static void rgb(cairo_t *cr, unsigned c)
{
	cairo_set_source_rgb(cr, (c >> 16 & 0xff) / 255.0, (c >> 8 & 0xff) / 255.0, (c & 0xff) / 255.0);
}

int kbd_hit(const struct kbd_layout *k, int x, int y)
{
	if (y < 0 || x < 0 || x >= k->w || y >= k->h)
		return KBD_HIT_NONE;
	if (y < k->grip_h)
		return KBD_HIT_FOLD;	/* the whole grip bar folds: a big target */
	/* the nearest key in the row: the gaps go to a key, as in the frame */
	int best = KBD_HIT_NONE, bd = 1 << 30;
	for (int i = 0; i < k->n; i++) {
		const struct kbd_key *key = &k->key[i];
		if (y < key->y - 3 || y >= key->y + key->h + 3)
			continue;
		int d = x < key->x ? key->x - x : x >= key->x + key->w ? x - key->x - key->w + 1 : 0;
		if (d < bd) {
			bd = d;
			best = i;
		}
	}
	return best;
}

static int latched(const struct kbd_key *key, int mods)
{
	return ((mods & KBD_MOD_SHIFT) && !strcmp(key->label, "\u21e7")) ||
	       ((mods & KBD_MOD_CTRL) && !strcmp(key->label, "CTRL")) ||
	       ((mods & KBD_MOD_ALT) && !strcmp(key->label, "ALT")) ||
	       ((mods & KBD_MOD_FN) && !strcmp(key->label, "FN"));
}

void kbd_draw(cairo_t *cr, const struct kbd_layout *k, double x0, double y0, double s,
	      enum kbd_fold fold, int pressed, int mods)
{
	if (fold == KBD_HIDDEN)
		return;
	unsigned bg = ui_theme_color(UI_C_BG), panel = ui_theme_color(UI_C_PANEL);
	unsigned hi = ui_theme_color(UI_C_PANEL_HI), line = ui_theme_color(UI_C_LINE);
	unsigned text = ui_theme_color(UI_C_TEXT), dim = ui_theme_color(UI_C_DIM);
	unsigned acc = ui_theme_color(UI_C_ACCENT);

	cairo_save(cr);
	cairo_translate(cr, x0, y0);
	rgb(cr, bg);
	cairo_rectangle(cr, 0, 0, k->w, k->h);
	cairo_fill(cr);

	/* the grip bar: its label, grip ridges, the fold control */
	rgb(cr, line);
	cairo_rectangle(cr, 0, 0, k->w, 2 * s);
	cairo_fill(cr);
	ui_text(cr, NULL, "05 KBD", 15 * s, 0, 10 * s, 12 * s, 0, dim);
	for (int i = 0; i < 3; i++) {
		rgb(cr, line);
		cairo_rectangle(cr, k->w / 2.0 - 30 * s, (14 + 7 * i) * s, 60 * s, 3 * s);
		cairo_fill(cr);
	}
	rgb(cr, hi);
	cairo_rectangle(cr, k->fold_x, 6 * s, k->fold_w, k->grip_h - 10 * s);
	cairo_fill(cr);
	ui_text(cr, NULL, fold == KBD_FULL ? "FOLD \u25be" : "UNFOLD \u25b4", 17 * s, 1,
		k->fold_x + k->fold_w / 2.0, 11 * s, 2, acc);

	for (int i = 0; i < k->n; i++) {
		const struct kbd_key *key = &k->key[i];
		int lit = i == pressed || latched(key, mods);
		int locked = latched(key, mods >> 8);
		if ((mods & KBD_MOD_FN) && !kbd_fn_live(key->label)) {
			/* the FN view: a key with no FN meaning is a blank plate */
			rgb(cr, i == pressed ? line : panel);
			cairo_rectangle(cr, key->x, key->y, key->w, key->h);
			cairo_fill(cr);
			continue;
		}
		unsigned face = lit ? acc : key->kind == 0 ? panel : hi;
		unsigned fg = lit ? bg : key->kind == 2 ? acc : key->kind == 1 ? dim : text;
		if (key->kind == 3 && !lit) {
			face = acc;
			fg = bg;
		}
		rgb(cr, face);
		double c = 6 * s;	/* a cut corner, bottom right: the frame's plates */
		cairo_move_to(cr, key->x, key->y);
		cairo_line_to(cr, key->x + key->w, key->y);
		cairo_line_to(cr, key->x + key->w, key->y + key->h - c);
		cairo_line_to(cr, key->x + key->w - c, key->y + key->h);
		cairo_line_to(cr, key->x, key->y + key->h);
		cairo_close_path(cr);
		cairo_fill(cr);
		if (locked) {	/* locked: a bar under the legend */
			rgb(cr, bg);
			cairo_rectangle(cr, key->x + key->w * 0.3, key->y + key->h - 9 * s,
					key->w * 0.4, 3 * s);
			cairo_fill(cr);
		}
		const char *fn = kbd_fn(key->label);
		if ((mods & KBD_MOD_FN) && fn) {
			/* FN latched: the second legend is the key */
			ui_text(cr, NULL, fn, 19 * s, 1, key->x + key->w / 2.0,
				key->y + key->h / 2.0 - 14 * s, 2, lit ? bg : acc);
			continue;
		}
		if (fn && key->kind == 2)	/* the strip's second legends, small, top left */
			ui_text(cr, NULL, fn, 11 * s, 1, key->x + 5 * s, key->y + 3 * s, 0,
				lit ? bg : dim);
		int word = strlen(key->label) > 3 || (key->label[0] >= 'A' && key->label[0] <= 'Z');
		if (word)
			ui_text(cr, NULL, key->label, 17 * s, 1, key->x + key->w / 2.0,
				key->y + key->h / 2.0 - 13 * s, 2, fg);
		else {
			char up[8];
			snprintf(up, sizeof up, "%s", key->label);
			if ((mods & KBD_MOD_SHIFT) && up[0] >= 'a' && up[0] <= 'z' && !up[1])
				up[0] -= 32;
			ui_text(cr, "Noto Sans Mono", up, 24 * s, 0, key->x + key->w / 2.0,
				key->y + key->h / 2.0 - 17 * s, 2, fg);
		}
	}
	cairo_restore(cr);
}
