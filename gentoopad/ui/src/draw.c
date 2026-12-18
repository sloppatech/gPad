/* draw.c -- the frame: an industrial "dark cockpit".  A slim rail of
 * function buttons on the left, one top bar with the windows' tabs and the
 * clock, a bracketed content area for the windows.  Colour says state, not
 * decoration (ISA-101's high-performance HMI, Airbus's dark cockpit):
 * graphite at rest, the accent for what is active, amber for attention,
 * red for alarms.  Status sits on the control it belongs to (the battery
 * on POWER, the link on NET) and stays quiet while all is well.
 * cairo + pango only. */
#include "draw.h"

#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <fontconfig/fontconfig.h>
#include <pango/pangocairo.h>

/* ---------------------------------------------------------------- palette */
struct rgb { double r, g, b; };
#define HEX(x) { ((x) >> 16 & 0xff) / 255.0, ((x) >> 8 & 0xff) / 255.0, ((x) & 0xff) / 255.0 }

struct theme {
	unsigned bg, panel, panel_hi, line, text, dim, accent, attn, alarm, ok;
	unsigned tick[UI_BTN_COUNT];	/* each function's mark on its button */
	int scanlines;
};

static const struct theme THEMES[UI_THEME_COUNT] = {
	/* Teenage Engineering graphite: neutral, one accent */
	[UI_THEME_GRAPHITE] = {
		.bg = 0x0e0f11, .panel = 0x1c1f23, .panel_hi = 0x2a2e33, .line = 0x3b4047,
		.text = 0xe6e1d8, .dim = 0x7d838b, .accent = 0xff7a1a,
		.attn = 0xffb000, .alarm = 0xff3b2f, .ok = 0x8fcf3c,
		.tick = { 0xff7a1a, 0xe8c39e, 0x9aa6b0, 0xffb347, 0xc4441f, 0xff3b2f },
	},
	/* Nostromo amber phosphor: monochrome, scanlines */
	[UI_THEME_PHOSPHOR] = {
		.bg = 0x070502, .panel = 0x1a1207, .panel_hi = 0x2a1c0a, .line = 0x4a3212,
		.text = 0xffb347, .dim = 0x9a6a2a, .accent = 0xff7a1a,
		.attn = 0xffe14d, .alarm = 0xff3b2f, .ok = 0xffb347,
		.tick = { 0x9a6a2a, 0x9a6a2a, 0x9a6a2a, 0x9a6a2a, 0x9a6a2a, 0x9a6a2a },
		.scanlines = 1,
	},
};
static const struct theme *T = &THEMES[UI_THEME_GRAPHITE];

void ui_set_theme(enum ui_theme t)
{
	if (t >= 0 && t < UI_THEME_COUNT)
		T = &THEMES[t];
}

unsigned ui_theme_color(int which)
{
	switch (which) {
	case UI_C_BG: return T->bg;
	case UI_C_TEXT: return T->text;
	case UI_C_DIM: return T->dim;
	case UI_C_ACCENT: return T->accent;
	case UI_C_OK: return T->ok;
	case UI_C_PANEL: return T->panel;
	case UI_C_PANEL_HI: return T->panel_hi;
	case UI_C_LINE: return T->line;
	case UI_C_ATTN: return T->attn;
	default: return T->alarm;
	}
}

static void set(cairo_t *cr, unsigned c)
{
	struct rgb v = HEX(c);
	cairo_set_source_rgb(cr, v.r, v.g, v.b);
}
static void seta(cairo_t *cr, unsigned c, double a)
{
	struct rgb v = HEX(c);
	cairo_set_source_rgba(cr, v.r, v.g, v.b, a);
}

static const struct { const char *code, *name; } BUTTONS[UI_BTN_COUNT] = {
	[UI_BTN_TERMINAL] = { "01", "TRM" },
	[UI_BTN_FILES]    = { "02", "FS" },
	[UI_BTN_SYSTEM]   = { "03", "SYS" },
	[UI_BTN_WIFI]     = { "04", "NET" },
	[UI_BTN_KEYBOARD] = { "05", "KBD" },
	[UI_BTN_POWER]    = { "06", "PWR" },
};

