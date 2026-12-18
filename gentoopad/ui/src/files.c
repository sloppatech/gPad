/* files.c -- gentoopad-files: the file panel, 02 FS (docs/fs-panel.md).
 *
 * A window like any other (an xdg toplevel, app_id gentoopad-files): the
 * frame gives it a tab, labwc maximises it.  It draws with the frame's
 * code (draw.c), so it has the frame's look.
 *
 *   the path bar   the root (WORKSPACE, TRASH, MEDIA, SYSTEM), then the
 *                  folders down to this one: plates, each a tap target
 *   the list       rows 64 px high (Parhi et al. 2006), folders first; a
 *                  type tick at the left, as on the rail
 *   the status     a line at the bottom, only when there is something to say
 *
 * A tap (lift-off on the row it went down on) opens; a drag scrolls, with a
 * fling.  Files open with the command /etc/gentoopad/open.conf gives them.
 *
 *   gentoopad-files [FOLDER] */
#define _GNU_SOURCE
#include "panel.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define BAR    64	/* the path bar */
#define ROW    PANEL_ROW
#define GAP    PANEL_GAP

enum kind { K_DIR, K_TEXT, K_PDF, K_IMAGE, K_EXEC, K_OTHER, K_ROOT };

struct entry {
	char *name;		/* shown */
	char *path;		/* roots only: where it goes */
	enum kind kind;
	off_t size;
	time_t mtime;
	int dim;		/* SYSTEM: there, but last and quiet */
};

struct crumb {
	char label[96];
	char path[PATH_MAX];
	int root;		/* the first: it opens the root picker */
	int x, w;
};

static struct {
	char cwd[PATH_MAX];
	int roots;			/* showing the root picker */
	struct entry *e;
	int n;
	struct crumb crumb[24];
	int ncrumb;
	int w;				/* the window's, for the path bar */
	int pressed_row, pressed_crumb;
} F = { .pressed_row = -1, .pressed_crumb = -1 };

static const char *home(void)
{
	const char *h = getenv("HOME");
	return h && *h ? h : "/";
}

static void trash_dir(char *out, size_t n)
{
	const char *d = getenv("XDG_DATA_HOME");
	if (d && *d)
		snprintf(out, n, "%s/Trash/files", d);
	else
		snprintf(out, n, "%s/.local/share/Trash/files", home());
}

#define say panel_say

/* --------------------------------------------------------------- listing */
static const char *ext_of(const char *name)
{
	const char *d = strrchr(name, '.');
	return d && d != name ? d + 1 : "";
}

static int ext_in(const char *ext, const char *list)
{
	size_t n = strlen(ext);
	if (!n)
		return 0;
	for (const char *p = list; *p;) {
		const char *c = strchr(p, ',');
		size_t len = c ? (size_t)(c - p) : strlen(p);
		if (len == n && !strncasecmp(p, ext, n))
			return 1;
		p += len + (c != NULL);
	}
	return 0;
}

static enum kind kind_of(const char *name, const struct stat *st)
{
	if (S_ISDIR(st->st_mode))
		return K_DIR;
	const char *e = ext_of(name);
	if (ext_in(e, "pdf"))
		return K_PDF;
	if (ext_in(e, "png,jpg,jpeg,gif,webp,bmp,svg,tif,tiff"))
		return K_IMAGE;
	if (ext_in(e, "txt,md,rst,c,h,cc,cpp,hpp,py,sh,conf,ini,cfg,json,xml,html,css,js,ts,"
		      "log,toml,yaml,yml,ebuild,eclass,patch,diff,rs,go,lua,odin,mk,tex,csv"))
		return K_TEXT;
	if (st->st_mode & 0111)
		return K_EXEC;
	return K_OTHER;
}

static void entries_free(void)
{
	for (int i = 0; i < F.n; i++) {
		free(F.e[i].name);
		free(F.e[i].path);
	}
	free(F.e);
	F.e = NULL;
	F.n = 0;
}

static struct entry *entry_add(void)
{
	static int cap;
	if (!F.e)
		cap = 0;
	if (F.n == cap) {
		cap = cap ? cap * 2 : 64;
		F.e = realloc(F.e, (size_t)cap * sizeof *F.e);
		if (!F.e) {
			perror("gentoopad-files");
			exit(1);
		}
	}
	struct entry *e = &F.e[F.n++];
	memset(e, 0, sizeof *e);
	return e;
}

