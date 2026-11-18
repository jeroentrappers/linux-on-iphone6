// oscar.h - shared between oscard.c (boot, UART, framing, files) and proto.c (the sensor commands and reports).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ICPA_HDR 14	/* "ICPA" type len options(u32) checksum(u16) seq(u16) */
#define ICPA_LOG 0xd0	/* firmware log text */
#define ICPA_READY 0xc0	/* sent once after boot */

enum { OV_ACCEL = 1, OV_GYRO = 2, OV_MAG = 4, OV_PRESSURE = 8, OV_TEMP = 16 };

struct oscar_values {
	unsigned have;	/* OV_* */
	double accel[3];	/* G, device axes (Core Motion) */
	double gyro[3];		/* rad/s */
	double mag[3];		/* uT */
	double pressure;	/* kPa */
	double temp;		/* degC */
};

void LOG(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int oscar_send(uint8_t type, uint32_t options, const void *payload, size_t n);	/* waits for the response */
int oscar_setprop(uint8_t dev, uint32_t prop, uint32_t value);	/* SetProperty with a u32 value */
void oscar_values_update(const struct oscar_values *v);

/* proto.c */
void oscar_sensors(bool on);	/* enable / disable accel, gyro, compass and pressure */
void oscar_report(uint8_t type, const uint8_t *payload, size_t n);	/* every non-log packet from the firmware */