/* ------------------------------------------------------------- resources */
static cairo_surface_t *emblem;

int ui_init(const char *font_file, const char *emblem_png)
{
	int ok = 0;
	if (font_file && !FcConfigAppFontAddFile(NULL, (const FcChar8 *)font_file)) {
		fprintf(stderr, "ui: cannot load the font %s\n", font_file);
		ok = -1;
	}
	if (emblem_png) {
		emblem = cairo_image_surface_create_from_png(emblem_png);
		if (cairo_surface_status(emblem) != CAIRO_STATUS_SUCCESS) {
			fprintf(stderr, "ui: cannot load the emblem %s\n", emblem_png);
			cairo_surface_destroy(emblem);
			emblem = NULL;
			ok = -1;
		}
	}
	return ok;
}

/* ----------------------------------------------------------------- layout */
void ui_layout(struct ui_layout *l, int w, int h)
{
	/* sized for the iPad mini's 768 x 1024 at 163 ppi (6.4 px a mm),
	 * scaled by the shorter side so a turned screen keeps its sizes */
	double s = (w < h ? w : h) / 768.0;
	int n_tabs = l->n_tabs, folded = l->rail_folded, scroll = l->tabs_scroll;
	memset(l, 0, sizeof(*l));
	l->tabs_scroll = scroll;
	l->w = w;
	l->h = h;
	l->s = s;
	l->rail_folded = folded;
	l->corner_w = (int)lround(84 * s);	/* 13 mm */
	l->rail_w = folded ? (int)lround(12 * s) : l->corner_w;
	l->top_h = (int)lround(60 * s);		/* 9.4 mm: a finger's target */
	l->gap = (int)lround(6 * s);
	l->mark_h = l->top_h;

	/* the rail: the corner block (the emblem), then the six buttons */
	int y0 = l->top_h + l->gap;
	int bh = (h - y0 - (UI_BTN_COUNT - 1) * l->gap) / UI_BTN_COUNT;
	for (int i = 0; i < UI_BTN_COUNT; i++) {
		l->btn[i].x = 0;
		l->btn[i].y = y0 + i * (bh + l->gap);
		l->btn[i].w = l->rail_w;
		l->btn[i].h = bh;
	}
	/* the top bar: tabs, then the clock at the right */
	l->clock_x = w - (int)lround(104 * s);
	l->tabs_x = l->corner_w + l->gap;
	l->tabs_y = 0;
	l->tabs_h = l->top_h;
	l->tabs_w = l->clock_x - l->gap - l->tabs_x;
	/* the content: everything else, bracketed; windows just inside */
	l->content_x = l->rail_w + l->gap;
	l->content_y = l->top_h + l->gap;
	l->content_w = w - l->content_x;
	l->content_h = h - l->content_y;
	int in = (int)lround(4 * s);
	l->win_x = l->content_x + in;
	l->win_y = l->content_y + in;
	l->win_w = l->content_w - 2 * in;
	l->win_h = l->content_h - 2 * in;
	ui_layout_tabs(l, n_tabs);
}

void ui_layout_reserve_bottom(struct ui_layout *l, int px)
{
	if (px <= 0)
		return;
	int in = l->win_y - l->content_y;
	l->content_h = l->h - l->content_y - px - l->gap;
	l->win_h = l->content_h - 2 * in;
}

void ui_layout_tabs(struct ui_layout *l, int n)
{
	int tw = (int)lround(150 * l->s), cw = (int)lround(56 * l->s);
	if (n > UI_TABS_MAX)
		n = UI_TABS_MAX;
	l->n_tabs = n;
	l->tabs_len = n ? n * (tw + l->gap) - l->gap : 0;
	int max = l->tabs_len - l->tabs_w;
	if (l->tabs_scroll > max)
		l->tabs_scroll = max;
	if (l->tabs_scroll < 0)
		l->tabs_scroll = 0;
	/* all of them along the strip; what lies past its ends is clipped */
	int x = l->tabs_x - l->tabs_scroll;
	for (int i = 0; i < n; i++) {
		l->tab[i].x = x;
		l->tab[i].w = tw;
		l->tab[i].close_x = x + tw - cw;
		x += tw + l->gap;
	}
}

