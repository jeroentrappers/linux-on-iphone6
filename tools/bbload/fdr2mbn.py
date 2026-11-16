#!/usr/bin/env python3
# fdr2mbn - turn the baseband FDR objects copied from iOS (bin/bbcollect: factorydata-bb.tar with bbpv-*,
# bbcl-*) into the images SBL1 requests over Sahara, exactly as iOS's BBBooter sends them (Frida capture of
# CommCenter's Sahara writes, re/BASEBAND.md §5e): a 40-byte header { FourCC id, 0, 0, 0, size, size, 0 x4 }
# followed by
#   bbpv-*: IMG4 { IM4P 'bbpv' '1.0' <payload> } + IM4M            -> prov-mi.bin: the IM4P payload
#   bbcl-*: 'comb' { 'fdrd' <IMG4 { IM4P 'bbcl' ... }>, 'secb' }    -> cal-mi.bin: the WHOLE bbcl file
# (The first version sent the inner bbcl payload with an MBN v3 header: SBL1 accepts it with status 0, but the
# modem then has no RF calibration (BSP 0xE009/0xE018 report 0) and DMS online fails with 0x206.)
# The outputs are per-device data: keep them in var/ (git-ignored) and on the phone's /data only.
# usage: fdr2mbn.py BBPV_FILE BBCL_FILE OUTDIR
import os
import struct
import sys


def tlv(b, i):
	t = b[i]
	j = i + 1
	n = b[j]
	j += 1
	if n & 0x80:
		k = n & 0x7f
		n = int.from_bytes(b[j:j + k], 'big')
		j += k
	return t, j, n


def children(b, i):
	_, j, n = tlv(b, i)
	out, k = [], j
	while k < j + n:
		t, j2, n2 = tlv(b, k)
		out.append((t, k, j2, n2))
		k = j2 + n2
	return out


def ia5(b, c):
	return b[c[2]:c[2] + c[3]].decode('latin1')


def im4p_payload(img4):
	top = children(img4, 0)
	assert ia5(img4, top[0]) == 'IMG4', 'not an IMG4 object'
	p = children(img4, top[1][1])
	assert ia5(img4, p[0]) == 'IM4P', 'no IM4P in IMG4'
	return ia5(img4, p[1]), img4[p[3][2]:p[3][2] + p[3][3]]


def mbn(image_id, payload):
	# as BBBooter: id, version 0, 0, 0, image size, code size, then zeros
	n = len(payload)
	return struct.pack('<10I', image_id, 0, 0, 0, n, n, 0, 0, 0, 0) + payload


def main():
	if len(sys.argv) != 4:
		sys.exit(__doc__ or 'usage: fdr2mbn.py BBPV_FILE BBCL_FILE OUTDIR')
	pv = open(sys.argv[1], 'rb').read()
	cl = open(sys.argv[2], 'rb').read()
	name, prov = im4p_payload(pv)
	assert name == 'bbpv', name
	comb = children(cl, 0)
	assert ia5(cl, comb[0]) == 'comb', 'bbcl is not a comb object'
	fdrd = children(cl, comb[1][1])
	assert ia5(cl, fdrd[0]) == 'fdrd'
	name, _ = im4p_payload(cl[fdrd[1][2]:fdrd[1][2] + fdrd[1][3]])
	assert name == 'bbcl', name
	cal = cl  # the whole comb object, as iOS sends it
	os.makedirs(sys.argv[3], exist_ok=True)
	old = os.umask(0o077)
	for fn, fourcc, p in (('prov-mi.bin', b'PROV', prov), ('cal-mi.bin', b'CAL\0', cal)):
		out = os.path.join(sys.argv[3], fn)
		with open(out, 'wb') as f:
			f.write(mbn(int.from_bytes(fourcc, 'big'), p))
		print(f'{out}: {40 + len(p)} bytes')
	os.umask(old)


if __name__ == '__main__':
	main()
