/* panel.c -- the panels' common part (panel.h): the window, its buffers,
 * touch and the pointer, scrolling with a fling, the long press, the tick,
 * commands, and a few drawing helpers in the frame's manner. */
#define _GNU_SOURCE
#include "panel.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/timerfd.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wayland-client.h>

#include "xdg-shell-client-protocol.h"
#include "text-input-unstable-v3-client-protocol.h"

#include <xkbcommon/xkbcommon.h>

#ifndef UI_DATADIR
#define UI_DATADIR "/usr/share/gentoopad-ui"
#endif

struct buffer {
	struct wl_buffer *wl;
	cairo_surface_t *cs;
	void *data;
	size_t size;
	int w, h, busy;
};

#define NCMD 8
static struct command {
	pid_t pid;
	int fd, out_fd, reaped, status;	/* fd: the process (a pidfd); out_fd: its output */
	void (*done)(const char *out, int status, void *data);
	void *data;
} cmds[NCMD];

double panel_scroll;

static struct {
	const struct panel_ops *ops;
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct xdg_wm_base *wm_base;
	struct wl_seat *seat;
	struct wl_touch *touch;
	struct wl_pointer *pointer;
	struct wl_keyboard *keyboard;
	struct xkb_context *xkb;
	struct xkb_keymap *keymap;
	struct xkb_state *xkb_state;
	struct zwp_text_input_manager_v3 *ti_manager;
	struct zwp_text_input_v3 *ti;
	int ti_entered, ti_want, ti_password, ti_on;
	char ti_commit[256];		/* text the input method sent, till done */
	uint32_t ti_delete;		/* bytes before the cursor to delete, till done */
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;
	struct wl_callback *frame_cb;
	struct buffer buf[2];
	int w, h, pending_w, pending_h, configured, running, dirty;

	char status[256];
	int alarm;
	char title[PATH_MAX + 16];	/* set before the window was there */

	double vel;			/* the fling, px a frame */
	int32_t touch_id;
	int down, scrolling, held, sx, sy, x, y;
	double start_scroll, last_y;
	uint32_t last_t;
	int hold_fd;
} P = { .running = 1, .touch_id = -1, .hold_fd = -1 };

void panel_dirty(void) { P.dirty = 1; }
void panel_quit(void) { P.running = 0; }
int panel_w(void) { return P.w; }
int panel_h(void) { return P.h; }
int panel_pressed(void) { return P.down; }

static double scroll_max(void)
{
	double m = P.ops && P.ops->scroll_max ? P.ops->scroll_max() : 0;
	return m > 0 ? m : 0;
}

void panel_scroll_clamp(void)
{
	double ms = scroll_max();
	if (panel_scroll > ms)
		panel_scroll = ms;
	if (panel_scroll < 0)
		panel_scroll = 0;
}

void panel_set_title(const char *title)
{
	if (P.toplevel)
		xdg_toplevel_set_title(P.toplevel, title);
	else
		snprintf(P.title, sizeof P.title, "%s", title);
}

void panel_scroll_to(double y)
{
	panel_scroll = y;
	P.vel = 0;
	panel_scroll_clamp();
	P.dirty = 1;
}

/* ------------------------------------------------------------ the status */
void panel_say(int alarm, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(P.status, sizeof P.status, fmt, ap);
	va_end(ap);
	P.alarm = alarm;
	P.dirty = 1;
}

#define STATUS 40
int panel_status_h(void) { return P.status[0] ? STATUS : 0; }

void panel_draw_status(cairo_t *cr)
{
	if (!P.status[0])
		return;
	int sy = P.h - STATUS;
	panel_rgb(cr, ui_theme_color(UI_C_BG));	/* over what scrolls beneath */
	cairo_rectangle(cr, 0, sy, P.w, STATUS);
	cairo_fill(cr);
	panel_rgb(cr, ui_theme_color(UI_C_LINE));
	cairo_rectangle(cr, 0, sy, P.w, 1);
	cairo_fill(cr);
	ui_text(cr, NULL, P.status, 17, 1, PANEL_GAP + 8, sy + 9, 0,
		ui_theme_color(P.alarm ? UI_C_ALARM : UI_C_DIM));
}

/* --------------------------------------------------------------- drawing */
void panel_rgb(cairo_t *cr, unsigned c)
{
	cairo_set_source_rgb(cr, (c >> 16 & 0xff) / 255.0, (c >> 8 & 0xff) / 255.0, (c & 0xff) / 255.0);
}