/* Taps land off their aim (Holz & Baudisch 2010, Henze et al. 2011): the
 * gaps between targets are shared out, half to each side, so no tap falls
 * between two of them. */
int ui_hit(const struct ui_layout *l, int x, int y)
{
	int half = (l->gap + 1) / 2;
	if (x >= 0 && x < l->corner_w + half && y >= 0 && y < l->top_h + half)
		return UI_HIT_CORNER;
	if (!l->rail_folded && x >= 0 && x < l->rail_w + half)
		for (int i = 0; i < UI_BTN_COUNT; i++)
			if (y >= l->btn[i].y - half && y < l->btn[i].y + l->btn[i].h + half)
				return i;
	if (y >= 0 && y < l->tabs_h + half && x >= l->tabs_x && x < l->tabs_x + l->tabs_w)
		for (int i = 0; i < l->n_tabs; i++)
			if (x >= l->tab[i].x - half && x < l->tab[i].x + l->tab[i].w + half)
				return x >= l->tab[i].close_x ? UI_HIT_CLOSE(i) : UI_HIT_TAB(i);
	return UI_BTN_NONE;
}

/* ------------------------------------------------------------------- text */
enum { AL_LEFT, AL_RIGHT, AL_CENTER };

/* (x, y): the top of the line at the alignment point.  Returns the width. */
/* Shaped text, kept: the same label in the same font is laid out once (on
 * the A5 a layout made afresh for every label of every redraw was most of
 * a key press).  One Pango context for all of them; the cache is emptied
 * when it is full (the clock and the gauges make new strings slowly). */
#define TEXT_CACHE 512
static struct cached_text {
	char *family, *s;
	int px100, weight, w;
	PangoLayout *lay;
} text_cache[TEXT_CACHE];
static int text_cached;
static PangoContext *text_ctx;

static const struct cached_text *text_layout(const char *family, const char *s, double px, int weight)
{
	if (!family)
		family = "Antonio";
	int px100 = (int)lround(px * 100);
	unsigned h = 5381;
	for (const char *p = s; *p; p++)
		h = h * 33 + (unsigned char)*p;
	h = (h * 33 + (unsigned)px100) * 33 + (unsigned)weight;
	for (const char *p = family; *p; p++)
		h = h * 33 + (unsigned char)*p;
	/* open addressing: the slot, or the next ones */
	for (unsigned i = 0; i < TEXT_CACHE; i++) {
		struct cached_text *t = &text_cache[(h + i) % TEXT_CACHE];
		if (!t->lay)
			break;
		if (t->px100 == px100 && t->weight == weight && !strcmp(t->s, s) && !strcmp(t->family, family))
			return t;
	}
	if (text_cached >= TEXT_CACHE * 3 / 4) {	/* full: start again */
		for (int i = 0; i < TEXT_CACHE; i++) {
			struct cached_text *t = &text_cache[i];
			if (t->lay) {
				g_object_unref(t->lay);
				free(t->s);
				free(t->family);
			}
			memset(t, 0, sizeof *t);
		}
		text_cached = 0;
	}
	if (!text_ctx)
		text_ctx = pango_font_map_create_context(pango_cairo_font_map_get_default());
	struct cached_text *t = &text_cache[h % TEXT_CACHE];
	for (unsigned i = 0; t->lay; i++)
		t = &text_cache[(h + i) % TEXT_CACHE];
	PangoLayout *lay = pango_layout_new(text_ctx);
	PangoFontDescription *fd = pango_font_description_new();
	pango_font_description_set_family(fd, family);
	pango_font_description_set_weight(fd, weight);
	pango_font_description_set_absolute_size(fd, px * PANGO_SCALE);
	pango_layout_set_font_description(lay, fd);
	pango_layout_set_text(lay, s, -1);
	PangoAttrList *at = pango_attr_list_new();
	pango_attr_list_insert(at, pango_attr_letter_spacing_new((int)(px * 0.08 * PANGO_SCALE)));
	pango_layout_set_attributes(lay, at);
	pango_attr_list_unref(at);
	pango_font_description_free(fd);
	int th;
	pango_layout_get_pixel_size(lay, &t->w, &th);
	t->lay = lay;
	t->s = strdup(s);
	t->family = strdup(family);
	t->px100 = px100;
	t->weight = weight;
	text_cached++;
	return t;
}

