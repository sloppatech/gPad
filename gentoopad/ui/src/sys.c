/* sys.c -- 03 SYS: the machine (docs/panels.md).  gentoopad-panel sys.
 *
 * Gauges (CPU, memory, storage, uptime) and the processes, the busiest
 * first, from /proc every two seconds -- not while a finger is down, so
 * nothing moves under it.  A tap on a process opens its actions in the
 * row: STOP (SIGTERM), KILL (SIGKILL; hazard, asks twice), and back.
 * What the session or the way in depends on is protected. */
#define _GNU_SOURCE
#include "panel.h"

#include <dirent.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#define M 12
#define ROW PANEL_ROW
#define ARMED_S 3

/* never stopped from here: the boot (PID 1), the session, the ways in */
static const char *const PROTECTED[] = {
	"labwc", "gentoopad-ui", "seatd", "dbus-daemon", "dbus-run-sessio", "elogind-daemon",
	"dropbear", "sshd", "wpa_supplicant", "udhcpc", "dhcpcd", "p105-keys", "udevd",
	"systemd-udevd", "getty", "login",
	/* the iPad's own keepers of the links */
	"wifi-keepalive", "dwc2-watchdog", "holdlink.sh",
};

struct proc {
	int pid;
	char comm[32];
	unsigned long long ticks;	/* utime + stime */
	long rss_kb;
	double cpu;			/* % of one core, over the last interval */
	int rank;			/* its place the last time, while the order holds */
};

enum { H_HTOP = 1, H_ROW = 1000, H_STOP = 2000, H_KILL = 3000, H_BACK = 4000 };

static struct {
	struct proc *p, *old;
	int n, nold;
	unsigned long long cpu_busy, cpu_all;	/* /proc/stat, the last time */
	double cpu_frac, load[3];
	long mem_total, mem_avail;		/* kB */
	unsigned long long disk_total, disk_free;
	double uptime;
	int ncpu;
	double interval;			/* s between the last two reads */
	struct timespec last;

	int selected;				/* a pid with its actions open, or 0 */
	struct timespec touched;		/* the last press */
	int pressed;				/* the hit id under the finger, or -1 */
	int armed;				/* KILL asks again: the pid, or 0 */
	time_t armed_at;
	double content_h;
} S = { .pressed = -1 };

static int protected(const struct proc *p)
{
	if (p->pid == 1 || p->pid == getpid())
		return 1;
	for (unsigned i = 0; i < sizeof PROTECTED / sizeof PROTECTED[0]; i++)
		if (!strcmp(p->comm, PROTECTED[i]))
			return 1;
	return 0;
}

static int rank_cmp(const void *a, const void *b)
{
	const struct proc *x = a, *y = b;
	return (x->rank > y->rank) - (x->rank < y->rank);
}

static int proc_cmp(const void *a, const void *b)
{
	const struct proc *x = a, *y = b;
	if (fabs(x->cpu - y->cpu) > 0.05)
		return x->cpu < y->cpu ? 1 : -1;
	return (x->rss_kb < y->rss_kb) - (x->rss_kb > y->rss_kb);
}

static void read_procs(void)
{
	long hz = sysconf(_SC_CLK_TCK), page_kb = sysconf(_SC_PAGESIZE) / 1024;
	free(S.old);
	S.old = S.p;
	S.nold = S.n;
	S.p = NULL;
	S.n = 0;
	int cap = 0;
	DIR *d = opendir("/proc");
	struct dirent *de;
	while (d && (de = readdir(d))) {
		if (de->d_name[0] < '1' || de->d_name[0] > '9')
			continue;
		char path[300], buf[1024];
		snprintf(path, sizeof path, "/proc/%s/stat", de->d_name);
		FILE *f = fopen(path, "r");
		if (!f)
			continue;
		size_t len = fread(buf, 1, sizeof buf - 1, f);
		fclose(f);
		buf[len] = 0;
		/* pid (comm) state ppid ... utime(14) stime(15) ... rss(24) */
		char *open = strchr(buf, '('), *close = strrchr(buf, ')');
		if (!open || !close)
			continue;
		struct proc p = { .pid = atoi(buf) };
		snprintf(p.comm, sizeof p.comm, "%.*s", (int)(close - open - 1), open + 1);
		unsigned long long ut, st;
		long rss;
		int ppid;
		if (sscanf(close + 2, "%*c %d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu %*d %*d %*d %*d %*d %*d %*u %*u %ld",
			   &ppid, &ut, &st, &rss) != 4)
			continue;
		if (rss <= 0 || ppid == 2 || p.pid == 2)
			continue;	/* the kernel's own threads */
		p.ticks = ut + st;
		p.rss_kb = rss * page_kb;
		p.rank = 1 << 30;	/* new: at the end */
		for (int i = 0; i < S.nold; i++)
			if (S.old[i].pid == p.pid) {
				if (S.interval > 0)
					p.cpu = (double)(p.ticks - S.old[i].ticks) / hz / S.interval * 100;
				p.rank = i;
				break;
			}
		if (S.n == cap) {
			cap = cap ? cap * 2 : 64;
			struct proc *np = realloc(S.p, (size_t)cap * sizeof *np);
			if (!np)
				break;
			S.p = np;
		}
		S.p[S.n++] = p;
	}
	if (d)
		closedir(d);
	/* the order holds while a process is open, and for a while after a
	 * touch: a row must not move just as a finger goes for it */
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	int hold = S.selected || (S.touched.tv_sec && now.tv_sec - S.touched.tv_sec < 5);
	qsort(S.p, (size_t)S.n, sizeof *S.p, hold ? rank_cmp : proc_cmp);
}