void panel_button(cairo_t *cr, int x, int y, int w, int h, const char *label, int state)
{
	unsigned plate = state == 1 ? ui_theme_color(UI_C_LINE) : state == 2 ? ui_theme_color(UI_C_ACCENT)
		       : ui_theme_color(UI_C_PANEL_HI);
	unsigned text = state == 2 ? ui_theme_color(UI_C_BG) : state == 3 ? ui_theme_color(UI_C_DIM)
		      : ui_theme_color(UI_C_TEXT);
	panel_rgb(cr, plate);
	ui_plate(cr, x, y, w, h, 8, 4);
	cairo_fill(cr);
	double px = h >= 56 ? 22 : 18;
	ui_text(cr, NULL, label, px, 1, x + w / 2.0, y + (h - px * 1.25) / 2, 2, text);
}

void panel_hazard(cairo_t *cr, int x, int y, int w, int h, const char *label, int pressed)
{
	cairo_save(cr);
	ui_plate(cr, x, y, w, h, 8, 4);
	cairo_clip(cr);
	ui_hazard(cr, x, y, w, h);
	/* the label on a plate of its own, so the stripes never cross it */
	int tw = ui_text(cr, NULL, label, 22, 1, -10000, -10000, 0, 0) + 36;
	panel_rgb(cr, ui_theme_color(pressed ? UI_C_LINE : UI_C_BG));
	cairo_rectangle(cr, x + (w - tw) / 2.0, y + 10, tw, h - 20);
	cairo_fill(cr);
	cairo_restore(cr);
	ui_text(cr, NULL, label, 22, 1, x + w / 2.0, y + (h - 27.5) / 2, 2, ui_theme_color(UI_C_ATTN));
}

void panel_bar(cairo_t *cr, int x, int y, int w, int h, double frac, unsigned c)
{
	if (frac < 0)
		frac = 0;
	if (frac > 1)
		frac = 1;
	panel_rgb(cr, ui_theme_color(UI_C_PANEL));
	cairo_rectangle(cr, x, y, w, h);
	cairo_fill(cr);
	panel_rgb(cr, c);
	cairo_rectangle(cr, x, y, round(w * frac), h);
	cairo_fill(cr);
}

void panel_scrollbar(cairo_t *cr, int x, int y, int h, double content_h)
{
	double ms = content_h - h;
	if (ms <= 0)
		return;
	double th = h * h / content_h;
	if (th < 40)
		th = 40;
	double ty = y + (h - th) * (panel_scroll / ms);
	panel_rgb(cr, ui_theme_color(UI_C_ACCENT));
	cairo_rectangle(cr, x - 3, ty, 3, th);
	cairo_fill(cr);
}

/* ----------------------------------------------------------- tap targets */
#define NHIT 128
static struct { int id, x, y, w, h; } hits[NHIT];
static int nhit;

void panel_hit(int id, int x, int y, int w, int h)
{
	if (nhit < NHIT)
		hits[nhit++] = (typeof(hits[0])){ id, x, y, w, h };
}

int panel_hit_at(int x, int y)
{
	for (int i = nhit - 1; i >= 0; i--)	/* the last drawn is on top */
		if (panel_in(x, y, hits[i].x, hits[i].y, hits[i].w, hits[i].h))
			return hits[i].id;
	return -1;
}

int panel_hit_rect(int id, int *x, int *y, int *w, int *h)
{
	for (int i = 0; i < nhit; i++)
		if (hits[i].id == id) {
			*x = hits[i].x; *y = hits[i].y; *w = hits[i].w; *h = hits[i].h;
			return 1;
		}
	return 0;
}

