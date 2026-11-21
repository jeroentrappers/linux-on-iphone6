/* nmea.c: see nmea.h */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nmea.h"

#define MAXF 40

void nmea_init(nmea_info_t *g)
{
	memset(g, 0, sizeof(*g));
}

void nmea_begin(nmea_info_t *g)
{
	g->nsat = 0;
	g->nused = 0;
	g->gga_used = -1;
	g->gsa_seen = false;
}

static char talker_sys(const char *t)
{
	if (!strncmp(t, "GP", 2)) return 'G';
	if (!strncmp(t, "GL", 2)) return 'R';
	if (!strncmp(t, "GA", 2)) return 'E';
	if (!strncmp(t, "GB", 2) || !strncmp(t, "BD", 2)) return 'C';
	if (!strncmp(t, "GQ", 2)) return 'J';
	return '?';	/* GN: combined, decided by the PRN */
}

/* NMEA PRN numbering: GPS 1-32, SBAS 33-64, GLONASS 65-96, QZSS 193-202 */
static char prn_sys(int prn)
{
	if (prn >= 1 && prn <= 32) return 'G';
	if (prn >= 33 && prn <= 64) return 'S';
	if (prn >= 65 && prn <= 96) return 'R';
	if (prn >= 193 && prn <= 202) return 'J';
	return '?';
}

/* GPGSV also lists SBAS (33-64) and QZSS (193-202) */
static char sat_sys(char talker, int prn)
{
	char p = prn_sys(prn);
	if (talker == '?' || (talker == 'G' && (p == 'S' || p == 'J')))
		return p;
	return talker;
}

const char *nmea_sys_name(char sys)
{
	switch (sys) {
	case 'G': return "GPS";
	case 'R': return "GLONASS";
	case 'E': return "Galileo";
	case 'C': return "BeiDou";
	case 'J': return "QZSS";
	case 'S': return "SBAS";
	default: return "Other";
	}
}

static int hexv(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	return -1;
}

int nmea_make(char *out, size_t n, const char *body)
{
	unsigned cs = 0;
	for (const char *p = body; *p; p++)
		cs ^= (unsigned char)*p;
	return snprintf(out, n, "$%s*%02X\r\n", body, cs);
}

/* ddmm.mmmm + hemisphere -> degrees */
static bool coord(const char *v, const char *h, double *out)
{
	if (!*v || !*h)
		return false;
	double x = atof(v);
	int deg = (int)(x / 100);
	double d = deg + (x - deg * 100) / 60;
	if (*h == 'S' || *h == 'W')
		d = -d;
	*out = d;
	return true;
}

static bool utc(nmea_info_t *g, const char *v)
{
	if (strlen(v) < 6)
		return false;
	g->hh = (v[0] - '0') * 10 + (v[1] - '0');
	g->mm = (v[2] - '0') * 10 + (v[3] - '0');
	g->ss = atof(v + 4);
	g->have_time = true;
	return true;
}

static int num(const char *v, int dflt) { return *v ? atoi(v) : dflt; }

static nmea_sat_t *sat_get(nmea_info_t *g, char sys, int prn)
{
	for (int i = 0; i < g->nsat; i++)
		if (g->sat[i].sys == sys && g->sat[i].prn == prn)
			return &g->sat[i];
	if (g->nsat >= NMEA_MAX_SAT)
		return NULL;
	nmea_sat_t *s = &g->sat[g->nsat++];
	s->sys = sys;
	s->prn = prn;
	s->elev = s->az = s->snr = -1;
	s->used = false;
	return s;
}

