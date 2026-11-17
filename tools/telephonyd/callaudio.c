// callaudio.c - telephonyd's call audio: the modem's voice PCM is an I2S link on MCA3 (ALSA hw:0,3, mono S16 at 8 or
// 16 kHz, the modem clocks it; kernel: mca-t7000 slave mode + the "baseband voice" link in t7000-n61.dts). While a call
// is connected two alsaloop processes bridge it, rate-converted by ALSA's plug layer:
//   downlink  hw:0,3 (modem) -> hw:0,0 (loudspeaker amp)  [earpiece: the codec's aout1, not driven by Linux yet]
//   uplink    hw:0,2 (the codec's ASP: bottom + rear mics) -> hw:0,3 (modem)
// The modem side gets what iOS sends on the audio service (0xE1): Audio Interface Config 0x0031 (iOS bytes, 8 kHz)
// when the call starts and Send Call Event 0x0033 (0 = call starts, 3 = ends) around it.
// Requests: "route speaker|earpiece", "mute on|off" (tools/telephony); state in /tmp/telephony/call (route=, muted=).
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "td.h"

#define SVC_AUDIO 0xe1
#define MODEM_PCM "plughw:0,3"
#define SPEAKER_PCM "plughw:0,0"
#define EARPIECE_PCM "plughw:0,1"	/* codec XSP: reaches the headphone output for now, not the earpiece */
#define MIC_PCM "plughw:0,2"

static unsigned audio_cid;
static pid_t dl_pid, ul_pid;
static int active, muted;
static char route[16] = "speaker";	/* the earpiece path (codec aout1) is not there yet */

const char *callaudio_route(void) { return route; }
int callaudio_muted(void) { return muted; }

static void audio_msg(unsigned msg, const char *hex)
{
	if (!audio_cid && get_client(SVC_AUDIO, &audio_cid)) {
		LOG("audio: no audio service client");
		return;
	}
	tlvbuf_t t = { .n = 0 };
	for (const char *h = hex; h[0] && h[1]; h += 2) {
		unsigned v;
		sscanf(h, "%2x", &v);
		t.b[t.n++] = v;
	}
	int e = request(SVC_AUDIO, audio_cid, msg, &t, 5, NULL);
	if (e)
		LOG("audio: message 0x%04x: QMI error %d", msg, e);
}

static pid_t loop(const char *cap, const char *play)
{
	pid_t p = fork();
	if (p == 0) {
		setsid();
		int fd = open("/tmp/telephony/audio.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
		if (fd >= 0)
			dup2(fd, 1), dup2(fd, 2);
		execl("/usr/bin/alsaloop", "alsaloop", "-C", cap, "-P", play, "-r", "8000", "-c", "1", "-f", "S16_LE",
		      "-t", "60000", (char *)NULL);
		_exit(127);
	}
	return p > 0 ? p : 0;
}

static void stop_pid(pid_t *p)
{
	if (*p > 0) {
		kill(-*p, SIGTERM);
		kill(*p, SIGTERM);
		waitpid(*p, NULL, 0);
	}
	*p = 0;
}

static void bridge(void)
{
	stop_pid(&dl_pid);
	stop_pid(&ul_pid);
	if (!active)
		return;
	if (!strcmp(route, "speaker"))
		system("amixer -q -c 0 sset 'Speaker SPK Amp' 7 2>/dev/null");
	dl_pid = loop(MODEM_PCM, !strcmp(route, "speaker") ? SPEAKER_PCM : EARPIECE_PCM);
	if (!muted)
		ul_pid = loop(MIC_PCM, MODEM_PCM);
	LOG("audio: bridge up (%s%s)", route, muted ? ", muted" : "");
}

void callaudio_state(int connected)
{
	if (connected == active)
		return;
	active = connected;
	if (connected) {
		audio_msg(0x0033, "010300000200");	/* call event: starts (TLV 01 = 00 02 00) */
		audio_msg(0x0031, "0102001308100100011102000808");	/* interface config, as iOS: 8 kHz */
		bridge();
	} else {
		stop_pid(&dl_pid);
		stop_pid(&ul_pid);
		audio_msg(0x0033, "010300030200");	/* call event: ends (TLV 01 = 03 02 00) */
		muted = 0;
		LOG("audio: bridge down");
	}
}

void callaudio_route_set(const char *r)
{
	if (strcmp(r, "speaker") && strcmp(r, "earpiece"))
		return;
	snprintf(route, sizeof route, "%s", r);
	if (active)
		bridge();
}

void callaudio_mute(int on)
{
	muted = on;
	if (active)
		bridge();
}

void callaudio_reap(void)
{
	int st;
	if (dl_pid > 0 && waitpid(dl_pid, &st, WNOHANG) == dl_pid) {
		LOG("audio: downlink loop exited (%d)", WIFEXITED(st) ? WEXITSTATUS(st) : -1);
		dl_pid = 0;
	}
	if (ul_pid > 0 && waitpid(ul_pid, &st, WNOHANG) == ul_pid) {
		LOG("audio: uplink loop exited (%d)", WIFEXITED(st) ? WEXITSTATUS(st) : -1);
		ul_pid = 0;
	}
}