/* -------------------------------------------------------------- commands */
int panel_spawn(const char *cmd, const char *arg, const char *dir)
{
	pid_t pid = fork();
	if (pid == 0) {
		setsid();
		if (dir && chdir(dir) < 0)
			_exit(126);
		int null = open("/dev/null", O_RDWR);
		if (null >= 0) {
			dup2(null, 0);
			if (null > 2)
				close(null);
		}
		if (arg)
			execl("/bin/sh", "sh", "-c", cmd, "sh", arg, (char *)NULL);
		else
			execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	return pid < 0 ? -1 : 0;
}

/* The output goes to a file in memory, not a pipe, and the command is done
 * when its process ends: a daemon it starts may keep the output open for
 * as long as it runs (and a pipe would kill it when the panel went). */
int panel_command(const char *cmd, void (*done)(const char *out, int status, void *data), void *data)
{
	struct command *c = NULL;
	for (int i = 0; i < NCMD && !c; i++)
		if (!cmds[i].pid)
			c = &cmds[i];
	if (!c)
		return -1;
	int out = memfd_create("panel-command", MFD_CLOEXEC);
	if (out < 0)
		return -1;
	pid_t pid = fork();
	if (pid == 0) {
		int null = open("/dev/null", O_RDONLY);
		if (null >= 0)
			dup2(null, 0);
		dup2(out, 1);
		dup2(out, 2);
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	if (pid < 0) {
		close(out);
		return -1;
	}
	int pfd = (int)syscall(SYS_pidfd_open, pid, 0);	/* readable when it ends */
	if (pfd < 0) {
		int st;
		waitpid(pid, &st, 0);	/* no pidfds: wait for it here */
		memset(c, 0, sizeof *c);
		c->pid = pid;
		c->fd = -1;
		c->out_fd = out;
		c->reaped = 1;
		c->status = st;
	} else {
		memset(c, 0, sizeof *c);
		c->pid = pid;
		c->fd = pfd;
		c->out_fd = out;
	}
	c->done = done;
	c->data = data;
	return 0;
}

static void command_end(struct command *c)
{
	if (c->fd >= 0)
		close(c->fd);
	if (!c->reaped) {
		int st;
		if (waitpid(c->pid, &st, 0) == c->pid)
			c->status = st;
	}
	off_t len = lseek(c->out_fd, 0, SEEK_END);
	char *out = malloc(len > 0 ? (size_t)len + 1 : 1);
	ssize_t n = out && len > 0 ? pread(c->out_fd, out, (size_t)len, 0) : 0;
	if (out)
		out[n > 0 ? n : 0] = 0;
	close(c->out_fd);
	int status = WIFEXITED(c->status) ? WEXITSTATUS(c->status) : 128;
	void (*done)(const char *, int, void *) = c->done;
	void *data = c->data;
	memset(c, 0, sizeof *c);
	if (done)
		done(out ? out : "", status, data);
	free(out);
	P.dirty = 1;
}

/* the children: what was spawned, and the commands that ended early */
static void reap(void)
{
	int st;
	pid_t pid;
	while ((pid = waitpid(-1, &st, WNOHANG)) > 0)
		for (int i = 0; i < NCMD; i++)
			if (cmds[i].pid == pid) {
				cmds[i].reaped = 1;
				cmds[i].status = st;
			}
}

/* --------------------------------------------------------------- buffers */
static void buffer_release(void *data, struct wl_buffer *wl)
{
	(void)wl;
	((struct buffer *)data)->busy = 0;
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
	memset(b, 0, sizeof *b);
}

static int buffer_alloc(struct buffer *b, int w, int h)
{
	int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, w);
	b->size = (size_t)stride * h;
	int fd = memfd_create(P.ops->app_id, MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, (off_t)b->size) < 0) {
		if (fd >= 0)
			close(fd);
		return -1;
	}
	b->data = mmap(NULL, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (b->data == MAP_FAILED) {
		close(fd);
		b->data = NULL;
		return -1;
	}
	struct wl_shm_pool *pool = wl_shm_create_pool(P.shm, fd, (int32_t)b->size);
	b->wl = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_buffer_add_listener(b->wl, &buffer_listener, b);
	b->cs = cairo_image_surface_create_for_data(b->data, CAIRO_FORMAT_RGB24, w, h, stride);
	b->w = w;
	b->h = h;
	return 0;
}

static void frame_done(void *d, struct wl_callback *cb, uint32_t t);
static const struct wl_callback_listener frame_listener = { .done = frame_done };

static void redraw(void)
{
	if (!P.configured || !P.w || !P.h)
		return;
	struct buffer *b = !P.buf[0].busy ? &P.buf[0] : !P.buf[1].busy ? &P.buf[1] : NULL;
	if (!b)
		return;		/* both with the compositor: the next frame */
	if (b->wl && (b->w != P.w || b->h != P.h))
		buffer_free(b);
	if (!b->wl && buffer_alloc(b, P.w, P.h) < 0)
		return;
	cairo_t *cr = cairo_create(b->cs);
	nhit = 0;
	P.ops->draw(cr, P.w, P.h);
	cairo_destroy(cr);
	cairo_surface_flush(b->cs);
	wl_surface_attach(P.surface, b->wl, 0, 0);
	wl_surface_damage_buffer(P.surface, 0, 0, P.w, P.h);
	P.frame_cb = wl_surface_frame(P.surface);
	wl_callback_add_listener(P.frame_cb, &frame_listener, NULL);
	wl_surface_commit(P.surface);
	b->busy = 1;
	P.dirty = 0;
}

/* A frame: the fling goes on, slowing (about a second from a fast flick) */
static void frame_done(void *d, struct wl_callback *cb, uint32_t t)
{
	(void)d; (void)t;
	wl_callback_destroy(cb);
	P.frame_cb = NULL;
	if (!P.down && fabs(P.vel) > 0.4) {
		panel_scroll += P.vel;
		P.vel *= 0.95;
		double ms = scroll_max();
		if (panel_scroll < 0 || panel_scroll > ms) {
			panel_scroll = panel_scroll < 0 ? 0 : ms;
			P.vel = 0;
		}
		P.dirty = 1;
	} else
		P.vel = 0;
	if (P.dirty)
		redraw();
}

/* ------------------------------------------------------------------ input */
static void hold_arm(int on)
{
	if (P.hold_fd < 0)
		return;
	struct itimerspec its = { .it_value = { on ? PANEL_HOLD / 1000 : 0, on ? PANEL_HOLD % 1000 * 1000000L : 0 } };
	timerfd_settime(P.hold_fd, 0, &its, NULL);
}

static void press(int x, int y, uint32_t t)
{
	P.down = 1;
	P.scrolling = P.held = 0;
	P.x = P.sx = x;
	P.y = P.sy = y;
	P.vel = 0;
	P.start_scroll = panel_scroll;
	P.last_y = y;
	P.last_t = t;
	if (P.ops->press)
		P.ops->press(x, y);
	if (P.ops->hold)
		hold_arm(1);
	P.dirty = 1;
}

static void motion(int x, int y, uint32_t t)
{
	if (!P.down)
		return;
	P.x = x;
	P.y = y;
	if (!P.scrolling && !P.held && abs(y - P.sy) > PANEL_SLOP &&
	    (!P.ops->drags || P.ops->drags(P.sx, P.sy))) {
		P.scrolling = 1;
		hold_arm(0);
		if (P.ops->cancel)
			P.ops->cancel();
		P.dirty = 1;
	}
	if (!P.scrolling && !P.held && P.ops->motion)
		P.ops->motion(x, y);
	if (P.scrolling) {
		double s = P.start_scroll - (y - P.sy), ms = scroll_max();
		panel_scroll = s < 0 ? 0 : s > ms ? ms : s;
		/* the velocity for the fling, px a frame (16.7 ms), smoothed */
		if (t > P.last_t) {
			double v = -(y - P.last_y) / (double)(t - P.last_t) * 16.7;
			P.vel = 0.6 * v + 0.4 * P.vel;
		}
		P.last_y = y;
		P.last_t = t;
		P.dirty = 1;
	}
}

static void release(uint32_t t)
{
	if (!P.down)
		return;
	P.down = 0;
	hold_arm(0);
	P.dirty = 1;
	if (P.scrolling && t - P.last_t > 80)
		P.vel = 0;	/* the finger stopped before it lifted */
	if (P.ops->release)
		P.ops->release(P.x, P.y, !P.scrolling && !P.held);
}

static void held(void)
{
	if (!P.down || P.scrolling || P.held || abs(P.x - P.sx) > PANEL_SLOP || abs(P.y - P.sy) > PANEL_SLOP)
		return;
	P.held = 1;
	P.ops->hold(P.sx, P.sy);
	P.dirty = 1;
}

static void cancel(void)
{
	P.down = 0;
	hold_arm(0);
	if (P.ops->cancel)
		P.ops->cancel();
	P.dirty = 1;
}

static void touch_down(void *d, struct wl_touch *t, uint32_t serial, uint32_t time,
		       struct wl_surface *s, int32_t id, wl_fixed_t x, wl_fixed_t y)
{
	(void)d; (void)t; (void)serial; (void)s;
	if (P.touch_id != -1)
		return;
	P.touch_id = id;
	press(wl_fixed_to_int(x), wl_fixed_to_int(y), time);
}
static void touch_up(void *d, struct wl_touch *t, uint32_t serial, uint32_t time, int32_t id)
{
	(void)d; (void)t; (void)serial;
	if (id != P.touch_id)
		return;
	P.touch_id = -1;
	release(time);
}
static void touch_motion(void *d, struct wl_touch *t, uint32_t time, int32_t id,
			 wl_fixed_t x, wl_fixed_t y)
{
	(void)d; (void)t;
	if (id == P.touch_id)
		motion(wl_fixed_to_int(x), wl_fixed_to_int(y), time);
}
static void touch_frame(void *d, struct wl_touch *t) { (void)d; (void)t; }
static void touch_cancel(void *d, struct wl_touch *t)
{
	(void)d; (void)t;
	P.touch_id = -1;
	cancel();
}
static void touch_shape(void *d, struct wl_touch *t, int32_t id, wl_fixed_t a, wl_fixed_t b)
{ (void)d; (void)t; (void)id; (void)a; (void)b; }
static void touch_orientation(void *d, struct wl_touch *t, int32_t id, wl_fixed_t o)
{ (void)d; (void)t; (void)id; (void)o; }
static const struct wl_touch_listener touch_listener = {
	.down = touch_down, .up = touch_up, .motion = touch_motion, .frame = touch_frame,
	.cancel = touch_cancel, .shape = touch_shape, .orientation = touch_orientation,
};

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s,
		      wl_fixed_t x, wl_fixed_t y)
{
	(void)d; (void)p; (void)serial; (void)s;
	P.x = wl_fixed_to_int(x);
	P.y = wl_fixed_to_int(y);
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s)
{
	(void)d; (void)p; (void)serial; (void)s;
	if (P.down && P.touch_id == -1)
		cancel();
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t time, wl_fixed_t x, wl_fixed_t y)
{
	(void)d; (void)p;
	if (P.down)
		motion(wl_fixed_to_int(x), wl_fixed_to_int(y), time);
	else {
		P.x = wl_fixed_to_int(x);
		P.y = wl_fixed_to_int(y);
	}
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t time,
		       uint32_t button, uint32_t state)
{
	(void)d; (void)p; (void)serial;
	if (button != 0x110 || P.touch_id != -1)	/* BTN_LEFT */
		return;
	if (state == WL_POINTER_BUTTON_STATE_PRESSED)
		press(P.x, P.y, time);
	else
		release(time);
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t v)
{
	(void)d; (void)p; (void)t;
	if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL)
		return;
	panel_scroll += wl_fixed_to_double(v) * 4;
	panel_scroll_clamp();
	P.dirty = 1;
}
/* wl_seat version 5 sends these too: every listener must be there */
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a)
{ (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v)
{ (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener pointer_listener = {
	.enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button,
	.axis = ptr_axis, .frame = ptr_frame, .axis_source = ptr_axis_source,
	.axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete,
};

/* ------------------------------------------------------------ text input */
static void ti_apply(void)
{
	if (!P.ti || !P.ti_entered)
		return;
	if (P.ti_want && !P.ti_on) {
		zwp_text_input_v3_enable(P.ti);
		zwp_text_input_v3_set_content_type(P.ti,
			P.ti_password ? ZWP_TEXT_INPUT_V3_CONTENT_HINT_SENSITIVE_DATA |
					ZWP_TEXT_INPUT_V3_CONTENT_HINT_HIDDEN_TEXT : 0,
			P.ti_password ? ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_PASSWORD
				      : ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NORMAL);
		zwp_text_input_v3_commit(P.ti);
		P.ti_on = 1;
	} else if (!P.ti_want && P.ti_on) {
		zwp_text_input_v3_disable(P.ti);
		zwp_text_input_v3_commit(P.ti);
		P.ti_on = 0;
	}
}

void panel_text_focus(int on, int password)
{
	P.ti_want = on;
	P.ti_password = password;
	ti_apply();
}

static void ti_enter(void *d, struct zwp_text_input_v3 *t, struct wl_surface *s)
{
	(void)d; (void)t; (void)s;
	P.ti_entered = 1;
	P.ti_on = 0;
	ti_apply();
}
static void ti_leave(void *d, struct zwp_text_input_v3 *t, struct wl_surface *s)
{
	(void)d; (void)s;
	if (P.ti_on) {
		zwp_text_input_v3_disable(t);
		zwp_text_input_v3_commit(t);
	}
	P.ti_entered = P.ti_on = 0;
}
static void ti_preedit(void *d, struct zwp_text_input_v3 *t, const char *s, int32_t b, int32_t e)
{ (void)d; (void)t; (void)s; (void)b; (void)e; }
static void ti_commit_string(void *d, struct zwp_text_input_v3 *t, const char *s)
{
	(void)d; (void)t;
	size_t n = strlen(P.ti_commit);
	if (s)
		snprintf(P.ti_commit + n, sizeof P.ti_commit - n, "%s", s);
}
static void ti_delete(void *d, struct zwp_text_input_v3 *t, uint32_t before, uint32_t after)
{
	(void)d; (void)t; (void)after;
	P.ti_delete += before;
}
static void ti_done(void *d, struct zwp_text_input_v3 *t, uint32_t serial)
{
	(void)d; (void)t; (void)serial;
	/* deleting first, then the new text, as the protocol orders it; a
	 * byte count is good enough for one character at a time */
	for (; P.ti_delete && P.ops->key; P.ti_delete--)
		P.ops->key(NULL, XKB_KEY_BackSpace);
	P.ti_delete = 0;
	if (P.ti_commit[0] && P.ops->key && P.ti_want)
		P.ops->key(P.ti_commit, 0);
	P.ti_commit[0] = 0;
	P.dirty = 1;
}
static const struct zwp_text_input_v3_listener ti_listener = {
	.enter = ti_enter, .leave = ti_leave, .preedit_string = ti_preedit,
	.commit_string = ti_commit_string, .delete_surrounding_text = ti_delete, .done = ti_done,
};

/* ------------------------------------------------------------ the keyboard
 * The frame's virtual keyboard (what is not text: Backspace, Return) and a
 * real one, through its keymap. */
static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t format, int32_t fd, uint32_t size)
{
	(void)d; (void)k;
	if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		close(fd);
		return;
	}
	char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (map == MAP_FAILED)
		return;
	if (!P.xkb)
		P.xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_keymap *km = P.xkb ? xkb_keymap_new_from_string(P.xkb, map, XKB_KEYMAP_FORMAT_TEXT_V1,
								     XKB_KEYMAP_COMPILE_NO_FLAGS) : NULL;
	munmap(map, size);
	if (!km)
		return;
	if (P.xkb_state)
		xkb_state_unref(P.xkb_state);
	if (P.keymap)
		xkb_keymap_unref(P.keymap);
	P.keymap = km;
	P.xkb_state = xkb_state_new(km);
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s, struct wl_array *keys)
{ (void)d; (void)k; (void)serial; (void)s; (void)keys; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s)
{ (void)d; (void)k; (void)serial; (void)s; }
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state)
{
	(void)d; (void)k; (void)serial; (void)time;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !P.xkb_state || !P.ops->key || !P.ti_want)
		return;
	xkb_keycode_t kc = key + 8;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(P.xkb_state, kc);
	char text[16];
	int n = xkb_state_key_get_utf8(P.xkb_state, kc, text, sizeof text);
	if (n > 0 && (unsigned char)text[0] >= 0x20 && text[0] != 0x7f)
		P.ops->key(text, sym);
	else
		P.ops->key(NULL, sym);
	P.dirty = 1;
}
static void kb_modifiers(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t dep, uint32_t lat,
			 uint32_t lock, uint32_t group)
{
	(void)d; (void)k; (void)serial;
	if (P.xkb_state)
		xkb_state_update_mask(P.xkb_state, dep, lat, lock, 0, 0, group);
}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t rate, int32_t delay)
{ (void)d; (void)k; (void)rate; (void)delay; }
static const struct wl_keyboard_listener keyboard_listener = {
	.keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key,
	.modifiers = kb_modifiers, .repeat_info = kb_repeat,
};