static int text_in(cairo_t *cr, const char *family, const char *s, double px, int weight,
		   double x, double y, int align, unsigned c)
{
	const struct cached_text *t = text_layout(family, s, px, weight);
	double dx = align == AL_RIGHT ? -t->w : align == AL_CENTER ? -t->w / 2.0 : 0;
	if (x > -10000) {	/* far off the left: only measuring */
		set(cr, c);
		cairo_move_to(cr, x + dx, y);
		pango_cairo_show_layout(cr, t->lay);
	}
	return t->w;
}

static int text(cairo_t *cr, const char *s, double px, int weight,
		double x, double y, int align, unsigned c)
{
	return text_in(cr, NULL, s, px, weight, x, y, align, c);
}

int ui_text(cairo_t *cr, const char *family, const char *s, double px, int bold,
	    double x, double y, int align, unsigned color)
{
	return text_in(cr, family, s, px, bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL,
		       x, y, align, color);
}

/* ----------------------------------------------------------------- shapes */
/* A panel with its corners cut at 45 degrees: a machined plate.  corners:
 * bit 0 top-left, 1 top-right, 2 bottom-right, 3 bottom-left. */
static void plate(cairo_t *cr, double x, double y, double w, double h, double c, int corners)
{
	double tl = corners & 1 ? c : 0, tr = corners & 2 ? c : 0;
	double br = corners & 4 ? c : 0, bl = corners & 8 ? c : 0;
	cairo_move_to(cr, x + tl, y);
	cairo_line_to(cr, x + w - tr, y);
	cairo_line_to(cr, x + w, y + tr);
	cairo_line_to(cr, x + w, y + h - br);
	cairo_line_to(cr, x + w - br, y + h);
	cairo_line_to(cr, x + bl, y + h);
	cairo_line_to(cr, x, y + h - bl);
	cairo_line_to(cr, x, y + tl);
	cairo_close_path(cr);
}

void ui_plate(cairo_t *cr, double x, double y, double w, double h, double c, int corners)
{
	plate(cr, x, y, w, h, c, corners);
}

static void screw(cairo_t *cr, double x, double y, double r)
{
	set(cr, T->line);
	cairo_arc(cr, x, y, r, 0, 2 * M_PI);
	cairo_fill(cr);
	set(cr, T->bg);
	cairo_set_line_width(cr, r * 0.45);
	cairo_move_to(cr, x - r * 0.6, y - r * 0.6);
	cairo_line_to(cr, x + r * 0.6, y + r * 0.6);
	cairo_stroke(cr);
}

/* The emblem in a colour: its light parts take the colour, alpha a.  Each
 * size and tint is rendered once and kept: scaling and tinting it was most
 * of a full redraw. */
static struct { int size; unsigned c; int a1000; cairo_surface_t *img; } stamps[4];

static void stamp(cairo_t *cr, double cx, double cy, double size, unsigned c, double a)
{
	if (!emblem)
		return;
	int isz = (int)lround(size), a1000 = (int)lround(a * 1000);
	cairo_surface_t *img = NULL;
	for (int i = 0; i < 4 && !img; i++)
		if (stamps[i].img && stamps[i].size == isz && stamps[i].c == c && stamps[i].a1000 == a1000)
			img = stamps[i].img;
	if (!img) {
		double ew = cairo_image_surface_get_width(emblem);
		double eh = cairo_image_surface_get_height(emblem);
		double sc = size / (ew > eh ? ew : eh);
		int w = (int)ceil(ew * sc), h = (int)ceil(eh * sc);
		img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
		cairo_t *ic = cairo_create(img);
		cairo_scale(ic, sc, sc);
		cairo_push_group(ic);
		cairo_set_source_surface(ic, emblem, 0, 0);
		cairo_paint(ic);
		cairo_set_operator(ic, CAIRO_OPERATOR_MULTIPLY);
		set(ic, c);
		cairo_mask_surface(ic, emblem, 0, 0);
		cairo_pop_group_to_source(ic);
		cairo_paint_with_alpha(ic, a);
		cairo_destroy(ic);
		/* the oldest goes */
		if (stamps[3].img)
			cairo_surface_destroy(stamps[3].img);
		memmove(&stamps[1], &stamps[0], 3 * sizeof stamps[0]);
		stamps[0].size = isz;
		stamps[0].c = c;
		stamps[0].a1000 = a1000;
		stamps[0].img = img;
	}
	cairo_set_source_surface(cr, img, round(cx - cairo_image_surface_get_width(img) / 2.0),
				 round(cy - cairo_image_surface_get_height(img) / 2.0));
	cairo_paint(cr);
}

