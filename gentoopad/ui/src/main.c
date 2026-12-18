/* main.c -- gentoopad-ui: the frame and its keyboard, as layers of a
 * wlroots compositor (labwc).
 *
 * Five layer surfaces, one picture: the frame is rendered once into a
 * screen-sized image whenever something changes, and each surface shows its
 * own region of it.
 *   top    the top bar (corner block, tabs, clock)       reserves the top
 *   rail   the rail of function buttons, or its spine     reserves the left
 *   right  a thin edge, so the content's frame shows      reserves the right
 *   kbd    the keyboard, or a thin edge when it is hidden reserves the bottom
 *   bg     the background under the windows (the frame's brackets, the
 *          idle screen), on the bottom layer, reserving nothing
 * The reserved zones (layer-shell exclusive zones) change as the rail and
 * the keyboard fold, and labwc fits the windows to what is left.  They are
 * arranged in the order they were made, so the top bar goes first (it spans
 * the whole width), then the rail (under the top bar), the right edge, and
 * the keyboard (between the rail and the right edge).
 *
 * The tabs are the compositor's windows (wlr-foreign-toplevel-management);
 * the keyboard types through zwp_virtual_keyboard_v1 with a keymap from
 * xkbcommon.  The rail's buttons run commands, from the environment
 * (UI_CMD_TERMINAL, ...) or the defaults below. */
#define _GNU_SOURCE
#include "draw.h"
#include "kbd.h"
#include "status.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "input-method-unstable-v2-client-protocol.h"

#ifndef UI_DATADIR
#define UI_DATADIR "/usr/share/gentoopad-ui"
#endif

static const struct {
	const char *env, *def;
} COMMANDS[UI_BTN_COUNT] = {
	[UI_BTN_TERMINAL] = { "UI_CMD_TERMINAL", "foot" },
	[UI_BTN_FILES]    = { "UI_CMD_FILES",    "gentoopad-files" },
	[UI_BTN_SYSTEM]   = { "UI_CMD_SYSTEM",   "gentoopad-panel sys" },
	[UI_BTN_WIFI]     = { "UI_CMD_WIFI",     "gentoopad-panel net" },
	[UI_BTN_KEYBOARD] = { "UI_CMD_KEYBOARD", "" },	/* the keyboard: ours */
	[UI_BTN_POWER]    = { "UI_CMD_POWER",    "gentoopad-panel pwr" },
};

/* ------------------------------------------------------------------ state */
enum { P_BG, P_TOP, P_RAIL, P_RIGHT, P_KBD, P_SHADE, P_N };	/* the shade: only while the screen is off */
#define D_ALL ((1 << P_N) - 1)	/* ui.dirty: the surfaces to redraw, a bit each */

struct panel;
struct buffer {
	struct wl_buffer *wl;
	cairo_surface_t *cs;
	void *data;
	size_t size;
	int w, h, busy;
	struct panel *owner;
};

struct panel {
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer;
	struct buffer buf[2];
	int w, h;		/* as configured */
	int x, y;		/* where it is on the screen */
	int want_w, want_h, excl;
	int configured, dirty;
};

#define TOPS_MAX 32
struct toplevel {
	struct zwlr_foreign_toplevel_handle_v1 *h;
	char app_id[64], title[128];
	int activated, pending_activated;
};

static struct {
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct zwlr_foreign_toplevel_manager_v1 *toplevels;
	struct zwp_virtual_keyboard_manager_v1 *vk_manager;
	/* the input method: a text field has the focus (text-input-v3) */
	struct zwp_input_method_manager_v2 *im_manager;
	struct zwp_input_method_v2 *im;
	uint32_t im_serial;		/* the done events so far */
	int im_active, im_pending, im_shown;	/* shown: the keyboard came up for it */
	struct zwp_virtual_keyboard_v1 *vk;
	struct wl_seat *seat;
	struct wl_touch *touch;
	struct wl_pointer *pointer;

	struct panel p[P_N];
	int W, H;			/* the screen */
	cairo_surface_t *frame;		/* the whole picture */
	int dirty, running;

	struct ui_layout layout;
	struct ui_status status;
	struct ui_tabs tabs;
	int rail_folded;

	struct kbd_layout kbd;
	enum kbd_fold fold;
	int kbd_layer, kbd_mods, kbd_lock, kbd_manual;
	int reveal_tab;			/* scroll the active tab into view */
	int shade, swallow;		/* the screen off; a touch that only wakes it */
	int repeat_fd, repeated;	/* a held key repeating; it typed already */
	/* the tab strip, dragged sideways, flung */
	int strip_press, strip_drag, strip_start, fling_fd;
	int hold_fd, lifted;		/* a tab held to be moved: its index, or -1 */
	double strip_vel, strip_last_x;
	uint32_t strip_last_t, press_ms;

	struct toplevel top[TOPS_MAX];
	int n_top;
	int tab_top[UI_TABS_MAX];	/* the toplevel behind each tab */
	int active;			/* the active toplevel's index, or -1 */

	/* the finger (or the pointer's button) */
	struct wl_surface *focus_surface;
	int32_t touch_id;
	int down, sx, sy, x, y;		/* where it went down, where it is (screen) */
	int pressed, kbd_pressed;	/* UI_HIT_* / a key, KBD_HIT_* */

	struct xkb_context *xkb;
	struct xkb_keymap *keymap;
	uint32_t mod_shift, mod_ctrl, mod_alt;
} ui = {
	.running = 1, .touch_id = -1, .pressed = UI_BTN_NONE,
	.kbd_pressed = KBD_HIT_NONE, .fold = KBD_HIDDEN, .active = -1,
};

/* ---------------------------------------------------------------- buffers */
static void present(struct panel *p);

static void buffer_release(void *data, struct wl_buffer *wl)
{
	(void)wl;
	struct buffer *b = data;
	b->busy = 0;
	if (b->owner->dirty)
		present(b->owner);
}
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static void buffer_free(struct buffer *b)
{
	if (b->cs)
		cairo_surface_destroy(b->cs);
	if (b->wl)
		wl_buffer_destroy(b->wl);
	if (b->data)
		munmap(b->data, b->size);
	struct panel *owner = b->owner;
	memset(b, 0, sizeof(*b));
	b->owner = owner;
}

static int buffer_alloc(struct buffer *b, int w, int h)
{
	int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, w);
	b->size = (size_t)stride * h;
	int fd = memfd_create("gentoopad-ui", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, (off_t)b->size) < 0) {
		perror("gentoopad-ui: memfd");
		if (fd >= 0)
			close(fd);
		return -1;
	}
	b->data = mmap(NULL, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (b->data == MAP_FAILED) {
		perror("gentoopad-ui: mmap");
		close(fd);
		b->data = NULL;
		return -1;
	}
	struct wl_shm_pool *pool = wl_shm_create_pool(ui.shm, fd, (int32_t)b->size);
	b->wl = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_buffer_add_listener(b->wl, &buffer_listener, b);
	b->cs = cairo_image_surface_create_for_data(b->data, CAIRO_FORMAT_ARGB32, w, h, stride);
	b->w = w;
	b->h = h;
	return 0;
}

/* ------------------------------------------------------------- the layout */
static int inset(void) { return ui.layout.win_x - ui.layout.content_x; }

/* The hidden keyboard's handle: its height, and its touch area, a third of
 * the width in the middle (the rest of the windows' bottom stays theirs) */
static int handle_h(void) { return (int)lround(28 * ui.layout.s); }
static int in_handle(int x, int y)
{
	const struct panel *p = &ui.p[P_KBD];
	return ui.fold == KBD_HIDDEN && p->configured && y >= ui.H - p->h &&
	       abs(x - (p->x + p->w / 2)) <= p->w / 6;
}

