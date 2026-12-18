/* draw.h -- the frame, drawn with cairo and pango: independent of Wayland,
 * so the same code makes the previews on a PC and the layers on the iPad. */
#ifndef UI_DRAW_H
#define UI_DRAW_H

#include <cairo.h>

/* What the frame shows.  Negative numbers and empty strings mean "n/a". */
struct ui_status {
	int bat_pct;		/* 0..100 */
	char bat_state[16];	/* "CHG", "DIS", "FULL" */
	char ssid[33];
	int wifi_dbm;		/* 0 when unknown */
	int wifi_up;
	double load1;
	int mem_used_mb, mem_total_mb;
	char clock[8];		/* "HH:MM" */
	char date[16];		/* "18.12.2026" */
};

/* The sidebar's buttons, top to bottom. */
enum ui_button {
	UI_BTN_TERMINAL, UI_BTN_FILES, UI_BTN_SYSTEM,
	UI_BTN_WIFI, UI_BTN_KEYBOARD, UI_BTN_POWER,
	UI_BTN_COUNT, UI_BTN_NONE = -1
};

/* The open windows, as tabs above the content area. */
#define UI_TABS_MAX 32
struct ui_tab {
	char label[24];		/* "TRM", "FS", ... */
	int active;
	int lifted;		/* held to be moved along the strip */
};
struct ui_tabs {
	int n;
	struct ui_tab t[UI_TABS_MAX];
};

/* What ui_hit() finds: a button (enum ui_button), a tab, a tab's close box */
#define UI_HIT_TAB(i)    (100 + (i))
#define UI_HIT_CLOSE(i)  (200 + (i))
#define UI_HIT_IS_TAB(h)   ((h) >= 100 && (h) < 100 + UI_TABS_MAX)
#define UI_HIT_IS_CLOSE(h) ((h) >= 200 && (h) < 200 + UI_TABS_MAX)
#define UI_HIT_CORNER    300

/* Where everything is, for a screen of w x h (computed by ui_layout()). */
struct ui_layout {
	int w, h;
	double s;		/* scale: the shorter side / 768 */
	int rail_folded;	/* set before ui_layout: the rail down to its spine */
	int corner_w;		/* the corner block (the emblem: folds the rail) */
	int rail_w;		/* the left rail, or its spine */
	int top_h;		/* the top bar: tabs, clock */
	int gap;
	int mark_h;		/* the emblem at the rail's top */
	struct { int x, y, w, h; } btn[UI_BTN_COUNT];
	/* the tab strip (in the top bar), each tab with its close box */
	int tabs_x, tabs_y, tabs_w, tabs_h;
	int n_tabs;
	struct { int x, w, close_x; } tab[UI_TABS_MAX];
	/* the strip scrolls when the tabs do not fit: tabs_scroll px along it
	 * (set before ui_layout, kept in 0..tabs_len - tabs_w) */
	int tabs_scroll, tabs_len;
	int clock_x;		/* where the clock starts (the tabs end before it) */
	/* the bracketed content area, and the windows inside it (the
	 * compositor's margins: gentoopad-ui --margins) */
	int content_x, content_y, content_w, content_h;
	int win_x, win_y, win_w, win_h;
};

/* The looks: one layout, two palettes. */
enum ui_theme { UI_THEME_GRAPHITE, UI_THEME_PHOSPHOR, UI_THEME_COUNT };

int ui_init(const char *font_file, const char *emblem_png);
void ui_set_theme(enum ui_theme t);
/* The theme's colours, 0xRRGGBB (for the keyboard, mock-ups, foot's config) */
enum ui_color {
	UI_C_BG, UI_C_TEXT, UI_C_DIM, UI_C_ACCENT, UI_C_OK, UI_C_ALARM,
	UI_C_PANEL, UI_C_PANEL_HI, UI_C_LINE, UI_C_ATTN,
};
unsigned ui_theme_color(int which);
/* Text in the frame's manner: family NULL for Antonio; (x, y) the top of the
 * line at the alignment point (0 left, 1 right, 2 centre).  Returns its width. */
int ui_text(cairo_t *cr, const char *family, const char *s, double px, int bold,
	    double x, double y, int align, unsigned color);
/* The frame's machined plate: a path (fill it), corners cut at 45 degrees
 * (bit 0 top-left, 1 top-right, 2 bottom-right, 3 bottom-left) */
void ui_plate(cairo_t *cr, double x, double y, double w, double h, double c, int corners);
/* Diagonal hazard stripes over a rectangle: only on what destroys or
 * switches off */
void ui_hazard(cairo_t *cr, double x, double y, double w, double h);
void ui_layout(struct ui_layout *l, int w, int h);
/* Give the bottom px of the content area away (to the on-screen keyboard):
 * after ui_layout. */
void ui_layout_reserve_bottom(struct ui_layout *l, int px);
/* Lay the tabs out (after ui_layout, whenever their number changes). */
void ui_layout_tabs(struct ui_layout *l, int n);
/* Draw the whole frame.  pressed: what is under a finger (UI_HIT_*), or
 * UI_BTN_NONE.
 * The area of the screen at (ox, oy) is drawn at the surface's origin: a
 * layer surface for one edge draws the frame shifted by its own position. */
void ui_draw(cairo_t *cr, const struct ui_layout *l, const struct ui_status *s,
	     const struct ui_tabs *tabs, int pressed, int ox, int oy);
int ui_hit(const struct ui_layout *l, int x, int y);	/* see UI_HIT_* */
/* The background surface's picture alone (the fill, the idle screen) */
void ui_draw_background(cairo_t *cr, const struct ui_layout *l, const struct ui_tabs *tb);

#endif