/* Diagonal hazard stripes: for what destroys, never for decoration. */
void ui_hazard(cairo_t *cr, double x, double y, double w, double h)
{
	cairo_save(cr);
	cairo_rectangle(cr, x, y, w, h);
	cairo_clip(cr);
	set(cr, T->attn);
	cairo_paint(cr);
	set(cr, T->bg);
	double step = h * 0.5;
	for (double sx = x - h; sx < x + w + h; sx += 2 * step) {
		cairo_move_to(cr, sx, y + h);
		cairo_line_to(cr, sx + h, y);
		cairo_line_to(cr, sx + h + step, y);
		cairo_line_to(cr, sx + step, y + h);
		cairo_close_path(cr);
	}
	cairo_fill(cr);
	cairo_restore(cr);
}

/* ------------------------------------------------------------ the parts */
/* The corner block: the maker's mark, screwed on. */
static void corner(cairo_t *cr, const struct ui_layout *l, int pressed)
{
	double s = l->s, w = l->corner_w, h = l->top_h;
	set(cr, pressed == UI_HIT_CORNER ? T->panel_hi : T->panel);
	plate(cr, 0, 0, w, h, 12 * s, 4);
	cairo_fill(cr);
	stamp(cr, w / 2, h / 2, h * 0.86, T->accent, 1);
	screw(cr, 7 * s, 7 * s, 3 * s);
	screw(cr, 7 * s, h - 7 * s, 3 * s);
	/* the fold's chevron: which way a tap moves the rail */
	double cx = w - 9 * s, cy = h / 2, d = 5 * s;
	set(cr, T->dim);
	cairo_set_line_width(cr, 2 * s);
	if (l->rail_folded) {		/* > : unfold */
		cairo_move_to(cr, cx - d / 2, cy - d);
		cairo_line_to(cr, cx + d / 2, cy);
		cairo_line_to(cr, cx - d / 2, cy + d);
	} else {			/* < : fold */
		cairo_move_to(cr, cx + d / 2, cy - d);
		cairo_line_to(cr, cx - d / 2, cy);
		cairo_line_to(cr, cx + d / 2, cy + d);
	}
	cairo_stroke(cr);
}

/* The folded rail: a spine of the functions' ticks.  The alarms stay:
 * a lost link or a low battery still lights its tick. */
static void spine(cairo_t *cr, const struct ui_layout *l, const struct ui_status *st)
{
	double s = l->s;
	for (int i = 0; i < UI_BTN_COUNT; i++) {
		double y = l->btn[i].y, h = l->btn[i].h, w = l->rail_w;
		unsigned c = T->panel;
		if (i == UI_BTN_WIFI && !st->wifi_up)
			c = T->alarm;
		if (i == UI_BTN_POWER && st->bat_pct >= 0 && st->bat_pct < 20)
			c = st->bat_pct < 10 ? T->alarm : T->attn;
		set(cr, c);
		cairo_rectangle(cr, 0, y, w, h);
		cairo_fill(cr);
		set(cr, T->tick[i]);
		cairo_rectangle(cr, 0, y, 4 * s, 22 * s);
		cairo_fill(cr);
	}
}

