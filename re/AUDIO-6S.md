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

## Earpiece: iOS's sequence, a hand test, and a driver change (2026-12-04)

- **iOS 15.8.8 AppleCS42L71Audio** (static analysis; full notes with addresses in
  ~/Developer/iphone6-linux/var/tmp/earpiece-re.md, kept out of git): all routing is in that kext. The ADT parse
  stores rx-receiver / rx-hac / hpout-hp; with rx-receiver it looks up `function-pdm_rx_control`, and its absence
  (the 6s) selects the analog receiver. Receiver on (route function, analog branch): 0x200003/4 = 0x40, 0x010001
  bit 1 = 1 (HP down), bit 2 = 0 (receiver up), 33 ms if receiver and HAC were both down else 12 ms, 0x010007
  bit 0 = 0 (DAC up), 0x300000 = 62 - v, 0xa0000c = 2v - 0x7c, HAC (bit 3) down. Off: bit 2 = 1; with HP and HAC
  off, 0x300000/02 = 0x3f and the DAC down. 0x010001 power bits (1 = down): 1 HP, 2 receiver, 3 HAC, 5 PDM. The
  iPhone 7 PDM path in cs42l71.c also carries iOS's HAC branch steps (bit 3 up, 0x300002 = 0x3e).
- **By hand on the 6s** (cs42l71-reg debugfs, during a 4 s tone on hw:1,0): clearing 0x010001 bit 2 and setting
  0x300000 = 6 put the tone in Mic 1 at 0.6-0.7 (1 kHz Goertzel) only while on, 0.0-0.1 before and after: 10-20x.
  0x210003 already reads iOS's 0x05; 0x210004 bit 4 (cleared by the Linux init, untouched by iOS on the 6s) makes
  no difference.
- **Driver** (orchard-linux-isp9, branch cs42l71-analog-receiver on main: binding `cirrus,analog-receiver`, the
  "Earpiece" output with iOS's sequence and an "Earpiece Switch", the 6s DT property). First module test oopsed:
  SOC_DAPM_PIN_SWITCH is a card control, and on a component it dereferenced NULL in
  snd_soc_dapm_get_pin_switch (the sound stack then hung, arecord in D state). Fixed with the component pin-switch
  handlers; not yet run. Next boot: the 6s-next payload (camera series + these three commits).
- Side finding: after rmmod snd_soc_cs42l71, "debugfs: 'cs42l71-jack-regs' already exists": the seqfile is not
  removed on unbind (debugfs_create_devm_seqfile on cs->dev); harmless, worth a fix.
- **Driver verified (2026-12-04 ~06:40, payload 6s-next: camera series + cs42l71 analog receiver + debugfs fix,
  `FW=1 bin/6s-warm cold`):** both cards up at boot (SmartIO firmware in the initramfs), no deferred probes, no
  oops. var/runs/audio-test.sh, 1 kHz Goertzel in Mic 1 per 0.5 s: speaker 13.4-14.5 during the tone (0.03-0.06
  around it); "Earpiece Switch" on: 0.54-0.73 for the whole 4 s tone (0.04-0.08 around it); off: 0.02-0.09
  throughout (playback goes to the unplugged headphones). The cameras on the same boot: as before (rear 60 fps,
  front 30 fps, set-files 9613_01 / 1421_01).
- **Review (Fable) and v2 (branch cs42l71-earpiece, 5 commits on main):** a real lock-order inversion, the jack
  worker calling snd_soc_jack_report() (dapm_mutex) under cs->lock while DAPM events take cs->lock under
  dapm_mutex, reachable on the 6s once the receiver widget exists: fixed in its own commit ("Report the jack
  outside cs->lock"). Also: Earpiece Switch off during playback goes back to the headphones; the off path always
  runs (a failed power-up could leave the driver on); binding text describes the wiring; debugfs fix first;
  imperative DT subject. checkpatch --strict clean, W=1 clean.
- **v2 on the 6s (module swap on the 6s-next boot):** rebind without "already exists"; earpiece tone 0.59-0.71
  while on, stops at once when switched off mid-playback; a forced jack re-detect during earpiece playback
  completed (no deadlock); streams end normally.