static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps)
{
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_TOUCH) && !P.touch) {
		P.touch = wl_seat_get_touch(seat);
		wl_touch_add_listener(P.touch, &touch_listener, NULL);
	} else if (!(caps & WL_SEAT_CAPABILITY_TOUCH) && P.touch) {
		wl_touch_release(P.touch);
		P.touch = NULL;
	}
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !P.keyboard && P.ops->key) {
		P.keyboard = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(P.keyboard, &keyboard_listener, NULL);
	} else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && P.keyboard) {
		wl_keyboard_release(P.keyboard);
		P.keyboard = NULL;
	}
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !P.pointer) {
		P.pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(P.pointer, &pointer_listener, NULL);
	} else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && P.pointer) {
		wl_pointer_release(P.pointer);
		P.pointer = NULL;
	}
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { .capabilities = seat_caps, .name = seat_name };

/* ------------------------------------------------------------- the window */
static void wm_ping(void *d, struct xdg_wm_base *b, uint32_t serial)
{
	(void)d;
	xdg_wm_base_pong(b, serial);
}
static const struct xdg_wm_base_listener wm_base_listener = { .ping = wm_ping };

static void xs_configure(void *d, struct xdg_surface *s, uint32_t serial)
{
	(void)d;
	xdg_surface_ack_configure(s, serial);
	P.w = P.pending_w > 0 ? P.pending_w : 768;
	P.h = P.pending_h > 0 ? P.pending_h : 900;
	P.configured = 1;
	panel_scroll_clamp();
	P.dirty = 1;
}
static const struct xdg_surface_listener xs_listener = { .configure = xs_configure };