static int entry_cmp(const void *a, const void *b)
{
	const struct entry *x = a, *y = b;
	if ((x->kind == K_DIR) != (y->kind == K_DIR))
		return x->kind == K_DIR ? -1 : 1;
	return strcasecmp(x->name, y->name);
}

/* The root picker: where the work is, first */
static void list_roots(void)
{
	entries_free();
	F.roots = 1;
	struct entry *e = entry_add();
	e->name = strdup("WORKSPACE");
	e->path = strdup(home());
	e->kind = K_ROOT;
	char t[PATH_MAX];
	trash_dir(t, sizeof t);
	struct stat st;
	if (stat(t, &st) == 0) {
		e = entry_add();
		e->name = strdup("TRASH");
		e->path = strdup(t);
		e->kind = K_ROOT;
	}
	/* removable media: what is mounted under /media, /run/media, /mnt */
	FILE *m = fopen("/proc/mounts", "r");
	char line[1024], dev[256], dir[512];
	while (m && fgets(line, sizeof line, m))
		if (sscanf(line, "%255s %511s", dev, dir) == 2 &&
		    (!strncmp(dir, "/media/", 7) || !strncmp(dir, "/run/media/", 11) ||
		     !strncmp(dir, "/mnt/", 5))) {
			const char *b = strrchr(dir, '/');
			char label[128];
			snprintf(label, sizeof label, "MEDIA %.100s", b ? b + 1 : dir);
			for (char *p = label; *p; p++)
				*p = (char)toupper((unsigned char)*p);
			e = entry_add();
			e->name = strdup(label);
			e->path = strdup(dir);
			e->kind = K_ROOT;
		}
	if (m)
		fclose(m);
	e = entry_add();
	e->name = strdup("SYSTEM");
	e->path = strdup("/");
	e->kind = K_ROOT;
	e->dim = 1;
}

/* The roots a path is under, most specific first */
static const char *root_of(const char *path, char *label, size_t n)
{
	static char t[PATH_MAX];
	trash_dir(t, sizeof t);
	size_t tl = strlen(t), hl = strlen(home());
	if (!strncmp(path, t, tl) && (path[tl] == '/' || !path[tl])) {
		snprintf(label, n, "TRASH");
		return t;
	}
	if (strcmp(home(), "/") && !strncmp(path, home(), hl) && (path[hl] == '/' || !path[hl])) {
		snprintf(label, n, "WORKSPACE");
		return home();
	}
	snprintf(label, n, "SYSTEM");
	return "/";
}

static void crumbs_build(void)
{
	F.ncrumb = 0;
	struct crumb *c = &F.crumb[F.ncrumb++];
	if (F.roots) {
		snprintf(c->label, sizeof c->label, "ROOTS");
		c->path[0] = 0;
		c->root = 1;
		return;
	}
	const char *root = root_of(F.cwd, c->label, sizeof c->label);
	snprintf(c->path, sizeof c->path, "%s", root);
	c->root = 1;
	/* each folder below the root */
	size_t rl = strcmp(root, "/") ? strlen(root) : 0;
	const char *p = F.cwd + rl;
	while (*p == '/')
		p++;
	while (*p && F.ncrumb < (int)(sizeof F.crumb / sizeof F.crumb[0])) {
		const char *s = strchr(p, '/');
		size_t len = s ? (size_t)(s - F.cwd) : strlen(F.cwd);
		c = &F.crumb[F.ncrumb++];
		memset(c, 0, sizeof *c);
		snprintf(c->label, sizeof c->label, "%.*s", (int)(s ? (size_t)(s - p) : strlen(p)), p);
		if (len > sizeof c->path - 1)
			len = sizeof c->path - 1;
		memcpy(c->path, F.cwd, len);	/* the path down to this folder */
		c->path[len] = 0;
		p = s ? s + 1 : p + strlen(p);
		while (*p == '/')
			p++;
	}
}

static void go(const char *path)
{
	char real[PATH_MAX];
	if (!realpath(path, real)) {
		say(1, "%s: %s", path, strerror(errno));
		return;
	}
	DIR *d = opendir(real);
	if (!d) {
		say(1, "%s: %s", real, strerror(errno));
		return;
	}
	entries_free();
	F.roots = 0;
	snprintf(F.cwd, sizeof F.cwd, "%s", real);
	struct dirent *de;
	while ((de = readdir(d))) {
		if (de->d_name[0] == '.')	/* hidden, and . and .. */
			continue;
		struct stat st;
		if (fstatat(dirfd(d), de->d_name, &st, 0) < 0 &&
		    fstatat(dirfd(d), de->d_name, &st, AT_SYMLINK_NOFOLLOW) < 0)
			continue;
		struct entry *e = entry_add();
		e->name = strdup(de->d_name);
		e->kind = kind_of(de->d_name, &st);
		e->size = st.st_size;
		e->mtime = st.st_mtime;
	}
	closedir(d);
	qsort(F.e, (size_t)F.n, sizeof *F.e, entry_cmp);
	panel_scroll_to(0);
	say(0, "%s", "");
	char title[PATH_MAX + 8];
	snprintf(title, sizeof title, "files: %s", F.cwd);
	panel_set_title(title);
	panel_dirty();
}

