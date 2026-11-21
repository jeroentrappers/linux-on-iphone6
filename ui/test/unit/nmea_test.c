/* nmea.c: GGA / RMC / GSA / GSV parsing, checksums, used-in-fix, no-fix epochs (the MDM9625's sentence set) */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "nmea.h"

static int fails;
#define EQ(a, b) do { long _a = (long)(a), _b = (long)(b); if (_a != _b) { printf("FAIL %s:%d: %s = %ld, want %ld\n", __FILE__, __LINE__, #a, _a, _b); fails++; } } while (0)
#define NEAR(a, b, e) do { double _a = (a), _b = (b); if (fabs(_a - _b) > (e)) { printf("FAIL %s:%d: %s = %f, want %f\n", __FILE__, __LINE__, #a, _a, _b); fails++; } } while (0)

static void feed(nmea_info_t *g, const char *body)
{
	char s[160];
	nmea_make(s, sizeof(s), body);
	if (!nmea_feed(g, s)) {
		printf("FAIL: not parsed: %s", s);
		fails++;
	}
}

static void t_checksum(void)
{
	nmea_info_t g;
	nmea_init(&g);
	nmea_begin(&g);
	/* a textbook GGA with its real checksum */
	EQ(nmea_feed(&g, "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47\r\n"), 1);
	NEAR(g.lat, 48.1173, 1e-4);
	NEAR(g.lon, 11.516667, 1e-4);
	NEAR(g.alt, 545.4, 1e-6);
	EQ(g.hh, 12);
	EQ(g.mm, 35);
	EQ(g.quality, 1);
	/* the same sentence, one digit changed: rejected */
	EQ(nmea_feed(&g, "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.5,M,46.9,M,,*47\r\n"), 0);
	EQ(nmea_feed(&g, "$GPGGA,123519*4"), 0);
	EQ(nmea_feed(&g, "garbage"), 0);
	nmea_end(&g);
	EQ(g.fix, 3);	/* GGA only: 3D because it has an altitude */
	EQ(g.used, 8);
}

/* the iOS capture's indoor epoch: no fix, satellites in view, empty fields everywhere */
static void t_nofix(void)
{
	nmea_info_t g;
	nmea_init(&g);
	nmea_begin(&g);
	feed(&g, "GPGGA,,,,,,0,,,,,,,,");
	feed(&g, "GPRMC,,V,,,,,,,,,,N");
	feed(&g, "GPGSA,A,1,,,,,,,,,,,,,,,");
	feed(&g, "GNGSA,A,1,,,,,,,,,,,,,,,");
	feed(&g, "GPGSV,2,1,07,02,45,120,24,05,30,300,,12,10,045,18,15,70,200,27");
	feed(&g, "GPGSV,2,2,07,18,05,010,,24,20,250,12,29,,,");
	feed(&g, "GLGSV,1,1,01,70,40,080,21");
	nmea_end(&g);
	EQ(g.fix, 0);
	EQ(g.have_pos, 0);
	EQ(g.have_dop, 0);
	EQ(g.nsat, 8);
	EQ(g.used, 0);
	EQ(g.sat[0].sys, 'G');
	EQ(g.sat[0].prn, 2);
	EQ(g.sat[0].elev, 45);
	EQ(g.sat[0].az, 120);
	EQ(g.sat[0].snr, 24);
	EQ(g.sat[1].snr, -1);	/* in view, not tracked */
	EQ(g.sat[6].elev, -1);	/* PRN 29: no position */
	EQ(g.sat[7].sys, 'R');
	EQ(g.sat[7].prn, 70);
}

