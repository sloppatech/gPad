/* status.c -- the frame's readouts, from sysfs and procfs (and `iw`, the
 * iPad's kernel having no wireless extensions for /proc/net/wireless). */
#include "status.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#ifndef UI_BATTERY
#define UI_BATTERY "/sys/class/power_supply/battery"
#endif
#ifndef UI_WLAN
#define UI_WLAN "wlan0"
#endif

static int read_line(const char *path, char *buf, size_t n)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return -1;
	if (!fgets(buf, (int)n, f)) {
		fclose(f);
		return -1;
	}
	fclose(f);
	buf[strcspn(buf, "\n")] = 0;
	return 0;
}

static void battery(struct ui_status *s)
{
	char b[32];
	s->bat_pct = -1;
	s->bat_state[0] = 0;
	if (read_line(UI_BATTERY "/capacity", b, sizeof b) == 0)
		sscanf(b, "%d", &s->bat_pct);
	if (read_line(UI_BATTERY "/status", b, sizeof b) == 0)
		snprintf(s->bat_state, sizeof s->bat_state, "%s",
			 !strcmp(b, "Charging") ? "CHG" : !strcmp(b, "Discharging") ? "DIS" :
			 !strcmp(b, "Full") ? "FULL" : "");
}

/* `iw dev wlan0 link`: "SSID: HomeNet", "signal: -45 dBm".  It forks, so
 * it runs every tenth call: the link's name changes seldom. */
static void wifi(struct ui_status *s, int full)
{
	char b[160];
	s->wifi_up = read_line("/sys/class/net/" UI_WLAN "/operstate", b, sizeof b) == 0 &&
		     !strcmp(b, "up");
	if (!s->wifi_up) {
		s->ssid[0] = 0;
		s->wifi_dbm = 0;
		return;
	}
	if (!full)
		return;
	FILE *p = popen("iw dev " UI_WLAN " link 2>/dev/null", "r");
	if (!p)
		return;
	s->ssid[0] = 0;
	s->wifi_dbm = 0;
	while (fgets(b, sizeof b, p)) {
		char *v;
		if ((v = strstr(b, "SSID: "))) {
			v += 6;
			v[strcspn(v, "\n")] = 0;
			snprintf(s->ssid, sizeof s->ssid, "%s", v);
		} else if ((v = strstr(b, "signal: "))) {
			sscanf(v + 8, "%d", &s->wifi_dbm);
		}
	}
	pclose(p);
	if (!s->ssid[0])	/* operstate up, but not associated */
		s->wifi_up = 0;
}

static void load_mem(struct ui_status *s)
{
	char b[128];
	s->load1 = -1;
	if (read_line("/proc/loadavg", b, sizeof b) == 0)
		sscanf(b, "%lf", &s->load1);
	s->mem_total_mb = s->mem_used_mb = -1;
	FILE *f = fopen("/proc/meminfo", "r");
	if (!f)
		return;
	long total = -1, avail = -1, v;
	while (fgets(b, sizeof b, f)) {
		if (sscanf(b, "MemTotal: %ld kB", &v) == 1)
			total = v;
		else if (sscanf(b, "MemAvailable: %ld kB", &v) == 1)
			avail = v;
	}
	fclose(f);
	if (total > 0 && avail >= 0) {
		s->mem_total_mb = (int)(total / 1024);
		s->mem_used_mb = (int)((total - avail) / 1024);
	}
}

void ui_status_read(struct ui_status *s, int full)
{
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(s->clock, sizeof s->clock, "%H:%M", &tm);
	strftime(s->date, sizeof s->date, "%d.%m.%Y", &tm);
	battery(s);
	wifi(s, full);
	load_mem(s);
}