static void show_roots(void)
{
	list_roots();
	panel_scroll_to(0);
	say(0, "%s", "");
	panel_dirty();
}

/* --------------------------------------------------------------- opening */
static int reads_as_text(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return 0;
	char b[2048];
	size_t n = fread(b, 1, sizeof b, f);
	fclose(f);
	return n > 0 && !memchr(b, 0, n);
}

/* The command for a file: the first matching line of the user's open.conf,
 * then the system's, then the built-in table (the same as the shipped file) */
static int open_cmd_from(const char *conf, const char *name, int text, char *cmd, size_t n)
{
	FILE *f = fopen(conf, "r");
	if (!f)
		return 0;
	char line[1024];
	int found = 0;
	while (!found && fgets(line, sizeof line, f)) {
		char *p = line;
		while (isspace((unsigned char)*p))
			p++;
		if (!*p || *p == '#')
			continue;
		char *sp = p;
		while (*sp && !isspace((unsigned char)*sp))
			sp++;
		if (!*sp)
			continue;
		*sp++ = 0;
		while (isspace((unsigned char)*sp))
			sp++;
		sp[strcspn(sp, "\n")] = 0;
		if (!strcmp(p, "*") || (!strcmp(p, "*text") && text) || ext_in(ext_of(name), p)) {
			snprintf(cmd, n, "%s", sp);
			found = 1;
		}
	}
	fclose(f);
	return found;
}

static void open_file(const struct entry *e)
{
	char path[PATH_MAX * 2], cmd[1024], conf[PATH_MAX];
	snprintf(path, sizeof path, "%s/%s", strcmp(F.cwd, "/") ? F.cwd : "", e->name);
	int text = e->kind == K_TEXT || (e->kind != K_PDF && e->kind != K_IMAGE && reads_as_text(path));
	const char *xdg = getenv("XDG_CONFIG_HOME");
	if (xdg && *xdg)
		snprintf(conf, sizeof conf, "%s/gentoopad/open.conf", xdg);
	else
		snprintf(conf, sizeof conf, "%s/.config/gentoopad/open.conf", home());
	if (!open_cmd_from(conf, e->name, text, cmd, sizeof cmd) &&
	    !open_cmd_from("/etc/gentoopad/open.conf", e->name, text, cmd, sizeof cmd)) {
		if (e->kind == K_PDF)
			snprintf(cmd, sizeof cmd, "mupdf \"$1\"");
		else if (e->kind == K_IMAGE)
			snprintf(cmd, sizeof cmd, "imv \"$1\"");
		else if (text)
			snprintf(cmd, sizeof cmd, "foot -T edit -e \"${EDITOR:-micro}\" \"$1\"");
		else
			snprintf(cmd, sizeof cmd, "foot -T view -e less \"$1\"");
	}
	if (panel_spawn(cmd, path, F.cwd) < 0)
		say(1, "fork: %s", strerror(errno));
	else
		say(0, "OPENING %s", e->name);
}

/* --------------------------------------------------------------- drawing */
#define rgb panel_rgb

/* the type ticks: the rail's hues; a folder is the accent */
static unsigned tick_color(const struct entry *e)
{
	switch (e->kind) {
	case K_DIR: case K_ROOT: return e->dim ? ui_theme_color(UI_C_LINE) : ui_theme_color(UI_C_ACCENT);
	case K_TEXT:  return 0xe8c39e;
	case K_PDF:   return 0xc4441f;
	case K_IMAGE: return 0xffb347;
	case K_EXEC:  return 0x9aa6b0;
	default:      return ui_theme_color(UI_C_LINE);
	}
}

static int list_y(void) { return BAR + GAP; }
static int list_h(void) { return panel_h() - list_y() - panel_status_h(); }
static double max_scroll(void)
{
	double m = (double)F.n * ROW - list_h();
	return m > 0 ? m : 0;
}