/* The NET button's link: four bars by signal, or OFFLINE in red. */
static void net_gauge(cairo_t *cr, double x, double y, double w, const struct ui_status *st, double s)
{
	if (!st->wifi_up) {
		text(cr, "OFFLINE", 13 * s, PANGO_WEIGHT_BOLD, x, y - 16 * s, AL_LEFT, T->alarm);
		return;
	}
	int bars = st->wifi_dbm == 0 ? 0 : st->wifi_dbm >= -55 ? 4 : st->wifi_dbm >= -65 ? 3 :
		   st->wifi_dbm >= -75 ? 2 : 1;
	double bw = (w - 3 * 3 * s) / 4;
	for (int i = 0; i < 4; i++) {
		double bh = (5 + 4 * i) * s;
		set(cr, i < bars ? (bars <= 1 ? T->attn : T->text) : T->line);
		cairo_rectangle(cr, x + i * (bw + 3 * s), y - bh, bw, bh);
		cairo_fill(cr);
	}
}

/* The POWER button's battery: a fill, amber below 20 %, red below 10 %. */
static void bat_gauge(cairo_t *cr, double x, double y, double w, const struct ui_status *st, double s)
{
	if (st->bat_pct < 0)
		return;
	unsigned c = st->bat_pct < 10 ? T->alarm : st->bat_pct < 20 ? T->attn : T->text;
	double h = 8 * s;
	set(cr, T->line);
	cairo_rectangle(cr, x, y - h, w, h);
	cairo_fill(cr);
	set(cr, c);
	cairo_rectangle(cr, x, y - h, w * st->bat_pct / 100.0, h);
	cairo_fill(cr);
	char b[16];
	snprintf(b, sizeof b, "%d%%%s", st->bat_pct, !strcmp(st->bat_state, "CHG") ? "+" : "");
	text(cr, b, 13 * s, PANGO_WEIGHT_NORMAL, x, y - h - 18 * s, AL_LEFT,
	     c == T->text ? T->dim : c);
}

static void rail(cairo_t *cr, const struct ui_layout *l, const struct ui_status *st, int pressed)
{
	double s = l->s;
	for (int i = 0; i < UI_BTN_COUNT; i++) {
		double x = l->btn[i].x, y = l->btn[i].y, w = l->btn[i].w, h = l->btn[i].h;
		int down = i == pressed;
		set(cr, down ? T->accent : T->panel);
		plate(cr, x, y, w, h, 10 * s, 2 | 4);
		cairo_fill(cr);
		/* the function's tick, top left */
		set(cr, down ? T->bg : T->tick[i]);
		cairo_rectangle(cr, x, y, 4 * s, 22 * s);
		cairo_fill(cr);
		unsigned fg = down ? T->bg : T->text, fg2 = down ? T->bg : T->dim;
		/* the alarm states show on the button itself */
		if (i == UI_BTN_WIFI && !st->wifi_up && !down)
			fg = T->alarm;
		if (i == UI_BTN_POWER && st->bat_pct >= 0 && st->bat_pct < 20 && !down)
			fg = st->bat_pct < 10 ? T->alarm : T->attn;
		text(cr, BUTTONS[i].code, 34 * s, PANGO_WEIGHT_BOLD, x + 12 * s, y + 6 * s, AL_LEFT, fg);
		text(cr, BUTTONS[i].name, 16 * s, PANGO_WEIGHT_NORMAL, x + 12 * s, y + 50 * s, AL_LEFT, fg2);
		double gx = x + 12 * s, gw = w - 24 * s, gy = y + h - 12 * s;
		if (i == UI_BTN_WIFI)
			net_gauge(cr, gx, gy, gw, st, s);
		else if (i == UI_BTN_POWER)
			bat_gauge(cr, gx, gy, gw, st, s);
		else if (i == UI_BTN_SYSTEM) {
			/* quiet unless the machine is busy or short of memory */
			char b[24] = "";
			if (st->mem_total_mb > 0 && st->mem_used_mb * 10 > st->mem_total_mb * 9)
				snprintf(b, sizeof b, "MEM %d%%", st->mem_used_mb * 100 / st->mem_total_mb);
			else if (st->load1 >= 2.0)
				snprintf(b, sizeof b, "LOAD %.1f", st->load1);
			if (b[0])
				text(cr, b, 13 * s, PANGO_WEIGHT_BOLD, gx, gy - 16 * s, AL_LEFT,
				     down ? T->bg : T->attn);
		}
	}
}