static void tl_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *st)
{
	(void)d; (void)t; (void)st;
	P.pending_w = w;
	P.pending_h = h;
}
static void tl_close(void *d, struct xdg_toplevel *t)
{
	(void)d; (void)t;
	P.running = 0;
}
static void tl_bounds(void *d, struct xdg_toplevel *t, int32_t w, int32_t h)
{ (void)d; (void)t; (void)w; (void)h; }
static void tl_caps(void *d, struct xdg_toplevel *t, struct wl_array *c) { (void)d; (void)t; (void)c; }
static const struct xdg_toplevel_listener tl_listener = {
	.configure = tl_configure, .close = tl_close,
	.configure_bounds = tl_bounds, .wm_capabilities = tl_caps,
};

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t v)
{
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name))
		P.compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name))
		P.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) {
		P.wm_base = wl_registry_bind(r, name, &xdg_wm_base_interface, v < 5 ? v : 5);
		xdg_wm_base_add_listener(P.wm_base, &wm_base_listener, NULL);
	} else if (!strcmp(iface, wl_seat_interface.name) && !P.seat) {
		P.seat = wl_registry_bind(r, name, &wl_seat_interface, v < 5 ? v : 5);
		wl_seat_add_listener(P.seat, &seat_listener, NULL);
	} else if (!strcmp(iface, zwp_text_input_manager_v3_interface.name))
		P.ti_manager = wl_registry_bind(r, name, &zwp_text_input_manager_v3_interface, 1);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) { (void)d; (void)r; (void)name; }