static void read_all(void)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	S.interval = S.last.tv_sec ? (now.tv_sec - S.last.tv_sec) + (now.tv_nsec - S.last.tv_nsec) / 1e9 : 0;
	S.last = now;

	FILE *f = fopen("/proc/stat", "r");
	unsigned long long v[8] = { 0 };
	if (f) {
		if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
			   &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]) == 8) {
			unsigned long long all = 0, idle = v[3] + v[4];
			for (int i = 0; i < 8; i++)
				all += v[i];
			if (S.cpu_all && all > S.cpu_all)
				S.cpu_frac = (double)((all - idle) - S.cpu_busy) / (all - S.cpu_all);
			S.cpu_all = all;
			S.cpu_busy = all - idle;
		}
		fclose(f);
	}
	f = fopen("/proc/loadavg", "r");
	if (f) {
		if (fscanf(f, "%lf %lf %lf", &S.load[0], &S.load[1], &S.load[2]) != 3)
			S.load[0] = S.load[1] = S.load[2] = 0;
		fclose(f);
	}
	f = fopen("/proc/meminfo", "r");
	if (f) {
		char line[128];
		while (fgets(line, sizeof line, f)) {
			sscanf(line, "MemTotal: %ld", &S.mem_total);
			sscanf(line, "MemAvailable: %ld", &S.mem_avail);
		}
		fclose(f);
	}
	struct statvfs vfs;
	if (statvfs("/", &vfs) == 0) {
		S.disk_total = (unsigned long long)vfs.f_blocks * vfs.f_frsize;
		S.disk_free = (unsigned long long)vfs.f_bavail * vfs.f_frsize;
	}
	f = fopen("/proc/uptime", "r");
	if (f) {
		if (fscanf(f, "%lf", &S.uptime) != 1)
			S.uptime = 0;
		fclose(f);
	}
	S.ncpu = (int)sysconf(_SC_NPROCESSORS_ONLN);
	if (S.ncpu < 1)
		S.ncpu = 1;
	read_procs();
}

static void tick(void)
{
	if (S.armed && time(NULL) - S.armed_at >= ARMED_S)
		S.armed = 0;
	if (panel_pressed())
		return;		/* nothing moves under a finger */
	read_all();
	panel_dirty();
}

/* --------------------------------------------------------------- drawing */
static void human_kb(double kb, char *out, size_t n)
{
	if (kb >= 1024 * 1024)
		snprintf(out, n, "%.1f GB", kb / 1024 / 1024);
	else if (kb >= 1024)
		snprintf(out, n, "%.0f MB", kb / 1024);
	else
		snprintf(out, n, "%.0f KB", kb);
}

/* a gauge: its name, a value, a bar coloured by how full */
static void gauge(cairo_t *cr, double x, double y, double w, const char *name, const char *value,
		  double frac, int coloured)
{
	unsigned c = !coloured ? ui_theme_color(UI_C_DIM) : frac >= 0.9 ? ui_theme_color(UI_C_ALARM)
		   : frac >= 0.8 ? ui_theme_color(UI_C_ATTN) : ui_theme_color(UI_C_DIM);
	ui_text(cr, NULL, name, 14, 1, x, y, 0, ui_theme_color(UI_C_DIM));
	ui_text(cr, NULL, value, 24, 1, x, y + 18, 0, ui_theme_color(UI_C_TEXT));
	if (frac >= 0)
		panel_bar(cr, (int)x, (int)y + 54, (int)w, 8, frac, c);
}