static void topbar(cairo_t *cr, const struct ui_layout *l, const struct ui_status *st,
		   const struct ui_tabs *tb, int pressed)
{
	double s = l->s, h = l->top_h;
	/* the rail under the tabs, out to the clock */
	set(cr, T->line);
	cairo_rectangle(cr, l->tabs_x, h - 2 * s, l->clock_x - l->tabs_x - l->gap, 2 * s);
	cairo_fill(cr);
	cairo_save(cr);
	cairo_rectangle(cr, l->tabs_x, 0, l->tabs_w, h);
	cairo_clip(cr);
	for (int i = 0; tb && i < l->n_tabs && i < tb->n; i++) {
		double x = l->tab[i].x, w = l->tab[i].w, cx = l->tab[i].close_x;
		if (x + w < l->tabs_x || x > l->tabs_x + l->tabs_w)
			continue;	/* scrolled out of the strip */
		int act = tb->t[i].active;
		int down = pressed == UI_HIT_TAB(i);
		set(cr, down ? T->text : act ? T->accent : T->panel);
		plate(cr, x, 0, cx - x - 2 * s, h, 10 * s, 1);
		cairo_fill(cr);
		unsigned fg = act || down ? T->bg : T->text;
		char num[8];
		snprintf(num, sizeof num, "%02d", i + 1);
		text(cr, num, 12 * s, PANGO_WEIGHT_NORMAL, x + 10 * s, 5 * s, AL_LEFT,
		     act || down ? T->bg : T->dim);
		text(cr, tb->t[i].label, 28 * s, PANGO_WEIGHT_BOLD, cx - 10 * s, h - 42 * s, AL_RIGHT, fg);
		if (tb->t[i].lifted) {	/* held, to be moved: outlined */
			set(cr, T->attn);
			cairo_set_line_width(cr, 3 * s);
			plate(cr, x + 1.5 * s, 1.5 * s, w - 3 * s, h - 3 * s, 10 * s, 1);
			cairo_stroke(cr);
		}
		/* the close box */
		int cdown = pressed == UI_HIT_CLOSE(i);
		double bw = x + w - cx;
		set(cr, cdown ? T->alarm : act ? T->panel_hi : T->panel);
		plate(cr, cx, 0, bw, h, 10 * s, 2);
		cairo_fill(cr);
		set(cr, cdown ? T->bg : act ? T->accent : T->dim);
		cairo_set_line_width(cr, 3 * s);
		double m = 19 * s;
		cairo_move_to(cr, cx + m, m);
		cairo_line_to(cr, cx + bw - m, h - m);
		cairo_move_to(cr, cx + bw - m, m);
		cairo_line_to(cr, cx + m, h - m);
		cairo_stroke(cr);
	}
	/* more along the strip: its end fades, that side */
	if (l->tabs_len > l->tabs_w) {
		for (int side = 0; side < 2; side++) {
			int more = side ? l->tabs_scroll < l->tabs_len - l->tabs_w : l->tabs_scroll > 0;
			if (!more)
				continue;
			double fw = 36 * s, fx = side ? l->tabs_x + l->tabs_w - fw : l->tabs_x;
			cairo_pattern_t *g = cairo_pattern_create_linear(fx, 0, fx + fw, 0);
			double r = (T->bg >> 16 & 0xff) / 255.0, gg = (T->bg >> 8 & 0xff) / 255.0, b = (T->bg & 0xff) / 255.0;
			cairo_pattern_add_color_stop_rgba(g, 0, r, gg, b, side ? 0 : 1);
			cairo_pattern_add_color_stop_rgba(g, 1, r, gg, b, side ? 1 : 0);
			cairo_set_source(cr, g);
			cairo_rectangle(cr, fx, 0, fw, h);
			cairo_fill(cr);
			cairo_pattern_destroy(g);
			/* how many lie that way */
			int n = 0;
			for (int i = 0; i < l->n_tabs; i++)
				n += side ? l->tab[i].x + l->tab[i].w > l->tabs_x + l->tabs_w
					  : l->tab[i].x < l->tabs_x;
			char c[16];
			snprintf(c, sizeof c, side ? "%d \u203a" : "\u2039 %d", n);
			double cw = 46 * s, ch = 24 * s, cx = side ? l->tabs_x + l->tabs_w - cw : l->tabs_x;
			set(cr, T->bg);
			plate(cr, cx, h - ch - 6 * s, cw, ch, 5 * s, side ? 8 : 4);
			cairo_fill(cr);
			text(cr, c, 16 * s, PANGO_WEIGHT_BOLD, cx + cw / 2, h - ch - 5 * s, AL_CENTER, T->text);
		}
	}
	cairo_restore(cr);
	/* the clock, the date under it */
	set(cr, T->panel);
	plate(cr, l->clock_x, 0, l->w - l->clock_x, h, 12 * s, 8);
	cairo_fill(cr);
	double rx = l->w - 10 * s;
	text(cr, st->clock[0] ? st->clock : "--:--", 30 * s, PANGO_WEIGHT_BOLD, rx, -2 * s, AL_RIGHT, T->text);
	text(cr, st->date, 12 * s, PANGO_WEIGHT_NORMAL, rx, h - 20 * s, AL_RIGHT, T->dim);
}

