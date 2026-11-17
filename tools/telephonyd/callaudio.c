// callaudio.c - telephonyd's call audio: the modem's voice PCM is an I2S link on MCA3 (ALSA hw:0,3, mono S16 at 8 or
// 16 kHz, the modem clocks it; kernel: mca-t7000 slave mode + the "baseband voice" link in t7000-n61.dts). While a call
// is connected two arecord | aplay pipelines bridge it, rate-converted by ALSA's plug layer:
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
#define EARPIECE_PCM "plughw:0,1"	/* codec XSP -> output C (kernel: cs42l67 "Earpiece" switch, patch 0144) */
#define MIC_PCM "plughw:0,2"

static unsigned audio_cid;
static pid_t dl_pid, ul_pid;
static int active, muted;
static char route[16] = "speaker";	/* the earpiece path (codec aout1) is not there yet */
static int rate = 16000;	/* the modem clocks the link at 16 kHz (measured), also on GSM; TELEPHONYD_PCM_RATE overrides */

const char *callaudio_route(void) { return route; }
int callaudio_muted(void) { return muted; }

static int audio_msg_r(unsigned msg, const char *hex, frame_t *out)
{
	if (!audio_cid && get_client(SVC_AUDIO, &audio_cid)) {
		LOG("audio: no audio service client");
		return -1;
	}
	tlvbuf_t t = { .n = 0 };
	for (const char *h = hex; h[0] && h[1]; h += 2) {
		unsigned v;
		sscanf(h, "%2x", &v);
		t.b[t.n++] = v;
	}
	frame_t f;
	int e = request(SVC_AUDIO, audio_cid, msg, &t, 5, &f);
	char hx[200] = "";
	if (e >= 0)
		for (int i = 0; i < f.tl && i < 90; i++)
			snprintf(hx + 2 * i, 3, "%02x", f.tlv[i]);
	LOG("audio: message 0x%04x -> %d %s", msg, e, hx);
	if (out && e >= 0)
		*out = f;
	return e;
}

static void audio_msg(unsigned msg, const char *hex)
{
	audio_msg_r(msg, hex, NULL);
}

/* Audio Interface Config (0x0031) as iOS sends it: TLV 01 (vocoder, rate) and TLV 10 copied from the Get Vocoder Type
 * reply (0x002f; iOS: 01=14 10, 10=10 in a wideband call), plus TLV 11 = 08 08. An earlier hand-typed TLV 10 of 01
 * instead of 10 got QMI error 10 (invalid argument) for every call. */
static void audio_config(void)
{
	frame_t f;
	char cfg[64] = "";
	unsigned voc = 0x13, rt = 0x08, t10 = 0x10;	/* AMR-NB, 8 kHz: what the GSM calls report */
	if (audio_msg_r(0x002f, "", &f) == 0) {
		for (int i = 0; i + 3 <= f.tl;) {
			int ty = f.tlv[i], ln = f.tlv[i + 1] | f.tlv[i + 2] << 8;
			const unsigned char *v = f.tlv + i + 3;
			if (i + 3 + ln > f.tl)
				break;
			if (ty == 0x01 && ln == 2) {
				voc = v[0];
				rt = v[1];
			} else if (ty == 0x10 && ln == 1) {
				t10 = v[0];
			}
			i += 3 + ln;
		}
	}
	snprintf(cfg, sizeof cfg, "010200%02x%02x100100%02x1102000808", voc, rt, t10);
	audio_msg(0x0031, cfg);
}

#define REF_FIFO "/tmp/telephony/ref.fifo"	/* downlink copy = callfx's echo reference */