/* Lay the frame and the keyboard out, and say what each surface wants. */
static void relayout(void)
{
	struct ui_layout *l = &ui.layout;
	if (!ui.W || !ui.H)
		return;		/* windows announced before the screen's size */
	l->rail_folded = ui.rail_folded;
	l->n_tabs = ui.tabs.n;
	ui_layout(l, ui.W, ui.H);
	if (ui.reveal_tab) {	/* the active tab: all of it on the strip */
		ui.reveal_tab = 0;
		for (int i = 0; i < ui.tabs.n; i++)
			if (ui.tabs.t[i].active) {
				int x = l->tab[i].x, w = l->tab[i].w;
				if (x < l->tabs_x)
					l->tabs_scroll -= l->tabs_x - x;
				else if (x + w > l->tabs_x + l->tabs_w)
					l->tabs_scroll += x + w - (l->tabs_x + l->tabs_w);
				ui_layout_tabs(l, ui.tabs.n);
			}
	}
	/* FN shows the letter layout's positions, from either layer: the F-keys
	 * are where they always are */
	kbd_layout(&ui.kbd, l->content_w, l->s, ui.fold,
		   ui.kbd_mods & KBD_MOD_FN ? 0 : ui.kbd_layer);
	if (ui.fold != KBD_HIDDEN)
		ui_layout_reserve_bottom(l, ui.kbd.h);

	int in = inset();
	int th = l->top_h + l->gap + in;
	int rw = l->rail_w + l->gap + in;
	/* hidden, the keyboard is a handle: taller than the edge it reserves,
	 * floating over the windows' bottom, to swipe it up from */
	int kh = ui.fold != KBD_HIDDEN ? ui.kbd.h + l->gap + in : handle_h();
	int kx = ui.fold != KBD_HIDDEN ? kh : in;
	struct { int w, h, excl, x, y; } g[P_N] = {
		[P_BG]    = { 0, 0, -1, 0, 0 },
		[P_TOP]   = { 0, th, th, 0, 0 },
		[P_RAIL]  = { rw, 0, rw, 0, th },
		[P_RIGHT] = { in, 0, in, ui.W - in, th },
		[P_KBD]   = { 0, kh, kx, rw, ui.H - kh },
		[P_SHADE] = { 0, 0, -1, 0, 0 },
	};
	for (int i = 0; i < P_N; i++) {
		struct panel *p = &ui.p[i];
		p->x = g[i].x;
		p->y = g[i].y;
		if (!p->layer || (p->want_w == g[i].w && p->want_h == g[i].h && p->excl == g[i].excl))
			continue;
		p->want_w = g[i].w;
		p->want_h = g[i].h;
		p->excl = g[i].excl;
		zwlr_layer_surface_v1_set_size(p->layer, p->want_w, p->want_h);
		zwlr_layer_surface_v1_set_exclusive_zone(p->layer, p->excl);
		wl_surface_commit(p->surface);
	}
	ui.dirty = D_ALL;
}

/* ---------------------------------------------------------------- drawing */
/* The whole picture, into the frame image. */
/* The picture, where the surfaces in the mask are: the rest of it stays as
 * it was.  The keyboard alone needs none of the frame drawn. */
static void render(int mask)
{
	if (!ui.W || !ui.H)
		return;
	if (!ui.frame || cairo_image_surface_get_width(ui.frame) != ui.W ||
	    cairo_image_surface_get_height(ui.frame) != ui.H) {
		if (ui.frame)
			cairo_surface_destroy(ui.frame);
		ui.frame = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, ui.W, ui.H);
	}
	mask &= ~(1 << P_BG | 1 << P_SHADE);	/* those draw themselves */
	if (!mask)
		return;
	cairo_t *cr = cairo_create(ui.frame);
	for (int i = 0; i < P_N; i++)
		if ((mask & 1 << i) && ui.p[i].configured)
			cairo_rectangle(cr, ui.p[i].x, ui.p[i].y, ui.p[i].w, ui.p[i].h);
	cairo_clip(cr);
	if (mask & ~(1 << P_KBD))
		ui_draw(cr, &ui.layout, &ui.status, &ui.tabs, ui.pressed, 0, 0);
	if (ui.fold != KBD_HIDDEN)
		kbd_draw(cr, &ui.kbd, ui.layout.content_x, ui.H - ui.kbd.h, ui.layout.s,
			 ui.fold, ui.kbd_pressed >= 0 ? ui.kbd_pressed : -1,
			 ui.kbd_mods | ui.kbd_lock << 8);
	cairo_destroy(cr);
	cairo_surface_flush(ui.frame);
}

/* A surface's region of the picture, to the compositor. */
static void present(struct panel *p)
{
	if (!p->configured || !p->w || !p->h || !ui.frame)
		return;
	struct buffer *b = NULL;
	for (int i = 0; i < 2 && !b; i++)
		if (!p->buf[i].busy)
			b = &p->buf[i];
	if (!b) {		/* both with the compositor: again when one is back */
		p->dirty = 1;
		return;
	}
	if (b->wl && (b->w != p->w || b->h != p->h))
		buffer_free(b);
	if (!b->wl && buffer_alloc(b, p->w, p->h) < 0)
		return;
	cairo_t *cr = cairo_create(b->cs);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	if (p == &ui.p[P_KBD]) {
		/* where touches go: all of the keyboard, or the handle's middle */
		struct wl_region *r = NULL;
		if (ui.fold == KBD_HIDDEN) {
			r = wl_compositor_create_region(ui.compositor);
			wl_region_add(r, p->w / 2 - p->w / 6, 0, p->w / 3, p->h);
		}
		wl_surface_set_input_region(p->surface, r);
		if (r)
			wl_region_destroy(r);
	}
	if (p == &ui.p[P_KBD] && ui.fold == KBD_HIDDEN) {
		/* clear, but for the frame's bottom edge and the grip ridges */
		int in = inset();
		double s = ui.layout.s;
		unsigned c = ui.kbd_pressed == KBD_HIT_FOLD ? ui_theme_color(UI_C_ACCENT)
							    : ui_theme_color(UI_C_DIM);
		cairo_set_source_rgba(cr, 0, 0, 0, 0);
		cairo_paint(cr);
		cairo_set_source_surface(cr, ui.frame, -p->x, -p->y);
		cairo_rectangle(cr, 0, p->h - in, p->w, in);
		cairo_fill(cr);
		cairo_set_source_rgb(cr, (c >> 16 & 0xff) / 255.0, (c >> 8 & 0xff) / 255.0, (c & 0xff) / 255.0);
		for (int i = 0; i < 2; i++) {
			cairo_rectangle(cr, p->w / 2.0 - 30 * s, p->h - in - (9 + 7 * i) * s, 60 * s, 3 * s);
			cairo_fill(cr);
		}
	} else if (p == &ui.p[P_BG]) {
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);	/* it blends: the emblem, the text */
		ui_draw_background(cr, &ui.layout, &ui.tabs);
	} else {
		if (p == &ui.p[P_SHADE])
			cairo_set_source_rgb(cr, 0, 0, 0);
		else
			cairo_set_source_surface(cr, ui.frame, -p->x, -p->y);
		cairo_paint(cr);
	}
	cairo_destroy(cr);
	cairo_surface_flush(b->cs);
	wl_surface_attach(p->surface, b->wl, 0, 0);
	wl_surface_damage_buffer(p->surface, 0, 0, p->w, p->h);
	wl_surface_commit(p->surface);
	b->busy = 1;
	p->dirty = 0;
}

static double ms_since(const struct timespec *t0)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (t.tv_sec - t0->tv_sec) * 1e3 + (t.tv_nsec - t0->tv_nsec) / 1e6;
}

/* The surfaces in the mask: drawn, and to the compositor.  UI_DEBUG=1
 * prints how long that took (the press-to-light latency on the pad). */
static void redraw_mask(int mask)
{
	static int debug = -1;
	if (debug < 0)
		debug = getenv("UI_DEBUG") != NULL;
	/* the background shows the fill, and the idle screen with no window:
	 * it changes with the screen, the theme, and (idle) the layout --
	 * not with folding or the windows coming and going among themselves */
	int asked = mask;
	static struct { int w, h, idle, x, y, cw, ch; unsigned bg; } bg_was;
	if (mask & 1 << P_BG) {
		int idle = ui.tabs.n == 0;
		const struct ui_layout *l = &ui.layout;
		typeof(bg_was) now = { ui.p[P_BG].w, ui.p[P_BG].h, idle,
				       idle ? l->content_x : 0, idle ? l->content_y : 0,
				       idle ? l->content_w : 0, idle ? l->content_h : 0,
				       ui_theme_color(UI_C_BG) };
		if (!memcmp(&now, &bg_was, sizeof now) && !ui.p[P_BG].dirty)
			mask &= ~(1 << P_BG);
		else if (ui.p[P_BG].configured)
			bg_was = now;
	}
	struct timespec t0;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	render(mask);
	double r = ms_since(&t0);
	for (int i = 0; i < P_N; i++)
		if (mask & 1 << i)
			present(&ui.p[i]);
	ui.dirty &= ~asked;
	if (debug)
		fprintf(stderr, "gentoopad-ui: redraw %#x: render %.1f ms, present %.1f ms\n",
			mask, r, ms_since(&t0) - r);
}

static void redraw(void)
{
	redraw_mask(D_ALL);
}

/* The surface a press is on: the keyboard's, the rail's or the top bar's */
static int press_mask(int frame_hit, int key_hit)
{
	if (key_hit != KBD_HIT_NONE)
		return 1 << P_KBD;
	if (frame_hit >= 0 && frame_hit < UI_BTN_COUNT)
		return 1 << P_RAIL;
	return 1 << P_TOP;
}

/* ------------------------------------------------------------- the windows */
static int is_terminal(const struct toplevel *t)
{
	return !strncmp(t->app_id, "foot", 4) || !strcmp(t->app_id, "kitty") ||
	       strstr(t->app_id, "term") != NULL;
}