bool nmea_feed(nmea_info_t *g, const char *line)
{
	char buf[128];
	const char *s = strchr(line, '$');
	if (!s)
		return false;
	s++;
	size_t n = strcspn(s, "*\r\n");
	if (n >= sizeof(buf) || n < 6)
		return false;
	memcpy(buf, s, n);
	buf[n] = 0;
	if (s[n] == '*') {	/* checksum present: it must match */
		int a = hexv(s[n + 1]), b = a < 0 ? -1 : hexv(s[n + 2]);
		if (b < 0)
			return false;
		unsigned cs = 0;
		for (size_t i = 0; i < n; i++)
			cs ^= (unsigned char)buf[i];
		if (cs != (unsigned)(a * 16 + b))
			return false;
	}
	char *f[MAXF];
	int nf = 0;
	for (char *p = buf; nf < MAXF; ) {
		f[nf++] = p;
		p = strchr(p, ',');
		if (!p)
			break;
		*p++ = 0;
	}
	for (int i = nf; i < MAXF; i++)
		f[i] = "";
	const char *type = f[0] + 2;
	char tsys = talker_sys(f[0]);

	if (!strcmp(type, "GGA")) {
		if (nf < 10)
			return false;
		utc(g, f[1]);
		g->quality = num(f[6], 0);
		g->gga_used = num(f[7], -1);
		if (g->quality > 0) {
			g->have_pos = coord(f[2], f[3], &g->lat) && coord(f[4], f[5], &g->lon);
			if (*f[9]) {
				g->alt = atof(f[9]);
				g->have_alt = true;
			}
			if (*f[8] && !g->have_dop)
				g->hdop = atof(f[8]);
		} else {
			g->have_pos = g->have_alt = false;
			g->fix = 0;
		}
		return true;
	}
	if (!strcmp(type, "RMC")) {
		if (nf < 10)
			return false;
		utc(g, f[1]);
		if (strlen(f[9]) == 6) {
			g->day = (f[9][0] - '0') * 10 + (f[9][1] - '0');
			g->mon = (f[9][2] - '0') * 10 + (f[9][3] - '0');
			g->year = 2000 + (f[9][4] - '0') * 10 + (f[9][5] - '0');
			g->have_date = true;
		}
		if (*f[2] != 'A') {
			g->have_speed = g->have_course = false;
			return true;
		}
		if (coord(f[3], f[4], &g->lat) && coord(f[5], f[6], &g->lon))
			g->have_pos = true;
		g->have_speed = *f[7];
		g->speed_kmh = atof(f[7]) * 1.852;
		g->have_course = *f[8];
		g->course = atof(f[8]);
		return true;
	}
	if (!strcmp(type, "GSA")) {
		if (nf < 18)
			return false;
		int mode = num(f[2], 1);
		g->gsa_seen = true;
		g->fix = mode >= 2 ? mode : 0;
		/* NMEA 4.1 adds a system id after VDOP (1 GPS, 2 GLONASS, 3 Galileo, 4 BeiDou) */
		char sys = tsys;
		if (nf >= 19 && *f[18]) {
			static const char ids[] = "?GREC";
			int id = atoi(f[18]);
			sys = id >= 1 && id <= 4 ? ids[id] : '?';
		}
		for (int i = 3; i < 15; i++) {
			int prn = num(f[i], 0);
			if (prn > 0 && g->nused < NMEA_MAX_USED) {
				g->used_list[g->nused].sys = sat_sys(sys, prn);
				g->used_list[g->nused].prn = prn;
				g->nused++;
			}
		}
		if (*f[15] || *f[16] || *f[17]) {
			g->pdop = atof(f[15]);
			g->hdop = atof(f[16]);
			g->vdop = atof(f[17]);
			g->have_dop = g->fix > 0;
		}
		return true;
	}
	if (!strcmp(type, "GSV")) {
		if (nf < 4)
			return false;
		for (int i = 4; i < nf && i + 3 < MAXF; i += 4) {
			int prn = num(f[i], 0);
			nmea_sat_t *st;
			if (prn <= 0) {	/* heard, not identified yet (the MDM9625's GLGSV when cold): its own entry */
				if (!*f[i + 3] || g->nsat >= NMEA_MAX_SAT)
					continue;
				st = &g->sat[g->nsat++];
				st->sys = tsys, st->prn = 0, st->used = false;
			} else {
				st = sat_get(g, sat_sys(tsys, prn), prn);
			}
			if (!st)
				break;
			st->elev = num(f[i + 1], -1);
			st->az = num(f[i + 2], -1);
			st->snr = num(f[i + 3], -1);
		}
		return true;
	}
	return false;
}

void nmea_end(nmea_info_t *g)
{
	int used = 0;
	for (int i = 0; i < g->nsat; i++) {
		nmea_sat_t *s = &g->sat[i];
		s->used = false;
		for (int j = 0; j < g->nused; j++)
			if (g->used_list[j].prn == s->prn &&
			    (g->used_list[j].sys == s->sys || g->used_list[j].sys == '?'))
				s->used = true;
		used += s->used;
	}
	if (!g->gsa_seen && g->quality > 0 && g->have_pos)	/* GGA only, no GSA */
		g->fix = g->have_alt ? 3 : 2;
	g->used = g->fix ? (used ? used : g->nused ? g->nused : g->gga_used > 0 ? g->gga_used : 0) : 0;
	if (!g->fix)
		g->have_dop = false;
}