/* cap -> [fx] -> tee taps -> play; fx = "" or a filter command in the middle */
static pid_t loop(const char *cap, const char *fx, const char *play, const char *tap)
{
	pid_t p = fork();
	if (p == 0) {
		setsid();
		int fd = open("/tmp/telephony/audio.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
		if (fd >= 0)
			dup2(fd, 1), dup2(fd, 2);
		/* arecord | aplay: each side's plug layer converts to 8 kHz mono (Alpine's alsaloop has no resampler) */
		/* experiment: /data/telephony/ul-swap byte-swaps the uplink (the data is LE, aplay is told BE, so its plug
		 * layer swaps) - the far end hears quiet input about 48 dB (= x256) too loud, as if the modem took the
		 * samples' bytes the other way round */
		const char *pf = !strcmp(play, MODEM_PCM) && !access("/data/telephony/ul-swap", F_OK) ? "S16_BE" : "S16_LE";
		char cmd[400];
		snprintf(cmd, sizeof cmd,
			 "/usr/bin/arecord -q -D %s -r %d -c 1 -f S16_LE -t raw -B 60000 -F 20000 | %s%s tee %s | "
			 "/usr/bin/aplay -q -D %s -r %d -c 1 -f %s -t raw -B 60000 -F 20000", cap, rate, fx, fx[0] ? " |" : "",
			 tap, play, rate, pf);
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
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
		/* the shell is gone, but its arecord / aplay may still hold the PCM: a new loop opening it right away
		 * failed with "Resource busy" (the uplink died on a speaker <-> earpiece switch). Wait for the group. */
		for (int i = 0; i < 100 && kill(-*p, 0) == 0; i++)
			usleep(10000);
	}
	*p = 0;
}

static int fx_on;

static void route_mixer(void)
{
	if (!strcmp(route, "speaker"))
		system("amixer -q -c 0 sset 'Speaker SPK Amp' 7 2>/dev/null; "
		       "amixer -q -c 0 cset name='Earpiece Switch' off 2>/dev/null");
	else	/* the codec's playback to output C (the earpiece) instead of output A (headphones) */
		system("amixer -q -c 0 cset name='Headphone Switch' off 2>/dev/null; "
		       "amixer -q -c 0 cset name='Earpiece Switch' on 2>/dev/null");
}

static void start_dl(void)
{
	dl_pid = loop(MODEM_PCM, "", !strcmp(route, "speaker") ? SPEAKER_PCM : EARPIECE_PCM,
		      fx_on ? "/tmp/telephony/dl.raw " REF_FIFO : "/tmp/telephony/dl.raw");
}

static void bridge(void)
{
	stop_pid(&dl_pid);
	stop_pid(&ul_pid);
	if (!active)
		return;
	route_mixer();
	/* mic gain for calls: +20 dB (52) let the loudspeaker's echo overflow the 16-bit samples (they wrap); +4 dB (20)
	 * left the voice so faint that the modem's uplink gain control amplified its own noise: +14 dB (40). */
	system("for c in 'ADC1A Capture Volume' 'ADC1B Capture Volume' 'ADC2A Capture Volume' 'ADC2B Capture Volume'; "
	       "do amixer -q -c 0 cset name=\"$c\" 40; done 2>/dev/null");	/* +14 dB */
	/* the raw streams are kept (/tmp/telephony/dl.raw, ul.raw: S16_LE mono at the link rate) for debugging */
	/* uplink first: callfx creates and opens the reference FIFO, so the downlink's tee into it never blocks */
	/* echo cancel + noise suppression only when /data/telephony/callfx exists: its gate and level boost were tuned
	 * around the wrong TX clock edge (kernel patch 0145), so the plain path is the default until it is retuned */
	int fx = !muted && !access("/usr/sbin/callfx", X_OK) && !access("/data/telephony/callfx", F_OK);
	if (!muted)
		ul_pid = loop(MIC_PCM, fx ? "/usr/sbin/callfx " REF_FIFO " 2>>/tmp/telephony/audio.log" : "", MODEM_PCM,
			      "/tmp/telephony/ul.raw");
	if (fx)
		usleep(200000);
	fx_on = fx;
	start_dl();
	/* how fast the modem really clocks the link: hw_ptr of hw:0,3 capture once a second */
	if (fork() == 0) {
		setsid();
		execl("/bin/sh", "sh", "-c", "for i in $(seq 1 60); do echo $(cut -d' ' -f1 /proc/uptime) "
		      "$(grep hw_ptr /proc/asound/card0/pcm3c/sub0/status) "
		      "$(grep hw_ptr /proc/asound/card0/pcm3p/sub0/status); sleep 1; done > /tmp/telephony/rate.log 2>&1",
		      (char *)NULL);
		_exit(0);
	}
	LOG("audio: bridge up (%s%s%s)", route, muted ? ", muted" : "", fx ? ", echo cancel + noise suppression" : "");
}

void callaudio_state(int connected)
{
	const char *r = getenv("TELEPHONYD_PCM_RATE");
	if (r && atoi(r) > 0)
		rate = atoi(r);
	if (connected == active)
		return;
	active = connected;
	if (connected) {
		audio_msg(0x0033, "010300000200");	/* call event: starts (TLV 01 = 00 02 00) */
		audio_config();	/* Get Vocoder Type, then the interface config built from it, as iOS */
		bridge();
	} else {
		stop_pid(&dl_pid);
		stop_pid(&ul_pid);
		audio_msg(0x0033, "010300030200");	/* call event: ends (TLV 01 = 03 02 00) */
		muted = 0;
		/* the codec's playback back to the headphone output (Music / other apps) */
		system("amixer -q -c 0 cset name='Earpiece Switch' off 2>/dev/null; "
		       "amixer -q -c 0 cset name='Headphone Switch' on 2>/dev/null");
		LOG("audio: bridge down");
	}
}

void callaudio_route_set(const char *r)
{
	if (strcmp(r, "speaker") && strcmp(r, "earpiece"))
		return;
	snprintf(route, sizeof route, "%s", r);
	if (!active)
		return;
	/* only the playback side moves: the uplink (mics -> modem) keeps running */
	stop_pid(&dl_pid);
	route_mixer();
	start_dl();
	LOG("audio: route %s", route);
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
