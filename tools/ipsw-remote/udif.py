# Remote UDIF (DMG) reader over HTTP range requests, with an on-disk chunk cache.
import base64, hashlib, os, plistlib, struct, urllib.request, zlib, bisect
import lzfse

URL = 'https://updates.cdn-apple.com/2025FallFCS/fullrestores/122-77510/5D4563BF-445C-4D8D-AF56-0BAC336265F3/iPhone_4.7_15.8.8_19H422_Restore.ipsw'
DATA_OFF = 154122578          # rootfs dmg data inside the zip (stored)
DMG_SIZE = 5027997079
CACHE = os.path.expanduser('~/Developer/iphone6-linux/var/isp-a9/cache')
stats = {'fetched': 0}


def rng(a, n):
    key = os.path.join(CACHE, '%x-%x' % (a, n))
    if os.path.exists(key):
        return open(key, 'rb').read()
    r = urllib.request.Request(URL, headers={'Range': 'bytes=%d-%d' % (DATA_OFF + a, DATA_OFF + a + n - 1)})
    d = urllib.request.urlopen(r, timeout=120).read()
    assert len(d) == n
    stats['fetched'] += n
    open(key, 'wb').write(d)
    return d


class Dmg:
    def __init__(self):
        k = rng(DMG_SIZE - 512, 512)
        assert k[:4] == b'koly'
        self.data_fork_off = struct.unpack_from('>Q', k, 0x18)[0]
        xo, xl = struct.unpack_from('>QQ', k, 0xd8)
        pl = plistlib.loads(rng(xo, xl))
        self.chunks = []   # (sector_start, sector_count, type, comp_off, comp_len)
        for b in pl['resource-fork']['blkx']:
            d = b['Data']
            if d[:4] != b'mish':
                continue
            first = struct.unpack_from('>Q', d, 8)[0]
            n = struct.unpack_from('>I', d, 0xc8)[0]
            for i in range(n):
                t, _c, s, c, co, cl = struct.unpack_from('>IIQQQQ', d, 0xcc + 40 * i)
                if t in (0xffffffff, 0x7ffffffe):
                    continue
                self.chunks.append((first + s, c, t, co, cl))
        self.chunks.sort()
        self.starts = [c[0] for c in self.chunks]
        self.dcache = {}

    def chunk(self, i):
        if i in self.dcache:
            return self.dcache[i]
        s, c, t, co, cl = self.chunks[i]
        if t in (0, 2):
            d = bytes(c * 512)
        elif t == 1:
            d = rng(self.data_fork_off + co, cl)
        elif t == 0x80000007:
            d = lzfse.decompress(rng(self.data_fork_off + co, cl))
        elif t == 0x80000005:
            d = zlib.decompress(rng(self.data_fork_off + co, cl))
        else:
            raise ValueError('chunk type %#x' % t)
        assert len(d) == c * 512, (len(d), c * 512, hex(t))
        if len(self.dcache) > 64:
            self.dcache.clear()
        self.dcache[i] = d
        return d

    def read(self, off, n):
        out = bytearray()
        while n:
            sec = off // 512
            i = bisect.bisect_right(self.starts, sec) - 1
            s, c, *_ = self.chunks[i]
            d = self.chunk(i)
            o = off - s * 512
            take = min(n, len(d) - o)
            assert take > 0
            out += d[o:o + take]
            off += take; n -= take
        return bytes(out)


if __name__ == '__main__':
    dm = Dmg()
    from collections import Counter
    print(len(dm.chunks), Counter(hex(c[2]) for c in dm.chunks))
    print(max(c[1] for c in dm.chunks) * 512)
    b = dm.read(0, 4096)
    print(b[32:36], b[:64].hex())
