// proto.c - the M8 firmware's sensor commands and reports (re/M8-OSCAR.md section 7).
// Commands: SetProperty (type 0x04) with one record {u8 device, u32 property, u8 length, value}; devices
// gyro 0, accel 1, compass 2, system 3, pressure 4. Property 0x00 = report interval in us (0 = off),
// 0x16 = batch interval, 10000 µs (0 makes the firmware discard every sample before its queue). System property 0x1d = "AP awake": the
// firmware drops every sensor report until it is 1.
// Reports: 0xc1 gyro, 0xc2 accel, 0xc3 compass, 0xc7 pressure; a payload is a run of records
// {u8 kind, u8 len, u64 t_us, u16 seq, u32 sub, s32 x, y, z, u32 extra} (pressure: s32 value at +12), values
// IOFixed 16.16 in g, deg/s (gyro: one MPU count at ±2000 deg/s = 3996), uT (raw, not hard-iron calibrated) and kPa;
// published in Core Motion units (oscard.c header).
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "oscar.h"

enum { DEV_GYRO = 0, DEV_ACCEL = 1, DEV_COMPASS = 2, DEV_SYSTEM = 3, DEV_PRESSURE = 4 };
#define INTERVAL_US 20000	/* 50 Hz: smooth for a compass, light on the UART */


void oscar_sensors(bool on)
{
	static const uint8_t all[] = { DEV_GYRO, DEV_COMPASS, DEV_PRESSURE, DEV_ACCEL };
	uint8_t devs[8];
	unsigned nd = 0;
	/* bring-up: OSCARD_DEVS=0,2,4 picks the devices, OSCARD_DEBUG=1 sets each one's firmware debug log first */
	const char *e = getenv("OSCARD_DEVS");
	for (const char *q = e; q && *q; q++)
		if (*q >= '0' && *q <= '4' && nd < sizeof(devs))
			devs[nd++] = *q - '0';
	if (!e)
		for (nd = 0; nd < sizeof(all); nd++)
			devs[nd] = all[nd];
	for (unsigned i = 0; i < nd; i++) {
		if (on && getenv("OSCARD_DEBUG"))
			oscar_setprop(devs[i], 0x28, 1);
		oscar_setprop(devs[i], 0x16, 10000);	/* batch 10 ms: with 0 the firmware drops every sample before the queue (fw 0x1ffc865c; re/M8-IOS-TRACE.md 11) */
		oscar_setprop(devs[i], 0x00, on ? INTERVAL_US : 0);
	}
}

static struct oscar_values v;

static int32_t s32(const uint8_t *p) { return (int32_t)(p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24); }
static double fx(const uint8_t *p) { return s32(p) / 65536.0; }

void oscar_report(uint8_t type, const uint8_t *p, size_t n)
{
	if (type < 0xc1 || type > 0xc7) {
		if (type == 0xff || type == 0xfe) {	/* the firmware's crash / assert report: printable text + words */
			char t[256];
			size_t k = 0;
			for (size_t i = 0; i < n && k < sizeof(t) - 1; i++)
				t[k++] = p[i] >= 0x20 && p[i] < 0x7f ? p[i] : '.';
			t[k] = 0;
			LOG("firmware fault report %02x (%zu bytes): %s", type, n, t);
		} else if (type != 0x84 && type != 0xc0) {	/* SetProperty acks, the ready report */
			LOG("report type %02x, %zu bytes", type, n);
		}
		return;
	}
	static unsigned logged;
	for (size_t o = 0; o + 2 <= n;) {
		size_t len = p[o + 1];
		if (len < 16 || o + len > n)
			break;
		const uint8_t *r = p + o;
		if (type == 0xc7 && len >= 16) {
			v.pressure = fx(r + 12);	/* kPa, as CMAltitudeData */
			v.have |= OV_PRESSURE;
		} else if (len >= 28) {
			double x = fx(r + 16), y = fx(r + 20), z = fx(r + 24);
			/* sensor axes -> device axes (iOS/CoreMotion convention: face up = z -1 g), from the n61 ADT:
			 * accel-orientation diag(-1,-1,-1), gyro-orientation [[0,1,0],[-1,0,0],[0,0,1]],
			 * compass-orientation (v2, transposed) diag(-1,1,-1). iOS sends these to the firmware as
			 * rotation properties; we apply them here instead. */
			if (type == 0xc2) {
				v.accel[0] = -x, v.accel[1] = -y, v.accel[2] = -z;
				v.have |= OV_ACCEL;
			} else if (type == 0xc1) {
				/* the firmware reports deg/s (1 LSB = 3996/65536 = one MPU count at ±2000 deg/s); Core Motion uses rad/s */
				v.gyro[0] = y * M_PI / 180, v.gyro[1] = -x * M_PI / 180, v.gyro[2] = z * M_PI / 180;
				v.have |= OV_GYRO;
			} else if (type == 0xc3) {
				v.mag[0] = -x, v.mag[1] = y, v.mag[2] = -z;
				v.have |= OV_MAG;
			}
		}
		if (logged < 8) {	/* the first records raw, for checking units and axes */
			logged++;
			char hx[100] = "";
			for (size_t i = 0; i < len && i < 32; i++)
				snprintf(hx + 3 * i, 4, "%02x ", r[i]);
			LOG("record %02x: %s", type, hx);
		}
		o += len;
	}
	oscar_values_update(&v);
}