/* What a tab says: the frame's code for what runs in the window. */
static void tab_label(const struct toplevel *t, char *out, size_t n)
{
	char title[32];
	size_t i;
	for (i = 0; i + 1 < sizeof title && t->title[i]; i++)
		title[i] = (char)tolower((unsigned char)t->title[i]);
	title[i] = 0;
	if (is_terminal(t)) {
		snprintf(out, n, "%s", !strcmp(title, "files") ? "FS" : !strcmp(title, "system") ? "SYS" :
			 !strcmp(title, "wi-fi") ? "NET" : !strcmp(title, "power") ? "PWR" : "TRM");
		return;
	}
	static const char *const PANELS[][2] = {
		{ "gentoopad-files", "FS" }, { "gentoopad-sys", "SYS" },
		{ "gentoopad-net", "NET" }, { "gentoopad-pwr", "PWR" },
	};
	for (unsigned i = 0; i < sizeof PANELS / sizeof PANELS[0]; i++)
		if (!strcmp(t->app_id, PANELS[i][0])) {
			snprintf(out, n, "%s", PANELS[i][1]);
			return;
		}
	if (strstr(t->app_id, "mupdf") || strstr(title, "mupdf")) {
		snprintf(out, n, "PDF");
		return;
	}
	const char *a = strrchr(t->app_id, '.');
	a = a ? a + 1 : t->app_id[0] ? t->app_id : t->title;
	for (i = 0; i + 1 < n && i < 4 && a[i]; i++)
		out[i] = (char)toupper((unsigned char)a[i]);
	out[i] = 0;
}

static void set_fold(enum kbd_fold f)
{
	if (f == ui.fold)
		return;
	ui.fold = f;
	relayout();
}

/* The tabs from the windows; the keyboard follows the focus: up for a
 * terminal, folded to its strip for anything else, away with no window --
 * unless the user folded it by hand since the focus last moved. */
static void tabs_update(void)
{
	int old_active = ui.active;
	ui.tabs.n = 0;
	ui.active = -1;
	for (int i = 0; i < ui.n_top; i++) {
		if (ui.top[i].activated)
			ui.active = i;
		if (ui.tabs.n < UI_TABS_MAX) {
			struct ui_tab *t = &ui.tabs.t[ui.tabs.n];
			tab_label(&ui.top[i], t->label, sizeof t->label);
			t->active = ui.top[i].activated;
			t->lifted = i == ui.lifted;
			ui.tab_top[ui.tabs.n++] = i;
		}
	}
	if (ui.active != old_active) {
		ui.reveal_tab = 1;
		ui.kbd_manual = 0;
		enum kbd_fold f = ui.active < 0 ? (ui.n_top ? KBD_STRIP : KBD_HIDDEN) :
				  is_terminal(&ui.top[ui.active]) ? KBD_FULL : KBD_STRIP;
		ui.fold = f;
	}
	relayout();
}

static void top_title(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, const char *s)
{
	(void)h;
	snprintf(((struct toplevel *)d)->title, sizeof ((struct toplevel *)d)->title, "%s", s);
}
static void top_app_id(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, const char *s)
{
	(void)h;
	snprintf(((struct toplevel *)d)->app_id, sizeof ((struct toplevel *)d)->app_id, "%s", s);
}
static void top_output_enter(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o)
{ (void)d; (void)h; (void)o; }
static void top_output_leave(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o)
{ (void)d; (void)h; (void)o; }
static void top_state(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_array *st)
{
	(void)h;
	struct toplevel *t = d;
	t->pending_activated = 0;
	uint32_t *v;
	wl_array_for_each(v, st)
		if (*v == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED)
			t->pending_activated = 1;
}
static void top_done(void *d, struct zwlr_foreign_toplevel_handle_v1 *h)
{
	(void)h;
	struct toplevel *t = d;
	t->activated = t->pending_activated;
	tabs_update();
}
static void top_closed(void *d, struct zwlr_foreign_toplevel_handle_v1 *h)
{
	struct toplevel *t = d;
	int i = (int)(t - ui.top);
	zwlr_foreign_toplevel_handle_v1_destroy(h);
	/* the handles' listeners point into ui.top: move them with the entries */
	for (int j = i; j + 1 < ui.n_top; j++) {
		ui.top[j] = ui.top[j + 1];
		wl_proxy_set_user_data((struct wl_proxy *)ui.top[j].h, &ui.top[j]);
	}
	ui.n_top--;
	tabs_update();
}
static void top_parent(void *d, struct zwlr_foreign_toplevel_handle_v1 *h,
		       struct zwlr_foreign_toplevel_handle_v1 *p)
{ (void)d; (void)h; (void)p; }
static const struct zwlr_foreign_toplevel_handle_v1_listener top_listener = {
	.title = top_title, .app_id = top_app_id, .output_enter = top_output_enter,
	.output_leave = top_output_leave, .state = top_state, .done = top_done,
	.closed = top_closed, .parent = top_parent,
};

static void tops_toplevel(void *d, struct zwlr_foreign_toplevel_manager_v1 *m,
			  struct zwlr_foreign_toplevel_handle_v1 *h)
{
	(void)d; (void)m;
	if (ui.n_top >= TOPS_MAX) {
		zwlr_foreign_toplevel_handle_v1_destroy(h);
		return;
	}
	struct toplevel *t = &ui.top[ui.n_top++];
	memset(t, 0, sizeof(*t));
	if (getenv("UI_DEBUG"))
		fprintf(stderr, "gentoopad-ui: window %d\n", ui.n_top);
	t->h = h;
	zwlr_foreign_toplevel_handle_v1_add_listener(h, &top_listener, t);
}
static void tops_finished(void *d, struct zwlr_foreign_toplevel_manager_v1 *m) { (void)d; (void)m; }
static const struct zwlr_foreign_toplevel_manager_v1_listener tops_listener = {
	.toplevel = tops_toplevel, .finished = tops_finished,
};

