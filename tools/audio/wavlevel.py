#!/usr/bin/env python3
"""wavlevel.py WAV [F_HZ] [CH]: the level of a test tone in a capture.

Per 0.5 s block: RMS and the tone's amplitude (Goertzel at F_HZ, default 1000), both in dBFS (a full-scale
sine is 0 dBFS amplitude). Block 0 is left out of the summary (the ADC's start-up transient). The summary is
'tone' = median of the 4 loudest tone blocks, 'floor' = median of the 3 quietest, and 'snr' = tone - floor.
CH (default 0) picks the channel; both capture channels carry the same mic. Standard library only.
"""
import math
import struct
import sys
import wave


def goertzel(x, fs, f):
    k = 2 * math.cos(2 * math.pi * f / fs)
    s1 = s2 = 0.0
    for v in x:
        s1, s2 = v + k * s1 - s2, s1
    p = s1 * s1 + s2 * s2 - k * s1 * s2
    return 2 * math.sqrt(max(p, 0.0)) / len(x)


def db(a):
    return 20 * math.log10(a / 32768) if a > 0 else -200.0


def main():
    path = sys.argv[1]
    f = float(sys.argv[2]) if len(sys.argv) > 2 else 1000.0
    c = int(sys.argv[3]) if len(sys.argv) > 3 else 0
    w = wave.open(path)
    fs, ch, n = w.getframerate(), w.getnchannels(), w.getnframes()
    if w.getsampwidth() != 2:
        sys.exit('S16 only')
    d = struct.unpack('<%dh' % (n * ch), w.readframes(n))[c::ch]
    blk = fs // 2
    rows = []
    for i in range(0, len(d) - blk + 1, blk):
        b = d[i:i + blk]
        m = sum(b) / len(b)
        b = [v - m for v in b]
        rows.append((db(math.sqrt(sum(v * v for v in b) / len(b))), db(goertzel(b, fs, f))))
    peak = db(max(abs(v) for v in d) or 1)
    print('%s: %d Hz %d ch %.1f s, ch%d peak %.1f dBFS' % (path, fs, ch, n / fs, c, peak))
    print('  rms/tone per 0.5 s: ' + ' '.join('%.0f/%.0f' % r for r in rows))
    t = sorted(r[1] for r in rows[1:])
    if len(t) >= 7:
        tone, floor = t[-4:][1:3], t[:3][1]
        tone = sum(tone) / 2
        print('SUMMARY tone %.1f dBFS floor %.1f dBFS snr %.1f dB peak %.1f dBFS' % (tone, floor, tone - floor, peak))
    else:
        print('SUMMARY too short')


if __name__ == '__main__':
    main()