static void human(off_t n, char *out, size_t sz)
{
	const char *u[] = { "B", "KB", "MB", "GB", "TB" };
	double v = (double)n;
	int i = 0;
	while (v >= 1024 && i < 4) {
		v /= 1024;
		i++;
	}
	snprintf(out, sz, i ? "%.1f %s" : "%.0f %s", v, u[i]);
}

/* the path bar's plates; when they do not fit, the first folders give way
 * to a "..." plate (it goes to the last folder it hides) */
static void crumbs_layout(cairo_t *cr)
{
	int x = GAP, pad = 18;
	for (int i = 0; i < F.ncrumb; i++) {
		struct crumb *c = &F.crumb[i];
		int tw = ui_text(cr, NULL, c->label, 20, 1, -10000, -10000, 0, 0);
		c->w = tw + 2 * pad;
		if (c->w < 64)
			c->w = 64;
	}
	int total = GAP;
	for (int i = 0; i < F.ncrumb; i++)
		total += F.crumb[i].w + GAP;
	while (total > F.w && F.ncrumb > 2) {
		/* fold crumb 1 into an ellipsis */
		struct crumb *c = &F.crumb[1];
		if (strcmp(c->label, "\u2026")) {
			total -= c->w;
			snprintf(c->label, sizeof c->label, "\u2026");
			c->w = 64;
			total += c->w;
			continue;
		}
		if (F.ncrumb <= 3)
			break;
		/* the ellipsis swallows the next one (and goes where it went) */
		total -= F.crumb[2].w + GAP;
		snprintf(c->path, sizeof c->path, "%s", F.crumb[2].path);
		memmove(&F.crumb[2], &F.crumb[3], (size_t)(F.ncrumb - 3) * sizeof F.crumb[0]);
		F.ncrumb--;
	}
	for (int i = 0; i < F.ncrumb; i++) {
		F.crumb[i].x = x;
		x += F.crumb[i].w + GAP;
	}
}

static void draw(cairo_t *cr, int w, int h)
{
	(void)h;
	F.w = w;
	unsigned bg = ui_theme_color(UI_C_BG), panel = ui_theme_color(UI_C_PANEL);
	unsigned hi = ui_theme_color(UI_C_PANEL_HI), line = ui_theme_color(UI_C_LINE);
	unsigned text = ui_theme_color(UI_C_TEXT), dim = ui_theme_color(UI_C_DIM);
	unsigned acc = ui_theme_color(UI_C_ACCENT);

	rgb(cr, bg);
	cairo_paint(cr);

	/* the path bar: the last plate is where we are (the accent, as the
	 * active tab); the first, the root, a little apart */
	crumbs_build();
	crumbs_layout(cr);
	for (int i = 0; i < F.ncrumb; i++) {
		const struct crumb *c = &F.crumb[i];
		int here = i == F.ncrumb - 1, pr = i == F.pressed_crumb;
		rgb(cr, pr ? line : here ? acc : hi);
		ui_plate(cr, c->x, GAP, c->w, BAR - 2 * GAP, 8, 4);
		cairo_fill(cr);
		ui_text(cr, NULL, c->label, 20, 1, c->x + c->w / 2.0, GAP + 12, 2,
			here && !pr ? bg : c->root ? acc : text);
	}
	rgb(cr, line);
	cairo_rectangle(cr, 0, BAR, F.w, 1);
	cairo_fill(cr);

	/* the list */
	int ly = list_y(), lh = list_h();
	cairo_save(cr);
	cairo_rectangle(cr, 0, ly, F.w, lh);
	cairo_clip(cr);
	int first = (int)(panel_scroll / ROW);
	for (int i = first < 0 ? 0 : first; i < F.n; i++) {
		double y = ly + (double)i * ROW - panel_scroll;
		if (y > ly + lh)
			break;
		const struct entry *e = &F.e[i];
		if (i == F.pressed_row) {
			rgb(cr, panel);
			cairo_rectangle(cr, 0, y, F.w, ROW);
			cairo_fill(cr);
		}
		rgb(cr, tick_color(e));
		cairo_rectangle(cr, GAP, y + 10, 6, ROW - 20);
		cairo_fill(cr);
		int dirlike = e->kind == K_DIR || e->kind == K_ROOT;
		if (e->kind == K_ROOT)
			ui_text(cr, NULL, e->name, 26, 1, GAP + 22, y + 15, 0, e->dim ? dim : text);
		else
			ui_text(cr, "Liberation Sans", e->name, 20, 0, GAP + 22, y + 19, 0, text);
		if (dirlike)
			ui_text(cr, NULL, "\u203a", 30, 1, F.w - GAP - 16, y + 12, 2, dim);
		else {
			char sz[32], when[32], meta[80];
			human(e->size, sz, sizeof sz);
			struct tm tm;
			localtime_r(&e->mtime, &tm);
			strftime(when, sizeof when, "%d.%m.%Y", &tm);
			snprintf(meta, sizeof meta, "%s  \u00b7  %s", sz, when);
			/* the meta's own plate: the name runs under it, not into it */
			int mw = ui_text(cr, NULL, meta, 16, 0, -10000, -10000, 0, 0) + 28;
			rgb(cr, i == F.pressed_row ? panel : bg);
			cairo_rectangle(cr, F.w - GAP - mw, y + 2, mw, ROW - 4);
			cairo_fill(cr);
			ui_text(cr, NULL, meta, 16, 0, F.w - GAP - 8, y + 22, 1, dim);
		}
		rgb(cr, line);
		cairo_rectangle(cr, GAP + 22, y + ROW - 1, F.w - 2 * GAP - 22, 1);
		cairo_fill(cr);
	}
	if (!F.n)
		ui_text(cr, NULL, "EMPTY", 30, 1, F.w / 2.0, ly + 60, 2, dim);
	/* where in the list: a thin bar at the right, only when it scrolls */
	double ms = max_scroll();
	if (ms > 0) {
		double th = lh * lh / ((double)F.n * ROW);
		if (th < 40)
			th = 40;
		double ty = ly + (lh - th) * (panel_scroll / ms);
		rgb(cr, acc);
		cairo_rectangle(cr, F.w - 3, ty, 3, th);
		cairo_fill(cr);
	}
	cairo_restore(cr);

	panel_draw_status(cr);
}