/* --------------------------------------------------------------- typing */
static int keymap_setup(void)
{
	ui.xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_rule_names names = { .model = "pc105", .layout = "us" };
	ui.keymap = ui.xkb ? xkb_keymap_new_from_names(ui.xkb, &names, XKB_KEYMAP_COMPILE_NO_FLAGS) : NULL;
	if (!ui.keymap) {
		fprintf(stderr, "gentoopad-ui: no keymap (xkeyboard-config?)\n");
		return -1;
	}
	ui.mod_shift = 1u << xkb_keymap_mod_get_index(ui.keymap, XKB_MOD_NAME_SHIFT);
	ui.mod_ctrl = 1u << xkb_keymap_mod_get_index(ui.keymap, XKB_MOD_NAME_CTRL);
	ui.mod_alt = 1u << xkb_keymap_mod_get_index(ui.keymap, XKB_MOD_NAME_ALT);
	char *s = xkb_keymap_get_as_string(ui.keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
	size_t size = strlen(s) + 1;	/* with its NUL */
	int fd = memfd_create("gentoopad-ui-keymap", MFD_CLOEXEC);
	if (fd < 0 || write(fd, s, size) != (ssize_t)size) {
		perror("gentoopad-ui: keymap");
		free(s);
		if (fd >= 0)
			close(fd);
		return -1;
	}
	free(s);
	ui.vk = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(ui.vk_manager, ui.seat);
	zwp_virtual_keyboard_v1_keymap(ui.vk, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, (uint32_t)size);
	close(fd);
	return 0;
}

/* The key (and its level: 1 wants Shift) that makes a keysym. */
static int key_for(xkb_keysym_t sym, xkb_keycode_t *kc, int *level)
{
	xkb_keycode_t lo = xkb_keymap_min_keycode(ui.keymap), hi = xkb_keymap_max_keycode(ui.keymap);
	for (int lv = 0; lv < 2; lv++)
		for (xkb_keycode_t c = lo; c <= hi; c++) {
			const xkb_keysym_t *syms;
			if (xkb_keymap_key_get_syms_by_level(ui.keymap, c, 0, lv, &syms) > 0 && syms[0] == sym) {
				*kc = c;
				*level = lv;
				return 0;
			}
		}
	return -1;
}

static uint32_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static xkb_keysym_t label_sym(const char *l)
{
	static const struct { const char *label; xkb_keysym_t sym; } named[] = {
		{ "ESC", XKB_KEY_Escape }, { "TAB", XKB_KEY_Tab }, { "", XKB_KEY_space },
		{ "\u2190", XKB_KEY_Left }, { "\u2193", XKB_KEY_Down }, { "\u2191", XKB_KEY_Up },
		{ "\u2192", XKB_KEY_Right }, { "\u232b", XKB_KEY_BackSpace }, { "\u23ce", XKB_KEY_Return },
	};
	for (unsigned i = 0; i < sizeof named / sizeof named[0]; i++)
		if (!strcmp(l, named[i].label))
			return named[i].sym;
	/* one character: its code point */
	const unsigned char *u = (const unsigned char *)l;
	uint32_t cp = u[0];
	if (cp >= 0xc0 && u[1])
		cp = cp >= 0xe0 ? ((cp & 0x0f) << 12) | ((u[1] & 0x3f) << 6) | (u[2] & 0x3f)
				: ((cp & 0x1f) << 6) | (u[1] & 0x3f);
	return xkb_utf32_to_keysym(cp);
}

/* The one-shot modifiers; FN changes what the keyboard shows */
static void set_mods(int m)
{
	int relay = (m ^ ui.kbd_mods) & KBD_MOD_FN;
	ui.kbd_mods = m;
	if (relay)
		relayout();
}

/* PRTSC: the screen, to ~/Pictures */
static void screenshot(void)
{
	if (fork() == 0) {
		setsid();
		execl("/bin/sh", "sh", "-c",
		      "d=\"$HOME/Pictures\"; mkdir -p \"$d\" && "
		      "exec grim \"$d/gentoopad-$(date +%Y%m%d-%H%M%S).png\"", (char *)NULL);
		_exit(127);
	}
}

/* The screen's brightness, a tenth of the range a step, never quite dark */
static void brightness(int dir)
{
	char path[256];
	FILE *f = popen("ls -d /sys/class/backlight/* 2>/dev/null | head -1", "r");
	if (!f || !fgets(path, sizeof path, f)) {
		if (f)
			pclose(f);
		fprintf(stderr, "gentoopad-ui: no backlight\n");
		return;
	}
	pclose(f);
	path[strcspn(path, "\n")] = 0;
	long max = 0, cur = 0;
	char p[300];
	snprintf(p, sizeof p, "%s/max_brightness", path);
	if ((f = fopen(p, "r"))) { if (fscanf(f, "%ld", &max) != 1) max = 0; fclose(f); }
	snprintf(p, sizeof p, "%s/brightness", path);
	if ((f = fopen(p, "r"))) { if (fscanf(f, "%ld", &cur) != 1) cur = 0; fclose(f); }
	if (max <= 0)
		return;
	long step = max / 10 > 0 ? max / 10 : 1, lo = max / 20 > 0 ? max / 20 : 1;
	cur += dir * step;
	cur = cur < lo ? lo : cur > max ? max : cur;
	if (!(f = fopen(p, "w"))) {
		perror("gentoopad-ui: backlight");
		return;
	}
	fprintf(f, "%ld\n", cur);
	fclose(f);
}

static void spawn(const char *cmd)
{
	if (fork() == 0) {
		setsid();
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
}

static void panel_make(int i);

/* ROTATE: the output between its own orientation and a quarter turn (wlr-randr) */
static void rotate(void)
{
	spawn("o=$(wlr-randr | awk 'NR==1{print $1}'); "
	      "t=$(wlr-randr | awk '/Transform:/{print $2; exit}'); "
	      "[ \"$t\" = normal ] && t=90 || t=normal; "
	      "exec wlr-randr --output \"$o\" --transform $t");
}

/* SCREEN OFF: a black shade over everything, to catch the touch that wakes
 * it (so the touch does nothing else), and the output off where it can be
 * (wlopm: wlr-output-power-management) */
static void screen_off(void)
{
	if (ui.shade)
		return;
	ui.shade = 1;
	panel_make(P_SHADE);
	ui.p[P_SHADE].want_w = ui.p[P_SHADE].want_h = ui.p[P_SHADE].excl = -2;
	relayout();
	/* the backlight off, as the power button does (bl_power): DPMS
	 * through wlopm re-set the output on the iPad and turned the picture
	 * instead.  The shade stays black over everything meanwhile. */
	spawn("sleep 0.3; for b in /sys/class/backlight/*/bl_power; do echo 4 > \"$b\"; done 2>/dev/null");
}

static void screen_on(void)
{
	struct panel *p = &ui.p[P_SHADE];
	spawn("for b in /sys/class/backlight/*/bl_power; do echo 0 > \"$b\"; done 2>/dev/null");
	ui.shade = 0;
	if (p->layer)
		zwlr_layer_surface_v1_destroy(p->layer);
	if (p->surface)
		wl_surface_destroy(p->surface);
	buffer_free(&p->buf[0]);
	buffer_free(&p->buf[1]);
	memset(p, 0, sizeof(*p));
	ui.dirty = D_ALL;
}

/* A modifier's tap: one tap latches it for the next key; a second tap
 * within 350 ms locks it (as a phone's double-tapped Shift) until it is
 * tapped again; a tap on a latched or locked one releases it. */
static void mod_tap(int bit)
{
	static uint32_t last[16];
	int b = __builtin_ctz((unsigned)bit);
	uint32_t now = now_ms();
	if (ui.kbd_lock & bit) {
		ui.kbd_lock &= ~bit;
		set_mods(ui.kbd_mods & ~bit);
	} else if (ui.kbd_mods & bit) {
		if (now - last[b] < 350)
			ui.kbd_lock |= bit;
		else
			set_mods(ui.kbd_mods & ~bit);
	} else
		set_mods(ui.kbd_mods | bit);
	last[b] = now;
}

/* After a key: the one-shots go, the locks stay */
static void mods_used(void)
{
	set_mods(ui.kbd_mods & ui.kbd_lock);
}

/* ---------------------------------------------------------- input method
 * The frame is the input method (input-method-v2): when a window's text
 * field takes the focus (text-input-v3) the keyboard comes up, and goes
 * again after; what the keys type goes to that field as text.  Terminals
 * keep the virtual keyboard's keys (they are the shell's), as do the keys
 * that are not text: Backspace, Return, the arrows, Ctrl and Alt. */
static void relayout(void);
static int is_terminal(const struct toplevel *t);

static void im_changed(void)
{
	/* not over a terminal: it enables text input whenever it has the
	 * focus, and its keyboard is where the user left it */
	if (ui.im_active && (ui.fold == KBD_HIDDEN || ui.fold == KBD_STRIP) &&
	    !(ui.active >= 0 && is_terminal(&ui.top[ui.active]))) {
		ui.im_shown = 1;
		set_fold(KBD_FULL);
	} else if (!ui.im_active && ui.im_shown) {
		ui.im_shown = 0;
		if (!ui.kbd_manual && ui.fold == KBD_FULL &&
		    !(ui.active >= 0 && is_terminal(&ui.top[ui.active])))
			set_fold(ui.active < 0 && !ui.n_top ? KBD_HIDDEN : KBD_STRIP);
	}
}

static void im_activate(void *d, struct zwp_input_method_v2 *im)
{ (void)d; (void)im; ui.im_pending = 1; }
static void im_deactivate(void *d, struct zwp_input_method_v2 *im)
{ (void)d; (void)im; ui.im_pending = 0; }
static void im_surrounding(void *d, struct zwp_input_method_v2 *im, const char *t, uint32_t c, uint32_t a)
{ (void)d; (void)im; (void)t; (void)c; (void)a; }
static void im_cause(void *d, struct zwp_input_method_v2 *im, uint32_t c)
{ (void)d; (void)im; (void)c; }
static void im_content_type(void *d, struct zwp_input_method_v2 *im, uint32_t h, uint32_t p)
{ (void)d; (void)im; (void)h; (void)p; }
static void im_done(void *d, struct zwp_input_method_v2 *im)
{
	(void)d; (void)im;
	ui.im_serial++;
	if (ui.im_pending != ui.im_active) {
		ui.im_active = ui.im_pending;
		im_changed();
	}
}
static void im_unavailable(void *d, struct zwp_input_method_v2 *im)
{
	(void)d;
	/* another input method has the seat: ours goes */
	zwp_input_method_v2_destroy(im);
	ui.im = NULL;
	ui.im_active = 0;
}
static const struct zwp_input_method_v2_listener im_listener = {
	.activate = im_activate, .deactivate = im_deactivate, .surrounding_text = im_surrounding,
	.text_change_cause = im_cause, .content_type = im_content_type, .done = im_done,
	.unavailable = im_unavailable,
};

static void im_setup(void)
{
	if (!ui.im_manager || !ui.seat || ui.im)
		return;
	ui.im = zwp_input_method_manager_v2_get_input_method(ui.im_manager, ui.seat);
	zwp_input_method_v2_add_listener(ui.im, &im_listener, NULL);
}

/* The key as text, through the input method, when that is where it goes:
 * a text field has the focus, the window is no terminal, the key makes
 * printable text and no Ctrl or Alt is held.  Returns 1 when it went. */
static int im_type(xkb_keycode_t kc, uint32_t mods)
{
	if (!ui.im || !ui.im_active || (mods & (ui.mod_ctrl | ui.mod_alt)) ||
	    (ui.active >= 0 && is_terminal(&ui.top[ui.active])))
		return 0;
	struct xkb_state *st = xkb_state_new(ui.keymap);
	if (!st)
		return 0;
	xkb_state_update_mask(st, mods, 0, 0, 0, 0, 0);
	char text[16];
	int n = xkb_state_key_get_utf8(st, kc, text, sizeof text);
	xkb_state_unref(st);
	if (n <= 0 || (unsigned char)text[0] < 0x20 || text[0] == 0x7f)
		return 0;	/* not text: Return, Backspace, Tab, Escape */
	zwp_input_method_v2_commit_string(ui.im, text);
	zwp_input_method_v2_commit(ui.im, ui.im_serial);
	return 1;
}

static void type_key(const struct kbd_key *key)
{
	const char *l = key->label;
	if (!strcmp(l, "\u21e7")) { mod_tap(KBD_MOD_SHIFT); return; }
	if (!strcmp(l, "CTRL")) { mod_tap(KBD_MOD_CTRL); return; }
	if (!strcmp(l, "ALT")) { mod_tap(KBD_MOD_ALT); return; }
	if (!strcmp(l, "FN")) { mod_tap(KBD_MOD_FN); return; }
	if ((ui.kbd_mods & KBD_MOD_FN) && !kbd_fn_live(l)) {
		ui.kbd_lock &= ~KBD_MOD_FN;	/* a blank key in the FN view: FN off */
		set_mods(ui.kbd_mods & ~KBD_MOD_FN);
		return;
	}
	const char *fn = (ui.kbd_mods & KBD_MOD_FN) ? kbd_fn(l) : NULL;
	/* the adjusters keep FN: adjusting is done a step at a time */
	int adjust = fn && (!strncmp(fn, "A", 1) || !strncmp(fn, "\u263c", 3));
	if (fn) {
		const char *act = !strcmp(fn, "PRTSC") ? "shot" : !strncmp(fn, "\u263c", 3) ? "bright" :
				  !strcmp(fn, "ROTATE") ? "rotate" : !strcmp(fn, "SCREEN OFF") ? "off" : NULL;
		if (act) {
			if (act[0] == 's')
				screenshot();
			else if (act[0] == 'b')
				brightness(fn[3] == '+' ? 1 : -1);
			else if (act[0] == 'r')
				rotate();
			else
				screen_off();
			if (!adjust)
				mods_used();
			return;
		}
	} else if (!strcmp(l, "SYM") || !strcmp(l, "ABC")) {
		ui.kbd_layer = !ui.kbd_layer;
		relayout();
		return;
	}
	if (!ui.vk)
		return;
	xkb_keycode_t kc;
	int level;
	xkb_keysym_t sym = label_sym(l);
	uint32_t extra = 0;	/* modifiers an FN key brings with it */
	if (fn) {
		static const struct { const char *fn; xkb_keysym_t sym; int ctrl, shift; } FNSYM[] = {
			{ "PGUP", XKB_KEY_Prior, 0, 0 }, { "PGDN", XKB_KEY_Next, 0, 0 }, { "HOME", XKB_KEY_Home, 0, 0 },
			{ "END", XKB_KEY_End, 0, 0 }, { "DEL", XKB_KEY_Delete, 0, 0 }, { "INS", XKB_KEY_Insert, 0, 0 },
			/* foot's bindings: copy, paste, the font, search, the URL hints */
			{ "COPY", XKB_KEY_c, 1, 1 }, { "PASTE", XKB_KEY_v, 1, 1 },
			{ "A\u2212", XKB_KEY_minus, 1, 0 }, { "A+", XKB_KEY_equal, 1, 0 },
			{ "FIND", XKB_KEY_r, 1, 1 }, { "URL", XKB_KEY_o, 1, 1 },
		};
		sym = XKB_KEY_NoSymbol;
		if (fn[0] == 'F' && fn[1] >= '1')
			sym = XKB_KEY_F1 + (xkb_keysym_t)atoi(fn + 1) - 1;
		else if (fn[0] == '^') {	/* ^C: Ctrl and the letter */
			sym = XKB_KEY_a + (xkb_keysym_t)(fn[1] - 'A');
			extra = ui.mod_ctrl;
		}
		for (unsigned i = 0; i < sizeof FNSYM / sizeof FNSYM[0]; i++)
			if (!strcmp(fn, FNSYM[i].fn)) {
				sym = FNSYM[i].sym;
				extra = (FNSYM[i].ctrl ? ui.mod_ctrl : 0) | (FNSYM[i].shift ? ui.mod_shift : 0);
			}
	}
	if (sym == XKB_KEY_NoSymbol || key_for(sym, &kc, &level) < 0) {
		fprintf(stderr, "gentoopad-ui: no key for \"%s\"\n", l);
		return;
	}
	uint32_t mods = (level || (ui.kbd_mods & KBD_MOD_SHIFT) ? ui.mod_shift : 0) |
			(ui.kbd_mods & KBD_MOD_CTRL ? ui.mod_ctrl : 0) |
			(ui.kbd_mods & KBD_MOD_ALT ? ui.mod_alt : 0) | extra;
	if (im_type(kc, mods)) {
		if (!adjust)
			mods_used();
		return;
	}
	/* wlroots' virtual keyboard keeps no modifier state of its own: say it */
	uint32_t t = now_ms();
	zwp_virtual_keyboard_v1_modifiers(ui.vk, mods, 0, 0, 0);
	zwp_virtual_keyboard_v1_key(ui.vk, t, kc - 8, WL_KEYBOARD_KEY_STATE_PRESSED);
	zwp_virtual_keyboard_v1_key(ui.vk, t, kc - 8, WL_KEYBOARD_KEY_STATE_RELEASED);
	zwp_virtual_keyboard_v1_modifiers(ui.vk, 0, 0, 0, 0);
	if (!adjust)
		mods_used();
}

/* ---------------------------------------------------------------- actions */
/* SYS, NET and PWR are one each: their button goes to the open one.  TRM
 * and FS open another every time (several are normal); a long press on
 * any button always opens another. */
static int go_to_open(int btn)
{
	static const char *const ONE[UI_BTN_COUNT] = {
		[UI_BTN_SYSTEM] = "gentoopad-sys", [UI_BTN_WIFI] = "gentoopad-net",
		[UI_BTN_POWER] = "gentoopad-pwr",
	};
	if (!ONE[btn] || !ui.seat)
		return 0;
	for (int i = 0; i < ui.n_top; i++)
		if (!strcmp(ui.top[i].app_id, ONE[btn])) {
			zwlr_foreign_toplevel_handle_v1_activate(ui.top[i].h, ui.seat);
			return 1;
		}
	return 0;
}

static void run(int btn)
{
	if (btn == UI_BTN_KEYBOARD && !(getenv(COMMANDS[btn].env) && *getenv(COMMANDS[btn].env))) {
		ui.kbd_manual = 1;
		set_fold(ui.fold == KBD_HIDDEN ? KBD_FULL : KBD_HIDDEN);
		return;
	}
	const char *cmd = getenv(COMMANDS[btn].env);
	if (!cmd || !*cmd)
		cmd = COMMANDS[btn].def;
	pid_t pid = fork();
	if (pid == 0) {
		setsid();
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	if (pid < 0)
		perror("gentoopad-ui: fork");
}

/* The keyboard's rectangle on the screen */
static int in_kbd(int x, int y)
{
	return ui.fold != KBD_HIDDEN && x >= ui.layout.content_x &&
	       x < ui.layout.content_x + ui.kbd.w && y >= ui.H - ui.kbd.h;
}

/* The keys that repeat while held (after 400 ms, then 30 a second): the
 * ones that move or delete.  Every other key types once, on lift-off. */
static int repeats(const struct kbd_key *k)
{
	const char *fn = (ui.kbd_mods & KBD_MOD_FN) ? kbd_fn(k->label) : NULL;
	if (fn && (!strncmp(fn, "A", 1) || !strncmp(fn, "\u263c", 3)))
		return 1;	/* the font and the brightness step while held */
	static const char *const R[] = { "\u2190", "\u2193", "\u2191", "\u2192", "\u232b" };
	for (unsigned i = 0; i < sizeof R / sizeof R[0]; i++)
		if (!strcmp(k->label, R[i]))
			return 1;
	return 0;
}

static void repeat_stop(void)
{
	struct itimerspec off = { 0 };
	timerfd_settime(ui.repeat_fd, 0, &off, NULL);
}

/* The repeat timer: the key again, with the same one-shot modifiers, while
 * the finger stays on it. */
static void repeat_tick(void)
{
	int k = ui.kbd_pressed;
	if (!ui.down || k < 0 || !in_kbd(ui.x, ui.y) ||
	    kbd_hit(&ui.kbd, ui.x - ui.layout.content_x, ui.y - (ui.H - ui.kbd.h)) != k) {
		repeat_stop();
		return;
	}
	int mods = ui.kbd_mods;
	type_key(&ui.kbd.key[k]);
	set_mods(mods);
	ui.repeated = 1;
}

/* A finger moving: along the tab strip, it scrolls the strip */
static void strip_set(double scroll)
{
	ui.layout.tabs_scroll = (int)lround(scroll);
	ui_layout_tabs(&ui.layout, ui.tabs.n);	/* kept in its range */
	ui.dirty |= 1 << P_TOP;
}

static void lifted_motion(void);

static void motion(void)
{
	if (ui.down && ui.lifted >= 0) {
		lifted_motion();
		return;
	}
	if (!ui.down || !ui.strip_press)
		return;
	uint32_t t = now_ms();
	if (!ui.strip_drag && abs(ui.x - ui.sx) > (int)(10 * ui.layout.s)) {
		struct itimerspec off = { 0 };
		timerfd_settime(ui.hold_fd, 0, &off, NULL);	/* a drag: no lifting */
		ui.strip_drag = 1;
		ui.pressed = UI_BTN_NONE;	/* a drag, not a tap */
	}
	if (!ui.strip_drag)
		return;
	strip_set(ui.strip_start - (ui.x - ui.sx));
	if (t > ui.strip_last_t) {
		double v = -(ui.x - ui.strip_last_x) / (double)(t - ui.strip_last_t) * 16.0;
		ui.strip_vel = 0.6 * v + 0.4 * ui.strip_vel;
	}
	ui.strip_last_x = ui.x;
	ui.strip_last_t = t;
}

/* two windows change places on the strip (the handles' listeners point
 * into ui.top: they move with the entries) */
static void swap_top(int i, int j)
{
	struct toplevel t = ui.top[i];
	ui.top[i] = ui.top[j];
	ui.top[j] = t;
	wl_proxy_set_user_data((struct wl_proxy *)ui.top[i].h, &ui.top[i]);
	wl_proxy_set_user_data((struct wl_proxy *)ui.top[j].h, &ui.top[j]);
	if (ui.active == i || ui.active == j)
		ui.active = ui.active == i ? j : i;
}

/* the held tab follows the finger: past a neighbour's middle, they change
 * places; near an end of the strip, the strip scrolls along */
static void lifted_motion(void)
{
	struct ui_layout *l = &ui.layout;
	int i = ui.lifted, edge = (int)(48 * l->s);
	if (ui.x < l->tabs_x + edge)
		strip_set(l->tabs_scroll - 14);
	else if (ui.x > l->tabs_x + l->tabs_w - edge)
		strip_set(l->tabs_scroll + 14);
	if (i > 0 && ui.x < l->tab[i - 1].x + l->tab[i - 1].w / 2)
		swap_top(i, i - 1), ui.lifted = i - 1;
	else if (i + 1 < ui.tabs.n && ui.x > l->tab[i + 1].x + l->tab[i + 1].w / 2)
		swap_top(i, i + 1), ui.lifted = i + 1;
	if (ui.lifted != i) {
		int keep = ui.active;
		tabs_update();
		ui.active = keep;
	}
	ui.dirty |= 1 << P_TOP;
}

static void hold_fired(void)
{
	if (!ui.down || ui.strip_drag || !UI_HIT_IS_TAB(ui.pressed) || ui.pressed - 100 >= ui.tabs.n)
		return;
	ui.lifted = ui.tab_top[ui.pressed - 100];
	ui.pressed = UI_BTN_NONE;	/* held: no tap on lift-off */
	tabs_update();
	ui.dirty |= 1 << P_TOP;
}

static void fling_tick(void)
{
	int before = ui.layout.tabs_scroll;
	ui.strip_vel *= 0.95;
	strip_set(ui.layout.tabs_scroll + ui.strip_vel);
	if (fabs(ui.strip_vel) < 0.4 || ui.layout.tabs_scroll == before) {
		struct itimerspec off = { 0 };
		timerfd_settime(ui.fling_fd, 0, &off, NULL);
		ui.strip_vel = 0;
	}
}

static void screen_on(void);
static void press(int x, int y)
{
	if (ui.shade) {		/* the screen is off: this touch only wakes it */
		screen_on();
		ui.swallow = 1;
		return;
	}
	ui.down = 1;
	ui.sx = ui.x = x;
	ui.sy = ui.y = y;
	ui.press_ms = now_ms();
	/* on the tab strip: a tap, or a drag along it */
	const struct ui_layout *l = &ui.layout;
	ui.strip_press = y < l->tabs_h && x >= l->tabs_x && x < l->tabs_x + l->tabs_w &&
			 l->tabs_len > l->tabs_w;
	ui.strip_drag = 0;
	ui.strip_start = l->tabs_scroll;
	ui.strip_last_x = x;
	ui.strip_last_t = ui.press_ms;
	ui.strip_vel = 0;
	struct itimerspec off = { 0 };
	timerfd_settime(ui.fling_fd, 0, &off, NULL);
	ui.lifted = -1;
	if (in_handle(x, y)) {
		ui.kbd_pressed = KBD_HIT_FOLD;	/* the hidden keyboard's handle */
		ui.pressed = UI_BTN_NONE;
	} else if (in_kbd(x, y)) {
		ui.kbd_pressed = kbd_hit(&ui.kbd, x - ui.layout.content_x, y - (ui.H - ui.kbd.h));
		ui.pressed = UI_BTN_NONE;
		ui.repeated = 0;
		if (ui.kbd_pressed >= 0 && repeats(&ui.kbd.key[ui.kbd_pressed])) {
			struct itimerspec its = { .it_value = { 0, 400000000 }, .it_interval = { 0, 33000000 } };
			timerfd_settime(ui.repeat_fd, 0, &its, NULL);
		}
	} else {
		ui.kbd_pressed = KBD_HIT_NONE;
		ui.pressed = ui_hit(&ui.layout, x, y);
		if (UI_HIT_IS_TAB(ui.pressed)) {	/* held, a tab lifts to be moved */
			struct itimerspec its = { .it_value = { 0, 450000000 } };
			timerfd_settime(ui.hold_fd, 0, &its, NULL);
		}
	}
	if (ui.pressed != UI_BTN_NONE || ui.kbd_pressed != KBD_HIT_NONE)
		redraw_mask(press_mask(ui.pressed, ui.kbd_pressed));
}

/* Lift-off: what is under the finger now, if it went down on the same thing
 * (Potter et al. 1988).  On the grip bar a swipe folds (down) or unfolds (up). */
static void release(void)
{
	if (ui.swallow) {
		ui.swallow = 0;
		ui.down = 0;
		return;
	}
	int x = ui.x, y = ui.y;
	int was = ui.pressed, kwas = ui.kbd_pressed;
	int held = now_ms() - ui.press_ms >= 500;
	struct itimerspec hold_off = { 0 };
	timerfd_settime(ui.hold_fd, 0, &hold_off, NULL);
	if (ui.lifted >= 0) {	/* a tab was moved: put down where it is */
		ui.lifted = -1;
		ui.down = 0;
		ui.pressed = UI_BTN_NONE;
		tabs_update();
		redraw_mask(1 << P_TOP);
		return;
	}
	if (ui.strip_drag) {	/* the strip was dragged: no tap; maybe a fling */
		ui.strip_drag = ui.strip_press = 0;
		ui.down = 0;
		ui.pressed = UI_BTN_NONE;
		if (now_ms() - ui.strip_last_t < 80 && fabs(ui.strip_vel) > 0.5) {
			struct itimerspec its = { .it_value = { 0, 16000000 }, .it_interval = { 0, 16000000 } };
			timerfd_settime(ui.fling_fd, 0, &its, NULL);
		}
		redraw_mask(1 << P_TOP);
		return;
	}
	int mask = was == UI_BTN_NONE && kwas == KBD_HIT_NONE ? 0 : press_mask(was, kwas);
	ui.down = 0;
	ui.pressed = UI_BTN_NONE;
	ui.kbd_pressed = KBD_HIT_NONE;
	repeat_stop();
	if (ui.repeated) {	/* it typed while held: the lift-off is not another */
		ui.repeated = 0;
		mods_used();
		redraw_mask(1 << P_KBD);
		return;
	}
	if (kwas == KBD_HIT_FOLD) {
		int dy = y - ui.sy, swipe = (int)(40 * ui.layout.s);
		ui.kbd_manual = 1;
		if (ui.fold == KBD_HIDDEN) {
			/* the handle: up, or a tap, brings the keyboard */
			if (dy < -swipe || (dy <= swipe && in_handle(x, y)))
				set_fold(KBD_FULL);
		} else if (dy > swipe)
			set_fold(ui.fold == KBD_FULL ? KBD_STRIP : KBD_HIDDEN);
		else if (dy < -swipe)
			set_fold(KBD_FULL);
		else if (in_kbd(x, y) && kbd_hit(&ui.kbd, x - ui.layout.content_x, y - (ui.H - ui.kbd.h)) == KBD_HIT_FOLD)
			set_fold(ui.fold == KBD_FULL ? KBD_STRIP : KBD_FULL);
	} else if (kwas >= 0) {
		if (in_kbd(x, y) && kbd_hit(&ui.kbd, x - ui.layout.content_x, y - (ui.H - ui.kbd.h)) == kwas)
			type_key(&ui.kbd.key[kwas]);
	} else if (was != UI_BTN_NONE && ui_hit(&ui.layout, x, y) == was) {
		if (was >= 0 && was < UI_BTN_COUNT) {
			if (held || !go_to_open(was))
				run(was);
		}
		else if (was == UI_HIT_CORNER) {
			ui.rail_folded = !ui.rail_folded;
			relayout();
		} else if (UI_HIT_IS_TAB(was) && ui.seat)
			zwlr_foreign_toplevel_handle_v1_activate(ui.top[ui.tab_top[was - 100]].h, ui.seat);
		else if (UI_HIT_IS_CLOSE(was))
			zwlr_foreign_toplevel_handle_v1_close(ui.top[ui.tab_top[was - 200]].h);
	}
	/* only the pressed surface changed, unless the layout did (then the
	 * main loop redraws everything) */
	if (mask && ui.dirty != D_ALL)
		redraw_mask(mask);
}

static struct panel *panel_of(struct wl_surface *s)
{
	for (int i = 0; i < P_N; i++)
		if (ui.p[i].surface == s)
			return &ui.p[i];
	return NULL;
}

/* ------------------------------------------------------------------ touch */
static void touch_down(void *d, struct wl_touch *t, uint32_t serial, uint32_t time,
		       struct wl_surface *s, int32_t id, wl_fixed_t x, wl_fixed_t y)
{
	(void)d; (void)t; (void)serial; (void)time;
	struct panel *p = panel_of(s);
	if (ui.touch_id != -1 || !p)	/* one finger at a time */
		return;
	ui.touch_id = id;
	ui.focus_surface = s;
	press(p->x + wl_fixed_to_int(x), p->y + wl_fixed_to_int(y));
}
static void touch_up(void *d, struct wl_touch *t, uint32_t serial, uint32_t time, int32_t id)
{
	(void)d; (void)t; (void)serial; (void)time;
	if (id != ui.touch_id)
		return;
	ui.touch_id = -1;
	release();
}
static void touch_motion(void *d, struct wl_touch *t, uint32_t time, int32_t id,
			 wl_fixed_t x, wl_fixed_t y)
{
	(void)d; (void)t; (void)time;
	struct panel *p = panel_of(ui.focus_surface);
	if (id != ui.touch_id || !p)
		return;
	ui.x = p->x + wl_fixed_to_int(x);
	ui.y = p->y + wl_fixed_to_int(y);
	motion();
}
static void touch_frame(void *d, struct wl_touch *t) { (void)d; (void)t; }
static void touch_cancel(void *d, struct wl_touch *t)
{
	(void)d; (void)t;
	ui.touch_id = -1;
	ui.down = 0;
	ui.pressed = UI_BTN_NONE;
	ui.kbd_pressed = KBD_HIT_NONE;
	redraw();
}
static void touch_shape(void *d, struct wl_touch *t, int32_t id, wl_fixed_t a, wl_fixed_t b)
{ (void)d; (void)t; (void)id; (void)a; (void)b; }
static void touch_orientation(void *d, struct wl_touch *t, int32_t id, wl_fixed_t o)
{ (void)d; (void)t; (void)id; (void)o; }
static const struct wl_touch_listener touch_listener = {
	.down = touch_down, .up = touch_up, .motion = touch_motion,
	.frame = touch_frame, .cancel = touch_cancel,
	.shape = touch_shape, .orientation = touch_orientation,
};

/* ---------------------------------------------------------------- pointer */
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s,
		      wl_fixed_t x, wl_fixed_t y)
{
	(void)d; (void)p; (void)serial;
	struct panel *pn = panel_of(s);
	ui.focus_surface = s;
	if (pn) {
		ui.x = pn->x + wl_fixed_to_int(x);
		ui.y = pn->y + wl_fixed_to_int(y);
	}
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s)
{
	(void)d; (void)p; (void)serial; (void)s;
	if (ui.down && ui.touch_id == -1) {
		ui.down = 0;
		ui.pressed = UI_BTN_NONE;
		ui.kbd_pressed = KBD_HIT_NONE;
		redraw();
	}
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t time, wl_fixed_t x, wl_fixed_t y)
{
	(void)d; (void)p; (void)time;
	struct panel *pn = panel_of(ui.focus_surface);
	if (pn) {
		ui.x = pn->x + wl_fixed_to_int(x);
		ui.y = pn->y + wl_fixed_to_int(y);
		motion();
	}
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t time,
		       uint32_t button, uint32_t state)
{
	(void)d; (void)p; (void)serial; (void)time;
	if (button != 0x110 || ui.touch_id != -1)	/* BTN_LEFT */
		return;
	if (state == WL_POINTER_BUTTON_STATE_PRESSED)
		press(ui.x, ui.y);
	else if (ui.down)
		release();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v)
{ (void)d; (void)p; (void)t; (void)a; (void)v; }
/* wl_seat version 5 sends these too: every listener must be there */
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a)
{ (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v)
{ (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener pointer_listener = {
	.enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion,
	.button = ptr_button, .axis = ptr_axis, .frame = ptr_frame,
	.axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop,
	.axis_discrete = ptr_axis_discrete,
};

/* ------------------------------------------------------------------- seat */
static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps)
{
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_TOUCH) && !ui.touch) {
		ui.touch = wl_seat_get_touch(seat);
		wl_touch_add_listener(ui.touch, &touch_listener, NULL);
	} else if (!(caps & WL_SEAT_CAPABILITY_TOUCH) && ui.touch) {
		wl_touch_release(ui.touch);
		ui.touch = NULL;
	}
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !ui.pointer) {
		ui.pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(ui.pointer, &pointer_listener, NULL);
	} else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && ui.pointer) {
		wl_pointer_release(ui.pointer);
		ui.pointer = NULL;
	}
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { .capabilities = seat_caps, .name = seat_name };