static const struct wl_registry_listener registry_listener = {
	.global = reg_global, .global_remove = reg_remove,
};

static const char *data_file(const char *argv0, const char *name, char *buf, size_t n)
{
	/* beside the program when run from the source tree, else installed */
	const char *slash = strrchr(argv0, '/');
	snprintf(buf, n, "%.*s%s", slash ? (int)(slash - argv0 + 1) : 0, argv0, name);
	if (access(buf, R_OK) == 0)
		return buf;
	snprintf(buf, n, UI_DATADIR "/%s", name);
	return buf;
}

/* UI_TEST_TAPS="x,y x,y/dy x,yh ...": a tap a second (/dy: a drag of dy px
 * instead, for scrolling; h: held a second) -- for testing where there is
 * no touch screen */
static const char *test_taps;
static int test_holding;

static void test_step(void)
{
	static uint32_t t = 1000;
	t += 2000;
	if (test_holding) {
		test_holding = 0;
		release(t);
		return;
	}
	int x, y, dy = 0, used = 0;
	if (!test_taps || sscanf(test_taps, " %d,%d%n", &x, &y, &used) != 2)
		return;
	test_taps += used;
	if (*test_taps == '/' && sscanf(test_taps, "/%d%n", &dy, &used) == 1)
		test_taps += used;
	press(x, y, t);
	if (*test_taps == 'h') {	/* held: released on the next step */
		test_taps++;
		test_holding = 1;
		return;
	}
	for (int k = 1; k <= 10 && dy; k++)
		motion(x, y + dy * k / 10, t + (uint32_t)k * 16);
	release(t + (dy ? 170 : 50));
}