/* ------------------------------------------------------------------ input */
static int row_at(int y)
{
	if (y < list_y() || y >= list_y() + list_h())
		return -1;
	int r = (int)((y - list_y() + panel_scroll) / ROW);
	return r < F.n ? r : -1;
}

/* the nearest plate in the bar: the gaps go to a plate */
static int crumb_at(int x, int y)
{
	if (y >= BAR)
		return -1;
	int best = -1, bd = 1 << 30;
	for (int i = 0; i < F.ncrumb; i++) {
		const struct crumb *c = &F.crumb[i];
		int d = x < c->x ? c->x - x : x >= c->x + c->w ? x - c->x - c->w + 1 : 0;
		if (d < bd) {
			bd = d;
			best = i;
		}
	}
	return bd <= GAP ? best : -1;
}

static void press(int x, int y)
{
	F.pressed_crumb = crumb_at(x, y);
	F.pressed_row = F.pressed_crumb < 0 ? row_at(y) : -1;
}

/* a drag scrolls the list, not the path bar */
static int drags(int x, int y)
{
	(void)y;
	return crumb_at(x, y) < 0;
}

static void cancel(void)
{
	F.pressed_row = F.pressed_crumb = -1;
}

static void release(int x, int y, int tap)
{
	int pr = F.pressed_row, pc = F.pressed_crumb;
	F.pressed_row = F.pressed_crumb = -1;
	if (!tap)
		return;
	if (pc >= 0 && crumb_at(x, y) == pc) {
		const struct crumb *c = &F.crumb[pc];
		if (c->root && (F.roots || pc == F.ncrumb - 1))
			show_roots();	/* the root, from the root: the picker */
		else
			go(c->path);
		return;
	}
	if (pr >= 0 && row_at(y) == pr) {
		const struct entry *e = &F.e[pr];
		if (e->kind == K_ROOT)
			go(e->path);
		else if (e->kind == K_DIR) {
			char p[PATH_MAX * 2];
			snprintf(p, sizeof p, "%s/%s", strcmp(F.cwd, "/") ? F.cwd : "", e->name);
			go(p);
		} else
			open_file(e);
	}
}

int main(int argc, char **argv)
{
	static const struct panel_ops ops = {
		.app_id = "gentoopad-files", .title = "files",
		.draw = draw, .press = press, .release = release, .cancel = cancel,
		.drags = drags, .scroll_max = max_scroll,
	};
	if (argc > 1)
		go(argv[1]);
	else
		go(home());
	if (!F.cwd[0])
		show_roots();
	int r = panel_main(&ops, argc, argv);
	entries_free();
	return r;
}