/* ------------------------------------------------------------ layer surfaces */
static void layer_configure(void *d, struct zwlr_layer_surface_v1 *l, uint32_t serial,
			    uint32_t w, uint32_t h)
{
	struct panel *p = d;
	zwlr_layer_surface_v1_ack_configure(l, serial);
	p->w = (int)w;
	p->h = (int)h;
	p->configured = 1;
	/* the background spans the screen: its size is the screen's */
	if (p == &ui.p[P_BG] && ((int)w != ui.W || (int)h != ui.H)) {
		ui.W = (int)w;
		ui.H = (int)h;
		relayout();
	}
	ui.dirty = D_ALL;
}
static void layer_closed(void *d, struct zwlr_layer_surface_v1 *l)
{
	(void)d; (void)l;
	ui.running = 0;
}
static const struct zwlr_layer_surface_v1_listener layer_listener = {
	.configure = layer_configure, .closed = layer_closed,
};

static void panel_make(int i)
{
	static const struct { uint32_t layer, anchor; const char *ns; } def[P_N] = {
		[P_BG]    = { ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM, 15, "gentoopad-ui-bg" },
		[P_TOP]   = { ZWLR_LAYER_SHELL_V1_LAYER_TOP, 1 | 4 | 8, "gentoopad-ui-top" },
		[P_RAIL]  = { ZWLR_LAYER_SHELL_V1_LAYER_TOP, 1 | 2 | 4, "gentoopad-ui-rail" },
		[P_RIGHT] = { ZWLR_LAYER_SHELL_V1_LAYER_TOP, 1 | 2 | 8, "gentoopad-ui-edge" },
		[P_KBD]   = { ZWLR_LAYER_SHELL_V1_LAYER_TOP, 2 | 4 | 8, "gentoopad-ui-kbd" },
		[P_SHADE] = { ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, 15, "gentoopad-ui-shade" },
	};
	struct panel *p = &ui.p[i];
	p->buf[0].owner = p->buf[1].owner = p;
	p->surface = wl_compositor_create_surface(ui.compositor);
	p->layer = zwlr_layer_shell_v1_get_layer_surface(ui.layer_shell, p->surface, NULL,
							 def[i].layer, def[i].ns);
	zwlr_layer_surface_v1_set_anchor(p->layer, def[i].anchor);
	zwlr_layer_surface_v1_set_keyboard_interactivity(p->layer, 0);	/* the windows keep the keys */
	zwlr_layer_surface_v1_add_listener(p->layer, &layer_listener, p);
	p->want_w = p->want_h = p->excl = -2;	/* relayout() sets them */
}