static void draw(cairo_t *cr, int w, int h)
{
	(void)h;
	unsigned text = ui_theme_color(UI_C_TEXT), dim = ui_theme_color(UI_C_DIM);
	unsigned line = ui_theme_color(UI_C_LINE);
	panel_rgb(cr, ui_theme_color(UI_C_BG));
	cairo_paint(cr);
	double y = M - panel_scroll;
	int cw = w - 2 * M;
	char a[64], b[64], c[160];

	/* the gauges: four across when there is room, else two by two */
	int cols = cw >= 640 ? 4 : 2, gw = (cw - (cols - 1) * 24) / cols;
	double gx[4], gy[4];
	for (int i = 0; i < 4; i++) {
		gx[i] = M + (i % cols) * (gw + 24);
		gy[i] = y + (i / cols) * 80;
	}
	snprintf(a, sizeof a, S.ncpu > 1 ? "CPU \u00b7 %d CORES" : "CPU", S.ncpu);
	snprintf(c, sizeof c, "%.0f %%   LOAD %.2f", S.cpu_frac * 100, S.load[0]);
	gauge(cr, gx[0], gy[0], gw, a, c, S.cpu_frac, 1);
	human_kb((double)(S.mem_total - S.mem_avail), a, sizeof a);
	human_kb((double)S.mem_total, b, sizeof b);
	snprintf(c, sizeof c, "%s OF %s", a, b);
	gauge(cr, gx[1], gy[1], gw, "MEMORY", c, S.mem_total ? 1 - (double)S.mem_avail / S.mem_total : 0, 1);
	human_kb((double)(S.disk_total - S.disk_free) / 1024, a, sizeof a);
	human_kb((double)S.disk_total / 1024, b, sizeof b);
	snprintf(c, sizeof c, "%s OF %s", a, b);
	gauge(cr, gx[2], gy[2], gw, "STORAGE", c,
	      S.disk_total ? 1 - (double)S.disk_free / S.disk_total : 0, 1);
	long up = (long)S.uptime;
	if (up >= 86400)
		snprintf(c, sizeof c, "%ldd %ldh %02ldm", up / 86400, up % 86400 / 3600, up % 3600 / 60);
	else
		snprintf(c, sizeof c, "%ldh %02ldm", up / 3600, up % 3600 / 60);
	gauge(cr, gx[3], gy[3], gw, "UPTIME", c, -1, 0);
	y += (4 / cols) * 80 + 8;

	/* the list's head, and htop for the full picture */
	ui_text(cr, NULL, "PROCESSES", 16, 1, M, y + 14, 0, dim);
	ui_text(cr, NULL, "CPU", 14, 1, w - M - 110, y + 16, 1, dim);
	ui_text(cr, NULL, "MEMORY", 14, 1, w - M - 8, y + 16, 1, dim);
	panel_button(cr, M + 150, (int)y, 110, 48, "HTOP", S.pressed == H_HTOP);
	panel_hit(H_HTOP, M + 150, (int)y, 110, 48);
	y += 54;
	panel_rgb(cr, line);
	cairo_rectangle(cr, M, y, cw, 1);
	cairo_fill(cr);
	y += 2;

	for (int i = 0; i < S.n; i++, y += ROW) {
		const struct proc *p = &S.p[i];
		if (y > panel_h() || y + ROW < 0)
			continue;	/* off the screen: only counted */
		int sel = p->pid == S.selected, pr = S.pressed == H_ROW + i;
		panel_hit(H_ROW + i, 0, (int)y, w, ROW);	/* first: its buttons lie on it */
		if (pr || sel) {
			panel_rgb(cr, ui_theme_color(UI_C_PANEL));
			cairo_rectangle(cr, 0, y, w, ROW);
			cairo_fill(cr);
		}
		unsigned tick = p->cpu >= 90 ? ui_theme_color(UI_C_ALARM) : p->cpu >= 50 ? ui_theme_color(UI_C_ATTN) : line;
		panel_rgb(cr, tick);
		cairo_rectangle(cr, PANEL_GAP, y + 10, 6, ROW - 20);
		cairo_fill(cr);
		int nw = ui_text(cr, "Liberation Sans", p->comm, 20, 0, M + 22, y + 19, 0, text);
		snprintf(a, sizeof a, "%d", p->pid);
		ui_text(cr, NULL, a, 14, 0, M + 22 + nw + 10, y + 25, 0, dim);
		if (sel) {
			/* its actions, in the row */
			int bx = w - M, bh = ROW - 12;
			if (protected(p)) {
				ui_text(cr, NULL, "PROTECTED", 18, 1, w - M - 110 - 8, y + 21, 1, dim);
				panel_button(cr, bx - 110, (int)y + 6, 110, bh, "BACK", S.pressed == H_BACK + i);
				panel_hit(H_BACK + i, bx - 110, (int)y + 6, 110, bh);
			} else {
				panel_button(cr, bx - 110, (int)y + 6, 110, bh, "BACK", S.pressed == H_BACK + i);
				panel_hit(H_BACK + i, bx - 110, (int)y + 6, 110, bh);
				bx -= 110 + PANEL_GAP;
				int kw = S.armed == p->pid ? 190 : 110;
				panel_hazard(cr, bx - kw, (int)y + 6, kw, bh, S.armed == p->pid ? "TAP AGAIN" : "KILL",
					     S.pressed == H_KILL + i);
				panel_hit(H_KILL + i, bx - kw, (int)y + 6, kw, bh);
				bx -= kw + PANEL_GAP;
				panel_button(cr, bx - 110, (int)y + 6, 110, bh, "STOP", S.pressed == H_STOP + i);
				panel_hit(H_STOP + i, bx - 110, (int)y + 6, 110, bh);
			}
		} else {
			snprintf(a, sizeof a, "%.1f %%", p->cpu);
			ui_text(cr, NULL, a, 18, 1, w - M - 110, y + 21, 1, p->cpu >= 50 ? text : dim);
			human_kb((double)p->rss_kb, b, sizeof b);
			ui_text(cr, NULL, b, 18, 1, w - M - 8, y + 21, 1, dim);
		}
		panel_rgb(cr, line);
		cairo_rectangle(cr, M + 22, y + ROW - 1, cw - 22, 1);
		cairo_fill(cr);
	}
	S.content_h = y + panel_scroll + M;
	panel_draw_status(cr);
}

