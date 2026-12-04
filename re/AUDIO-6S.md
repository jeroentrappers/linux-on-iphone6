# Audio on the iPhone 6s (N71m)

## 2026-12-04: speaker and microphones work

- **Why there was no sound card:** both MCAs (`apple,s8000-mca`, `apple,s8000-mca-tdm`) take their DMA from SmartIO
  (`&sio`), and SmartIO needs `apple/s8000-smartio.bin` (devices/n71m/firmware.json, `smartio-from-kernelcache@2`).
  The hardware-check payload carries only the GPU and modem firmware, so the MCAs failed "to register PCM", and
  the codecs (cs42l71 on spi3.0, cs35l19 on 1-0040) and both simple-audio-cards deferred.
- **With the firmware** (built with `orchard fw build n71m --type peripheral` into var/n71m-peripheral-fw, pushed,
  then `modprobe apple-sio-dma apple-sio-rtkit`): 64 DMA channels, then
  - card 0 "iPhone Speaker": s8000-mca-cs35l19 (the amp reports CS35L21 rev b0), S16_LE mono 48 kHz, 'Speaker
    Volume' 0..204 (204 = 0 dB);
  - card 1 "iPhone Headphones": s8000-mca-cs42l71-xsp, playback and capture, S16_LE stereo 8..48 kHz; jack
    detection works ("unplugged", input event device); controls 'Capture Source' (Auto, Mic 1-4, Headset),
    'Headset Mic Capture Volume' 0..75, 'Headphone' / 'Receiver Playback Volume'.
- **Test** (ALSA tools from the iPhone 6's Alpine rd-stage, staged in var/alsa6s.tgz; recordings in var/audio6s):
  - silent room: all four mics give live samples, RMS 4-220 (Mic 3 the loudest);
  - a 1 s 1 kHz tone at -26 dBFS on the speaker, recorded at the same time: 1 kHz energy 3.0-3.3 (Mic 3) and
    12.7-14.9 (Mic 1) during the tone, 0.0-0.2 before and after, nothing at 700 Hz. The speaker plays, and the
    mics pick it up acoustically.
- **Open:** mic levels are low (no built-in mic gain control), which mic sits where, the headset path, the
  receiver (earpiece), and a payload or install that ships s8000-smartio.bin so the cards come up at boot.

## Earpiece (receiver): not routed on the 6s yet

- Test (same boot): a 1 s 1 kHz tone at -26 dBFS on card 1 (hw:1,0, 'Receiver' 56 = -6 dB, nothing plugged in),
  recorded by Mic 1 at the same time: no 1 kHz energy at all (0.0-0.1 throughout). The playback stream runs.
- Why: cs42l71.c's receiver path is the iPhone 7's (DAC data out as PDM on "PDMOUT" to a separate earpiece amp,
  powered "only when the board routes it"), and the 6s card (s800x-6s.dtsi sound-headset) is a plain
  simple-audio-card with no widgets or routing, so nothing selects the receiver; playback goes to the headphone
  driver (off with nothing plugged in).
- Next: how iOS 15.8.8's AppleCS42L71Audio drives the 6s earpiece (its ADT audio nodes: an analog receiver output
  of the CS42L71, or a PDM amp as on the iPhone 7), as re/CODEC-EARPIECE.md did for the iPhone 6's CS42L67.
- **What the 6s ADT says** (/arm-io/spi1/audio-codec, `audio-control,cs42l71`; structure only, no calibration
  values copied): the codec node has `rx-receiver` and `rx-hac` beside `hpout-hp` and `hpin-extmic`. So on the 6s the
  earpiece (and the hearing-aid coil) hang off the CS42L71's own receiver (RX) output, an analog driver path as on
  the iPhone 6's CS42L67 (output C, re/CODEC-EARPIECE.md), not the iPhone 7's PDMOUT to a separate amp. Four
  built-in mics with their bias lines: imic (micbias 1), lmic (2), smic (3), fmic (4); the codec has functions
  for its main port (msp) and the shared ASP. MCA0 carries the codec's data (audio-data,cs42l71); MCA2 the speaker
  and the codec reference; MCA3 / MCA4 baseband and codec voice (calls).
- Next for the earpiece: the RX output's power-up and gain sequence from iOS 15.8.8's AppleCS42L71Audio (the
  route function that turns `rx-receiver` on), then a "Receiver" DAPM output on the 6s (a widget plus routing in
  s800x-6s.dtsi's card, or the codec choosing it when the board has `rx-receiver`).
