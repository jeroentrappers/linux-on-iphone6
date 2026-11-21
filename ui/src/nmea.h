/* nmea.h: a small NMEA 0183 parser for the GPS app (GGA, RMC, GSA, GSV; any talker: GP GL GA GB BD GQ GN).
 * One epoch at a time: nmea_begin(), nmea_feed() for each sentence, nmea_end(). Fix fields keep their last
 * value when an epoch doesn't carry them; the satellite list and used-in-fix flags are rebuilt every epoch.
 * Pure C, no LVGL: unit-tested in test/unit/nmea_test.c. */
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define NMEA_MAX_SAT 64
#define NMEA_MAX_USED 64

typedef struct {
	char sys;	/* 'G' GPS, 'R' GLONASS, 'E' Galileo, 'C' BeiDou, 'J' QZSS, 'S' SBAS, '?' unknown */
	int prn;	/* 0 = not identified yet (heard only) */
	int elev, az;	/* degrees; -1 = not reported */
	int snr;	/* dB-Hz; -1 = not tracked */
	bool used;	/* in the fix (from GSA) */
} nmea_sat_t;

typedef struct {
	int fix;		/* 0 none, 2 = 2D, 3 = 3D */
	int quality;		/* GGA fix quality (0 invalid, 1 GPS, 2 DGPS, …) */
	bool have_pos, have_alt, have_speed, have_course, have_time, have_date, have_dop;
	double lat, lon;	/* degrees, + = N / E */
	double alt;		/* metres above mean sea level */
	double speed_kmh, course;
	double pdop, hdop, vdop;
	int hh, mm, year, mon, day;
	double ss;
	int used;		/* satellites in the fix */
	int nsat;
	nmea_sat_t sat[NMEA_MAX_SAT];
	/* epoch scratch */
	int nused;
	struct { char sys; int prn; } used_list[NMEA_MAX_USED];
	int gga_used;
	bool gsa_seen;
} nmea_info_t;

void nmea_init(nmea_info_t *g);	/* everything unknown */
void nmea_begin(nmea_info_t *g);	/* a new epoch: drop the satellite list */
bool nmea_feed(nmea_info_t *g, const char *line);	/* one sentence ("$..*CS", CR/LF ok); false = ignored / bad */
void nmea_end(nmea_info_t *g);	/* mark used satellites, count them */

/* "$" body "*CS\r\n" into out; returns its length (for the preview's synthetic sentences) */
int nmea_make(char *out, size_t n, const char *body);
const char *nmea_sys_name(char sys);	/* "GPS", "GLONASS", … */