static double scroll_max(void)
{
	return S.content_h + panel_status_h() - panel_h();
}

/* ----------------------------------------------------------------- input */
static void press(int x, int y)
{
	S.pressed = panel_hit_at(x, y);
	clock_gettime(CLOCK_MONOTONIC, &S.touched);
}

static void cancel(void)
{
	S.pressed = -1;
}

static const struct proc *row(int id, int base)
{
	int i = id - base;
	return i >= 0 && i < S.n ? &S.p[i] : NULL;
}

static void release(int x, int y, int tap)
{
	int was = S.pressed;
	S.pressed = -1;
	if (!tap || was < 0 || panel_hit_at(x, y) != was)
		return;
	const struct proc *p;
	if (was == H_HTOP) {
		if (panel_spawn("exec foot -T system -e htop", NULL, "/") < 0)
			panel_say(1, "COULD NOT START HTOP");
	} else if ((p = row(was, H_BACK)) && was >= H_BACK) {
		S.selected = 0;
		S.armed = 0;
	} else if ((p = row(was, H_STOP)) && was >= H_STOP && was < H_KILL) {
		if (protected(p))
			return;
		if (kill(p->pid, SIGTERM) < 0)
			panel_say(1, "%s (%d): COULD NOT STOP IT", p->comm, p->pid);
		else
			panel_say(0, "%s (%d): ASKED TO STOP", p->comm, p->pid);
		S.selected = 0;
	} else if ((p = row(was, H_KILL)) && was >= H_KILL && was < H_BACK) {
		if (protected(p))
			return;
		if (S.armed != p->pid) {
			S.armed = p->pid;
			S.armed_at = time(NULL);
			return;
		}
		if (kill(p->pid, SIGKILL) < 0)
			panel_say(1, "%s (%d): COULD NOT KILL IT", p->comm, p->pid);
		else
			panel_say(0, "%s (%d): KILLED", p->comm, p->pid);
		S.selected = S.armed = 0;
	} else if ((p = row(was, H_ROW)) && was >= H_ROW && was < H_STOP) {
		S.selected = S.selected == p->pid ? 0 : p->pid;
		S.armed = 0;
	}
}

int sys_main(int argc, char **argv)
{
	static const struct panel_ops ops = {
		.app_id = "gentoopad-sys", .title = "system",
		.draw = draw, .press = press, .release = release, .cancel = cancel,
		.scroll_max = scroll_max, .tick = tick, .tick_ms = 2000,
	};
	read_all();
	return panel_main(&ops, argc, argv);
}