/* Corner brackets and a hairline round the content area. */
static void brackets(cairo_t *cr, const struct ui_layout *l)
{
	double s = l->s, x = l->content_x, y = l->content_y, w = l->content_w, h = l->content_h;
	double len = 24 * s, t = 3 * s;
	set(cr, T->line);
	cairo_set_line_width(cr, 1);
	cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1);
	cairo_stroke(cr);
	set(cr, T->accent);
	double cx[2] = { x, x + w }, cy[2] = { y, y + h };
	for (int i = 0; i < 2; i++)
		for (int j = 0; j < 2; j++) {
			double dx = i ? -1 : 1, dy = j ? -1 : 1;
			cairo_rectangle(cr, cx[i], cy[j], dx * len, dy * t);
			cairo_rectangle(cr, cx[i], cy[j], dx * t, dy * len);
		}
	cairo_fill(cr);
}

/* Nothing open: the mark, large and faint, and the way to start. */
static void idle(cairo_t *cr, const struct ui_layout *l)
{
	double s = l->s;
	double cx = l->content_x + l->content_w / 2.0, cy = l->content_y + l->content_h * 0.42;
	double size = (l->content_w < l->content_h ? l->content_w : l->content_h) * 0.62;
	stamp(cr, cx, cy, size, T->accent, 0.16);
	double ty = cy + size / 2 + 16 * s;
	text(cr, "NO OPEN CHANNELS", 30 * s, PANGO_WEIGHT_BOLD, cx, ty, AL_CENTER, T->dim);
	text(cr, "01 TRM OPENS A TERMINAL", 15 * s, PANGO_WEIGHT_NORMAL, cx, ty + 44 * s, AL_CENTER, T->line);
}

static void scanlines(cairo_t *cr, const struct ui_layout *l)
{
	seta(cr, 0x000000, 0.22);
	for (int y = 0; y < l->h; y += 3)
		cairo_rectangle(cr, 0, y, l->w, 1);
	cairo_fill(cr);
}

/* What the background surface shows: the fill, the idle screen when no
 * window is open, the phosphor's scanlines.  Everything else visible
 * around the windows is drawn by the edge surfaces above it. */
void ui_draw_background(cairo_t *cr, const struct ui_layout *l, const struct ui_tabs *tb)
{
	set(cr, T->bg);
	cairo_paint(cr);
	if (!tb || !tb->n)
		idle(cr, l);
	if (T->scanlines)
		scanlines(cr, l);
}

/* -------------------------------------------------------------- the frame */
void ui_draw(cairo_t *cr, const struct ui_layout *l, const struct ui_status *st,
	     const struct ui_tabs *tb, int pressed, int ox, int oy)
{
	cairo_save(cr);
	cairo_translate(cr, -ox, -oy);
	set(cr, T->bg);
	cairo_paint(cr);
	corner(cr, l, pressed);
	if (l->rail_folded)
		spine(cr, l, st);
	else
		rail(cr, l, st, pressed);
	topbar(cr, l, st, tb, pressed);
	brackets(cr, l);
	if (!tb || !tb->n)
		idle(cr, l);
	if (T->scanlines)
		scanlines(cr, l);
	cairo_restore(cr);
}