/* --------------------------------------------------------------- registry */
static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface,
		       uint32_t version)
{
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name))
		ui.compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name))
		ui.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name))
		ui.layer_shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface,
						  version < 4 ? version : 4);
	else if (!strcmp(iface, zwlr_foreign_toplevel_manager_v1_interface.name)) {
		/* the listener now: the windows already open are announced at once */
		ui.toplevels = wl_registry_bind(r, name, &zwlr_foreign_toplevel_manager_v1_interface,
						version < 3 ? version : 3);
		zwlr_foreign_toplevel_manager_v1_add_listener(ui.toplevels, &tops_listener, NULL);
	}
	else if (!strcmp(iface, zwp_virtual_keyboard_manager_v1_interface.name))
		ui.vk_manager = wl_registry_bind(r, name, &zwp_virtual_keyboard_manager_v1_interface, 1);
	else if (!strcmp(iface, zwp_input_method_manager_v2_interface.name))
		ui.im_manager = wl_registry_bind(r, name, &zwp_input_method_manager_v2_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name) && !ui.seat) {
		ui.seat = wl_registry_bind(r, name, &wl_seat_interface, version < 5 ? version : 5);
		wl_seat_add_listener(ui.seat, &seat_listener, NULL);
	}
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) { (void)d; (void)r; (void)name; }
static const struct wl_registry_listener registry_listener = {
	.global = reg_global, .global_remove = reg_remove,
};