int panel_main(const struct panel_ops *ops, int argc, char **argv)
{
	(void)argc;
	P.ops = ops;
	char font[PATH_MAX], emblem[PATH_MAX];
	ui_init(data_file(argv[0], "fonts/Antonio-VF.ttf", font, sizeof font),
		data_file(argv[0], "assets/emblem.png", emblem, sizeof emblem));
	if (getenv("UI_THEME") && !strcmp(getenv("UI_THEME"), "phosphor"))
		ui_set_theme(UI_THEME_PHOSPHOR);

	P.display = wl_display_connect(NULL);
	if (!P.display) {
		fprintf(stderr, "%s: no Wayland display\n", ops->app_id);
		return 1;
	}
	struct wl_registry *reg = wl_display_get_registry(P.display);
	wl_registry_add_listener(reg, &registry_listener, NULL);
	wl_display_roundtrip(P.display);
	if (!P.compositor || !P.shm || !P.wm_base) {
		fprintf(stderr, "%s: the compositor lacks xdg-shell or wl_shm\n", ops->app_id);
		return 1;
	}

	if (P.ti_manager && P.seat && ops->key) {
		P.ti = zwp_text_input_manager_v3_get_text_input(P.ti_manager, P.seat);
		zwp_text_input_v3_add_listener(P.ti, &ti_listener, NULL);
	}
	P.surface = wl_compositor_create_surface(P.compositor);
	P.xdg_surface = xdg_wm_base_get_xdg_surface(P.wm_base, P.surface);
	xdg_surface_add_listener(P.xdg_surface, &xs_listener, NULL);
	P.toplevel = xdg_surface_get_toplevel(P.xdg_surface);
	xdg_toplevel_add_listener(P.toplevel, &tl_listener, NULL);
	xdg_toplevel_set_app_id(P.toplevel, ops->app_id);
	xdg_toplevel_set_title(P.toplevel, P.title[0] ? P.title : ops->title);
	wl_surface_commit(P.surface);

	enum { FD_WL, FD_HOLD, FD_TICK, FD_TEST, FD_CMD };
	struct pollfd pfd[FD_CMD + NCMD];
	P.hold_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
	int tick_fd = -1, test_fd = -1;
	if (ops->tick && ops->tick_ms > 0) {
		tick_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
		struct timespec iv = { ops->tick_ms / 1000, ops->tick_ms % 1000 * 1000000L };
		struct itimerspec its = { .it_interval = iv, .it_value = iv };
		timerfd_settime(tick_fd, 0, &its, NULL);
	}
	test_taps = getenv("UI_TEST_TAPS");
	if (test_taps && *test_taps) {
		test_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
		struct itimerspec its = { .it_interval = { 1, 0 }, .it_value = { 1, 0 } };
		timerfd_settime(test_fd, 0, &its, NULL);
	}

	while (P.running) {
		reap();
		if (P.dirty && !P.frame_cb)
			redraw();
		while (wl_display_prepare_read(P.display) != 0)
			wl_display_dispatch_pending(P.display);
		wl_display_flush(P.display);
		pfd[FD_WL] = (struct pollfd){ .fd = wl_display_get_fd(P.display), .events = POLLIN };
		pfd[FD_HOLD] = (struct pollfd){ .fd = P.hold_fd, .events = POLLIN };
		pfd[FD_TICK] = (struct pollfd){ .fd = tick_fd, .events = POLLIN };
		pfd[FD_TEST] = (struct pollfd){ .fd = test_fd, .events = POLLIN };
		int ended = 0;	/* a command already over (no pidfd): at once */
		for (int i = 0; i < NCMD; i++) {
			pfd[FD_CMD + i] = (struct pollfd){ .fd = cmds[i].pid ? cmds[i].fd : -1, .events = POLLIN };
			ended |= cmds[i].pid && cmds[i].fd < 0;
		}
		/* children that were spawned end without a word: look in now and then */
		if (poll(pfd, FD_CMD + NCMD, ended ? 0 : 5000) < 0) {
			wl_display_cancel_read(P.display);
			if (errno == EINTR)
				continue;
			break;
		}
		if (pfd[FD_WL].revents & POLLIN) {
			if (wl_display_read_events(P.display) < 0)
				break;
		} else
			wl_display_cancel_read(P.display);
		if (pfd[FD_WL].revents & (POLLERR | POLLHUP) || wl_display_dispatch_pending(P.display) < 0)
			break;
		uint64_t n;
		if ((pfd[FD_HOLD].revents & POLLIN) && read(P.hold_fd, &n, sizeof n) > 0)
			held();
		if ((pfd[FD_TICK].revents & POLLIN) && read(tick_fd, &n, sizeof n) > 0)
			ops->tick();
		if ((pfd[FD_TEST].revents & POLLIN) && read(test_fd, &n, sizeof n) > 0)
			test_step();	/* a held test press is released on the next */
		for (int i = 0; i < NCMD; i++)
			if (cmds[i].pid && (cmds[i].fd < 0 || (pfd[FD_CMD + i].revents & (POLLIN | POLLHUP | POLLERR))))
				command_end(&cmds[i]);
	}

	buffer_free(&P.buf[0]);
	buffer_free(&P.buf[1]);
	wl_display_disconnect(P.display);
	return 0;
}
