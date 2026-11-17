/* The rear flash as a torch (ISP_IOC_TORCH on /dev/isp0, kernel patch 0148): Control Center's toggle and the
 * Camera app's flash button share this. The ISP fw owns the flash chip and takes the torch commands once booted;
 * opening /dev/isp0 boots it (~0.2 s, rear sensor + the chip's enable GPIO powered) and the last close powers it
 * off, the light with it, so this keeps its own fd open while the torch is on. open / ioctl run on a worker
 * thread: the UI only flips the wanted state and reads it back. Without /dev/isp0 (sdl / snap previews, driver
 * not loaded) the torch simply stays off.
 * Brightness: fw levels 1..5 (about 22 mA .. 187 mA total); Control Center's slider sets it, the last one used
 * is kept in prefs ("torch_level") and a plain toggle comes back on at it. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "orchard.h"
#include "isp_uapi.h"

#define TORCH_DEFAULT 1	/* about 22 mA: plenty for a torch, cool and gentle on the battery */

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static int want, have;	/* 0 = off, 1..TORCH_LEVELS */
static bool started;
static int fd = -1;

/* returns the level now lit (0 = off) */
static int apply(int level)
{
	bool on = level > 0;
	struct isp_torch t;
	memset(&t, 0, sizeof(t));
	t.level = level;
	t.split = -1;
	if (on && fd < 0) {
		fd = open("/dev/isp0", O_RDWR | O_CLOEXEC);
		if (fd < 0) {
			fprintf(stderr, "torch: /dev/isp0: %s\n", strerror(errno));
			return 0;
		}
	}
	if (fd >= 0 && ioctl(fd, ISP_IOC_TORCH, &t) < 0) {
		fprintf(stderr, "torch: ISP_IOC_TORCH level %u: %s\n", t.level, strerror(errno));
		on = false;
	} else if (on) {
		fprintf(stderr, "torch: level %d (LED1 %u mA, LED2 %u mA)\n", level, t.led1_ma, t.led2_ma);
	}
	if (!on && fd >= 0) {
		close(fd);
		fd = -1;
	}
	return on ? level : 0;
}

static void *worker(void *arg)
{
	(void)arg;
	pthread_mutex_lock(&mu);
	for (;;) {
		while (want == have)
			pthread_cond_wait(&cv, &mu);
		int w = want;
		pthread_mutex_unlock(&mu);
		int got = apply(w);
		pthread_mutex_lock(&mu);
		have = got;
		if (!got && w && want == w)	/* it could not come on: show it off instead of retrying forever */
			want = 0;
	}
	return NULL;
}

void torch_set_level(int level)
{
	level = level < 0 ? 0 : level > TORCH_LEVELS ? TORCH_LEVELS : level;
	if (level)
		prefs_set_int("torch_level", level);
	pthread_mutex_lock(&mu);
	if (!started) {
		pthread_t th;
		started = !pthread_create(&th, NULL, worker, NULL);
		if (started)
			pthread_detach(th);
	}
	want = started ? level : 0;
	pthread_cond_signal(&cv);
	pthread_mutex_unlock(&mu);
}

int torch_level(void)
{
	pthread_mutex_lock(&mu);
	int l = want;
	pthread_mutex_unlock(&mu);
	return l;
}

/* the level a plain "on" uses: the last one set */
int torch_last_level(void)
{
	int l = prefs_int("torch_level", TORCH_DEFAULT);
	return l < 1 || l > TORCH_LEVELS ? TORCH_DEFAULT : l;
}

void torch_set(bool on) { torch_set_level(on ? torch_last_level() : 0); }
bool torch_on(void) { return torch_level() > 0; }
void torch_toggle(void) { torch_set(!torch_on()); }