/* ------------------------------------------------------------------- main */
static volatile sig_atomic_t want_screen_off;

static void on_signal(int sig)
{
	if (sig == SIGUSR1)
		want_screen_off = 1;	/* PWR's SCREEN OFF: the shade is ours */
	else
		ui.running = 0;
}

static const char *data_file(const char *name, char *buf, size_t n)
{
	/* in the source tree when run from it, else installed */
	snprintf(buf, n, "%s", name);
	if (access(buf, R_OK) == 0)
		return buf;
	snprintf(buf, n, UI_DATADIR "/%s", name);
	return buf;
}

int main(int argc, char **argv)
{
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--phosphor"))
			ui_set_theme(UI_THEME_PHOSPHOR);
		else if (!strcmp(argv[i], "--rail-folded"))
			ui.rail_folded = 1;
		else {
			fprintf(stderr, "usage: gentoopad-ui [--phosphor] [--rail-folded]\n");
			return 2;
		}
	}
	char font[512], emblem[512];
	ui_init(data_file("fonts/Antonio-VF.ttf", font, sizeof font),
		data_file("assets/emblem.png", emblem, sizeof emblem));

	struct sigaction sa = { .sa_handler = SIG_IGN, .sa_flags = SA_NOCLDWAIT };
	sigaction(SIGCHLD, &sa, NULL);	/* the commands' children reap themselves */
	sa.sa_handler = on_signal;
	sa.sa_flags = 0;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGUSR1, &sa, NULL);

	ui.display = wl_display_connect(NULL);
	if (!ui.display) {
		fprintf(stderr, "gentoopad-ui: no Wayland display (WAYLAND_DISPLAY?)\n");
		return 1;
	}
	struct wl_registry *reg = wl_display_get_registry(ui.display);
	wl_registry_add_listener(reg, &registry_listener, NULL);
	wl_display_roundtrip(ui.display);
	if (!ui.compositor || !ui.shm || !ui.layer_shell) {
		fprintf(stderr, "gentoopad-ui: the compositor lacks %s\n",
			!ui.layer_shell ? "wlr-layer-shell" : "wl_compositor or wl_shm");
		return 1;
	}
	if (!ui.toplevels)
		fprintf(stderr, "gentoopad-ui: no wlr-foreign-toplevel-management: no tabs\n");
	if (!ui.vk_manager || !ui.seat || keymap_setup() < 0)
		fprintf(stderr, "gentoopad-ui: no virtual keyboard: the keyboard will not type\n");
	im_setup();
	if (!ui.im)
		fprintf(stderr, "gentoopad-ui: no input-method-v2: the keyboard will not come up for text fields\n");

	/* the background first, for the screen's size; then the edges, in the
	 * order the compositor should stack their zones */
	panel_make(P_BG);
	zwlr_layer_surface_v1_set_size(ui.p[P_BG].layer, 0, 0);
	zwlr_layer_surface_v1_set_exclusive_zone(ui.p[P_BG].layer, -1);
	wl_surface_commit(ui.p[P_BG].surface);
	while (!ui.W && wl_display_dispatch(ui.display) >= 0)
		;
	for (int i = P_TOP; i < P_SHADE; i++)
		panel_make(i);
	relayout();

	ui_status_read(&ui.status, 1);
	int tfd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
	struct itimerspec its = { .it_interval = { 1, 0 }, .it_value = { 1, 0 } };
	timerfd_settime(tfd, 0, &its, NULL);
	unsigned tick = 0;

	ui.repeat_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
	ui.fling_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
	ui.hold_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
	ui.lifted = -1;
	struct pollfd pfd[5] = {
		{ .fd = wl_display_get_fd(ui.display), .events = POLLIN },
		{ .fd = tfd, .events = POLLIN },
		{ .fd = ui.repeat_fd, .events = POLLIN },
		{ .fd = ui.fling_fd, .events = POLLIN },
		{ .fd = ui.hold_fd, .events = POLLIN },
	};
	while (ui.running) {
		if (want_screen_off) {
			want_screen_off = 0;
			screen_off();
		}
		if (ui.dirty)
			redraw_mask(ui.dirty);
		while (wl_display_prepare_read(ui.display) != 0)
			wl_display_dispatch_pending(ui.display);
		wl_display_flush(ui.display);
		if (poll(pfd, 5, -1) < 0) {
			wl_display_cancel_read(ui.display);
			if (errno == EINTR)
				continue;
			break;
		}
		if (pfd[0].revents & POLLIN) {
			if (wl_display_read_events(ui.display) < 0)
				break;
		} else {
			wl_display_cancel_read(ui.display);
		}
		if (pfd[0].revents & (POLLERR | POLLHUP))
			break;
		if (wl_display_dispatch_pending(ui.display) < 0)
			break;

		if (pfd[2].revents & POLLIN) {
			uint64_t n;
			if (read(ui.repeat_fd, &n, sizeof n) > 0)
				repeat_tick();
		}
		if (pfd[3].revents & POLLIN) {
			uint64_t n;
			if (read(ui.fling_fd, &n, sizeof n) > 0)
				fling_tick();
		}
		if (pfd[4].revents & POLLIN) {
			uint64_t n;
			if (read(ui.hold_fd, &n, sizeof n) > 0)
				hold_fired();
		}
		if (pfd[1].revents & POLLIN) {
			uint64_t n;
			if (read(tfd, &n, sizeof n) < 0)
				n = 0;
			/* UI_TEST_TAPS="x,y x,yd ...": a tap (d: a double tap) a second, at screen
			 * coordinates -- for testing where there is no touch screen */
			static const char *taps;
			if (!taps)
				taps = getenv("UI_TEST_TAPS") ? getenv("UI_TEST_TAPS") : "";
			int tx, ty, used;
			if (*taps && sscanf(taps, " %d,%d%n", &tx, &ty, &used) == 2) {
				taps += used;
				int twice = *taps == 'd';	/* "x,yd": a double tap */
				taps += twice;
				int dx = 0;			/* "x,y>dx": a drag sideways */
				if (*taps == '>' && sscanf(taps, ">%d%n", &dx, &used) == 1)
					taps += used;
				/* "x,yp": pressed and held; "x,ym": moved there, then up */
				if (*taps == 'p' || *taps == 'm') {
					if (*taps++ == 'p')
						press(tx, ty);
					else {
						int x0 = ui.x;
						for (int m = 1; m <= 10; m++) {
							ui.x = x0 + (tx - x0) * m / 10;
							ui.y = ty;
							motion();
						}
						release();
					}
					twice = -1;
				}
				for (int k = 0; k <= twice; k++) {
					press(tx, ty);
					for (int m = 1; m <= 10 && dx; m++) {
						ui.x = tx + dx * m / 10;
						motion();
					}
					release();
				}
			}
			struct ui_status old = ui.status;
			ui_status_read(&ui.status, ++tick % 10 == 0);
			if (memcmp(&old, &ui.status, sizeof old))
				ui.dirty |= 1 << P_TOP | 1 << P_RAIL;	/* the clock, the gauges */
		}
	}

	for (int i = 0; i < P_N; i++) {
		buffer_free(&ui.p[i].buf[0]);
		buffer_free(&ui.p[i].buf[1]);
	}
	if (ui.frame)
		cairo_surface_destroy(ui.frame);
	wl_display_disconnect(ui.display);
	return 0;
}