/* a 3D fix with GPS + GLONASS, GNGSA split per system (the Qualcomm style) */
static void t_fix(void)
{
	nmea_info_t g;
	nmea_init(&g);
	nmea_begin(&g);
	feed(&g, "GPGGA,101530.00,5050.8065,N,00421.1500,E,1,09,0.8,58.2,M,47.0,M,,");
	feed(&g, "GPRMC,101530.00,A,5050.8065,N,00421.1500,E,2.7,123.4,201126,,,A");
	feed(&g, "GNGSA,A,3,02,05,12,15,24,,,,,,,,1.5,0.8,1.2");
	feed(&g, "GNGSA,A,3,70,71,77,85,,,,,,,,,1.5,0.8,1.2");
	feed(&g, "GPGSV,2,1,06,02,45,120,34,05,30,300,40,12,10,045,28,15,70,200,45");
	feed(&g, "GPGSV,2,2,06,24,20,250,31,46,30,190,33");	/* 46 = SBAS on the GP talker */
	feed(&g, "GLGSV,1,1,04,70,40,080,30,71,60,140,36,77,15,330,22,85,25,020,29");
	nmea_end(&g);
	EQ(g.fix, 3);
	EQ(g.used, 9);
	NEAR(g.lat, 50.846775, 1e-6);
	NEAR(g.lon, 4.3525, 1e-6);
	NEAR(g.speed_kmh, 2.7 * 1.852, 1e-6);
	NEAR(g.course, 123.4, 1e-6);
	NEAR(g.pdop, 1.5, 1e-6);
	NEAR(g.hdop, 0.8, 1e-6);
	NEAR(g.vdop, 1.2, 1e-6);
	EQ(g.day, 20);
	EQ(g.mon, 11);
	EQ(g.year, 2026);
	EQ(g.nsat, 10);
	EQ(g.sat[5].sys, 'S');
	EQ(g.sat[5].used, 0);
	EQ(g.sat[6].sys, 'R');
	EQ(g.sat[6].used, 1);
	/* the next epoch loses the fix: position and DOP go away, the satellite list is rebuilt */
	nmea_begin(&g);
	feed(&g, "GPGGA,101531.00,,,,,0,,,,,,,,");
	feed(&g, "GPRMC,101531.00,V,,,,,,,201126,,,N");
	feed(&g, "GPGSA,A,1,,,,,,,,,,,,,,,");
	feed(&g, "GPGSV,1,1,01,02,45,120,20");
	nmea_end(&g);
	EQ(g.fix, 0);
	EQ(g.have_pos, 0);
	EQ(g.have_speed, 0);
	EQ(g.have_dop, 0);
	EQ(g.used, 0);
	EQ(g.nsat, 1);
	EQ(g.sat[0].used, 0);
}

/* the MDM9625 indoors, cold (iOS capture): decimal SNR, no elevation / azimuth yet, QZSS on the GP talker,
 * a GLGSV entry without a PRN */
static void t_mdm9625_cold(void)
{
	nmea_info_t g;
	nmea_init(&g);
	nmea_begin(&g);
	EQ(nmea_feed(&g, "$GPGSV,2,1,07,09,,,22.7,23,,,22.7,26,,,22.1,27,,,23.2*76"), 1);
	EQ(nmea_feed(&g, "$GPGSV,2,2,07,28,,,22.5,32,,,23.3,193,,,23.3*55"), 1);
	EQ(nmea_feed(&g, "$GLGSV,1,1,01,,,,24.9*75"), 1);
	nmea_end(&g);
	EQ(g.nsat, 8);
	EQ(g.sat[7].sys, 'R');	/* GLONASS heard before its slot is known */
	EQ(g.sat[7].prn, 0);
	EQ(g.sat[7].snr, 24);
	EQ(g.sat[0].snr, 22);
	EQ(g.sat[0].elev, -1);
	EQ(g.sat[0].az, -1);
	EQ(g.sat[6].prn, 193);
	EQ(g.sat[6].sys, 'J');
}

static void t_limits(void)
{
	nmea_info_t g;
	nmea_init(&g);
	nmea_begin(&g);
	char b[128];
	for (int i = 0; i < 40; i++) {	/* more than NMEA_MAX_SAT satellites: capped, no overflow */
		snprintf(b, sizeof(b), "GPGSV,9,1,99,%d,10,10,10,%d,20,20,20", 2 * i + 1, 2 * i + 2);
		feed(&g, b);
	}
	nmea_end(&g);
	EQ(g.nsat, NMEA_MAX_SAT);
	/* an over-long sentence is ignored */
	char longs[300];
	memset(longs, 'A', sizeof(longs) - 1);
	longs[0] = '$';
	longs[sizeof(longs) - 1] = 0;
	EQ(nmea_feed(&g, longs), 0);
}

int main(void)
{
	t_checksum();
	t_nofix();
	t_fix();
	t_mdm9625_cold();
	t_limits();
	if (fails) {
		printf("nmea_test: %d failure(s)\n", fails);
		return 1;
	}
	printf("nmea_test ok\n");
	return 0;
}
