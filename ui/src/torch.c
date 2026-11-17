/* The rear flash as a torch (ISP_IOC_TORCH on /dev/isp0, kernel patch 0148): Control Center's toggle and the
 * Camera app's flash button share this. The ISP fw owns the flash chip and takes the torch commands once booted;
 * opening /dev/isp0 boots it (~0.2 s, rear sensor + the chip's enable GPIO powered) and the last close powers it
 * off, the light with it, so this keeps its own fd open while the torch is on. open / ioctl run on a worker
 * thread: the UI only flips the wanted state and reads it back. Without /dev/isp0 (sdl / snap previews, driver
 * not loaded) the torch simply stays off. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "orchard.h"
#include "isp_uapi.h"

#define TORCH_LEVEL 1	/* about 22 mA: plenty for a torch, cool and gentle on the battery (fw max 5 = 187 mA) */

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static bool want, have, started;
static int fd = -1;

static bool apply(bool on)
{
	struct isp_torch t;
	memset(&t, 0, sizeof(t));
	t.level = on ? TORCH_LEVEL : 0;
	t.split = -1;
	if (on && fd < 0) {
		fd = open("/dev/isp0", O_RDWR | O_CLOEXEC);
		if (fd < 0) {
			fprintf(stderr, "torch: /dev/isp0: %s\n", strerror(errno));
			return false;
		}
	}
	if (fd >= 0 && ioctl(fd, ISP_IOC_TORCH, &t) < 0) {
		fprintf(stderr, "torch: ISP_IOC_TORCH level %u: %s\n", t.level, strerror(errno));
		on = false;
	} else if (on) {
		fprintf(stderr, "torch: on (LED1 %u mA, LED2 %u mA)\n", t.led1_ma, t.led2_ma);
	}
	if (!on && fd >= 0) {
		close(fd);
		fd = -1;
	}
	return on;
}

static void *worker(void *arg)
{
	(void)arg;
	pthread_mutex_lock(&mu);
	for (;;) {
		while (want == have)
			pthread_cond_wait(&cv, &mu);
		bool w = want;
		pthread_mutex_unlock(&mu);
		bool got = apply(w);
		pthread_mutex_lock(&mu);
		have = got;
		if (!got && w && want)	/* it could not come on: show it off instead of retrying forever */
			want = false;
	}
	return NULL;
}

void torch_set(bool on)
{
	pthread_mutex_lock(&mu);
	if (!started) {
		pthread_t th;
		started = !pthread_create(&th, NULL, worker, NULL);
		if (started)
			pthread_detach(th);
	}
	want = on && started;
	pthread_cond_signal(&cv);
	pthread_mutex_unlock(&mu);
}

bool torch_on(void)
{
	pthread_mutex_lock(&mu);
	bool on = want;
	pthread_mutex_unlock(&mu);
	return on;
}

void torch_toggle(void) { torch_set(!torch_on()); }
