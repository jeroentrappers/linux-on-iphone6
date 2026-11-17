// td.h - what telephonyd.c shares with its IMS transport (ims.c).
#pragma once
#include <stdint.h>
#include <poll.h>

#define SVC_CTL 0x00
#define SVC_WDS 0x01
#define SVC_DMS 0x02
#define SVC_QOS 0x04
#define SVC_WMS 0x05
#define SVC_VOICE 0x09
#define SVC_UIM 0x0b

void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#define LOG(...) logf_(__VA_ARGS__)
double now(void);
long long epoch_ms(void);
void put16(uint8_t *p, unsigned v);
unsigned get16(const uint8_t *p);
uint32_t get32(const uint8_t *p);

typedef struct { uint8_t b[8192]; int n; } tlvbuf_t;
void tlv_add(tlvbuf_t *t, unsigned type, const void *v, unsigned len);
void tlv_u8(tlvbuf_t *t, unsigned type, unsigned v);
const uint8_t *tlv_find(const uint8_t *p, int n, unsigned type, unsigned *len);
typedef struct { unsigned svc, cid, flags, txn, msg; const uint8_t *tlv; int tl; } frame_t;
/* request + wait for its response; the QMI error (0 = ok), -1 = no answer */
int request(unsigned svc, unsigned cid, unsigned msg, const tlvbuf_t *t, double timeout, frame_t *rf);
int get_client(unsigned svc, unsigned *cid);
void release_client(unsigned svc, unsigned cid);

extern char smsc[40];
void msg_append(const char *dir, const char *number, const char *status, const char *text, long long when);
int deliver_pdu(const uint8_t *pdu, int n);	/* SMS-DELIVER with the SMSC prefix: decoded, stored, logged */

/* callaudio.c */
void callaudio_state(int connected);	/* the call is connected / not: bridge + modem audio events */
void callaudio_route_set(const char *route);	/* "speaker" | "earpiece" */
void callaudio_mute(int on);
void callaudio_reap(void);
const char *callaudio_route(void);
int callaudio_muted(void);

/* ims.c */
void ims_start(void);			/* after the modem clients are up: bearer + registration (retried) */
void ims_stop(void);			/* de-register, SAs and the IMS link down */
int ims_fds(struct pollfd *p, int max);
void ims_poll(const struct pollfd *p, int n);
void ims_tick(void);
int ims_ready(void);			/* registered: SMS can go over IMS */
int ims_send_tpdu(const uint8_t *tpdu, int n);	/* SMS-SUBMIT TPDU over IMS; 0 = RP-ACK */
void ims_indication(unsigned svc, unsigned msg, const uint8_t *tlv, int tl);
