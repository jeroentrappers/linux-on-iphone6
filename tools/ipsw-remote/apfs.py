# Minimal read-only APFS walker over the remote rootfs DMG (udif.Dmg).
import struct, sys, zlib
import udif, lzfse

PART = 34 * 512
BS = 4096
dm = udif.Dmg()


def blk(n):
    return dm.read(PART + n * BS, BS)


def fletcher_ok(b):
    s1 = s2 = 0
    for (w,) in struct.iter_unpack('<I', b[8:]):
        s1 = (s1 + w) % 0xffffffff
        s2 = (s2 + s1) % 0xffffffff
    c1 = 0xffffffff - ((s1 + s2) % 0xffffffff)
    c2 = 0xffffffff - ((s1 + c1) % 0xffffffff)
    return struct.unpack_from('<Q', b, 0)[0] == (c2 << 32) | c1


def obj(n):
    b = blk(n)
    assert fletcher_ok(b), 'bad checksum at block %d' % n
    return b


class BTree:
    def __init__(self, root, resolve=None, keycmp=None):
        self.root = root            # physical block of the root
        self.resolve = resolve      # virtual oid -> physical block (or None for physical tree)

    def node(self, paddr):
        b = obj(paddr)
        flags, level, nkeys = struct.unpack_from('<HHI', b, 0x20)
        toff, tlen = struct.unpack_from('<HH', b, 0x28)
        is_root = flags & 1
        fixed = flags & 4
        hashed = flags & 8
        ktab = 0x38 + toff
        kstart = ktab + tlen
        vend = BS - (40 if is_root else 0)
        ents = []
        for i in range(nkeys):
            if fixed:
                ko, vo = struct.unpack_from('<HH', b, ktab + 4 * i)
                kl = 16
                vl = 16 if level == 0 else 8
            else:
                ko, kl, vo, vl = struct.unpack_from('<HHHH', b, ktab + 8 * i)
            k = b[kstart + ko:kstart + ko + kl]
            v = b[vend - vo:vend - vo + vl] if vo != 0xffff else b''
            ents.append((k, v))
        return level, ents, hashed

    def child(self, v):
        oid = struct.unpack_from('<Q', v, 0)[0]
        return self.resolve(oid) if self.resolve else oid

    def scan(self, lo, hi, keyfn, paddr=None):
        """yield (k, v) for leaf records with lo <= keyfn(k) <= hi"""
        if paddr is None:
            paddr = self.root
        level, ents, _ = self.node(paddr)
        if level == 0:
            for k, v in ents:
                if lo <= keyfn(k) <= hi:
                    yield k, v
            return
        for i, (k, v) in enumerate(ents):
            kk = keyfn(k)
            nxt = keyfn(ents[i + 1][0]) if i + 1 < len(ents) else None
            if kk > hi:
                break
            if nxt is not None and nxt < lo:
                continue
            yield from self.scan(lo, hi, keyfn, self.child(v))


def omap_lookup_factory(omap_paddr):
    om = obj(omap_paddr)
    tree_oid = struct.unpack_from('<Q', om, 0x30)[0]
    t = BTree(tree_oid)
    cache = {}

    def look(oid):
        if oid in cache:
            return cache[oid]
        best = None
        for k, v in t.scan((oid,), (oid,), lambda k: (struct.unpack_from('<Q', k, 0)[0],)):
            xid = struct.unpack_from('<Q', k, 8)[0]
            if best is None or xid > best[0]:
                best = (xid, struct.unpack_from('<Q', v, 8)[0])
        cache[oid] = best[1]
        return best[1]
    return look


nx = obj(0)
assert nx[32:36] == b'NXSB'
nx_omap = omap_lookup_factory(struct.unpack_from('<Q', nx, 0xa0)[0])
fs_oids = [o for o in struct.unpack_from('<100Q', nx, 0xb8) if o]
vols = []
for fo in fs_oids:
    vb = obj(nx_omap(fo))
    name = vb[0x2c0:0x3c0].split(b'\0')[0].decode()
    vols.append((name, vb))


def jkey(k):
    h = struct.unpack_from('<Q', k, 0)[0]
    return (h & ((1 << 60) - 1), h >> 60)


class Vol:
    def __init__(self, vb):
        self.vb = vb
        self.incompat = struct.unpack_from('<Q', vb, 0x38)[0]
        self.root_type = struct.unpack_from('<I', vb, 0x74)[0]
        self.omap = omap_lookup_factory(struct.unpack_from('<Q', vb, 0x80)[0])
        root = struct.unpack_from('<Q', vb, 0x88)[0]
        physical = (self.root_type & 0xc0000000) == 0x40000000
        if physical:
            self.fs = BTree(root)
        else:
            self.fs = BTree(self.omap(root), self.omap)
        self.fext_oid = struct.unpack_from('<Q', vb, 0x408)[0]
        self.fext = BTree(self.fext_oid) if self.fext_oid else None

    def records(self, oid, typ):
        return list(self.fs.scan((oid, typ), (oid, typ), jkey))

    def lookup(self, parent, name):
        for k, v in self.records(parent, 9):
            nl = struct.unpack_from('<I', k, 8)[0] & 0x3ff
            n = k[12:12 + nl].rstrip(b'\0').decode(errors='replace')
            if n != name:
                nl2 = struct.unpack_from('<H', k, 8)[0]
                n2 = k[10:10 + nl2].rstrip(b'\0').decode(errors='replace')
                if n2 != name:
                    continue
            return struct.unpack_from('<Q', v, 0)[0]
        return None

    def listdir(self, parent):
        out = []
        for k, v in self.records(parent, 9):
            nl = struct.unpack_from('<I', k, 8)[0] & 0x3ff
            out.append((k[12:12 + nl].rstrip(b'\0').decode(errors='replace'), struct.unpack_from('<Q', v, 0)[0]))
        return out

    def path(self, p):
        oid = 2  # root directory
        for c in p.strip('/').split('/'):
            oid = self.lookup(oid, c)
            if oid is None:
                return None
        return oid

    def inode(self, oid):
        r = self.records(oid, 3)
        return r[0][1] if r else None

    def xattrs(self, oid):
        out = {}
        for k, v in self.records(oid, 4):
            nl = struct.unpack_from('<H', k, 8)[0]
            name = k[10:10 + nl].rstrip(b'\0').decode()
            out[name] = v
        return out

    def extents(self, private_id):
        ex = []
        if self.fext:
            for k, v in self.fext.scan((private_id,), (private_id,), lambda k: (struct.unpack_from('<Q', k, 0)[0],)):
                la = struct.unpack_from('<Q', k, 8)[0]
                lf, pb = struct.unpack_from('<QQ', v, 0)
                ex.append((la, lf & ((1 << 56) - 1), pb))
        if not ex:
            for k, v in self.records(private_id, 8):
                la = struct.unpack_from('<Q', k, 8)[0]
                lf, pb = struct.unpack_from('<QQ', v, 0)
                ex.append((la, lf & ((1 << 56) - 1), pb))
        return sorted(ex)

    def read_stream(self, private_id, size):
        out = bytearray()
        for la, ln, pb in self.extents(private_id):
            assert la == len(out), (la, len(out))
            out += dm.read(PART + pb * BS, ln) if pb else bytes(ln)
        return bytes(out[:size])

    def read_file(self, oid):
        ino = self.inode(oid)
        private_id = struct.unpack_from('<Q', ino, 8)[0]
        flags = struct.unpack_from('<Q', ino, 0x30)[0]
        bsd = struct.unpack_from('<I', ino, 0x44)[0]
        size = None
        # xfields
        if len(ino) > 0x5c:
            n, used = struct.unpack_from('<HH', ino, 0x5c)
            hdr = 0x60; data = hdr + 4 * n
            for i in range(n):
                t, f, sz = struct.unpack_from('<BBH', ino, hdr + 4 * i)
                if t == 8:
                    size = struct.unpack_from('<Q', ino, data)[0]
                data += (sz + 7) & ~7
        xa = self.xattrs(oid)
        if bsd & 0x20 and 'com.apple.decmpfs' in xa:   # UF_COMPRESSED
            return self.decmpfs(xa)
        return self.read_stream(private_id, size or 0)

    def xattr_data(self, v):
        flags, ln = struct.unpack_from('<HH', v, 0)
        if flags & 2:
            return v[4:4 + ln]
        xid = struct.unpack_from('<Q', v, 4)[0]
        size = struct.unpack_from('<Q', v, 12)[0]
        return self.read_stream(xid, size)

    def decmpfs(self, xa):
        h = self.xattr_data(xa['com.apple.decmpfs'])
        magic, typ, usize = struct.unpack_from('<IIQ', h, 0)
        assert magic == 0x636d7066, hex(magic)
        if typ in (3, 7, 11, 9):
            d = h[16:]
            if typ == 3:
                return d[1:1 + usize] if d[0] == 0xff else zlib.decompress(d)
            if typ == 7:
                if d[0] == 0x06:
                    return d[1:1 + usize]
                o = bytearray(); lzfse.lzvn(d, 0, len(d), o, usize); return bytes(o)
            if typ == 11:
                return lzfse.decompress(d) if d[:3] == b'bvx' else d[1:1 + usize]
            return d[:usize]
        rf = self.xattr_data(xa['com.apple.ResourceFork'])
        if typ == 4:
            doff = struct.unpack_from('>I', rf, 0)[0]
            n = struct.unpack_from('<I', rf, doff + 4)[0]
            out = bytearray()
            for i in range(n):
                o, l = struct.unpack_from('<II', rf, doff + 8 + 8 * i)
                blkd = rf[doff + 4 + o:doff + 4 + o + l]
                out += blkd[1:] if blkd[0] == 0xff else zlib.decompress(blkd)
            return bytes(out[:usize])
        if typ in (8, 12):
            nb = (usize + 0xffff) // 0x10000
            offs = struct.unpack_from('<%dI' % (nb + 1), rf, 0)
            out = bytearray()
            for i in range(nb):
                d = rf[offs[i]:offs[i + 1]]
                want = min(0x10000, usize - len(out))
                if typ == 8:
                    if d[0] == 0x06:
                        out += d[1:1 + want]
                    else:
                        o = bytearray(); lzfse.lzvn(d, 0, len(d), o, want); out += o
                else:
                    out += lzfse.decompress(d) if d[:3] == b'bvx' else d[1:1 + want]
            return bytes(out[:usize])
        raise ValueError('decmpfs type %d' % typ)


if __name__ == '__main__':
    for n, vb in vols:
        print('volume', repr(n), 'incompat %#x' % struct.unpack_from('<Q', vb, 0x38)[0],
              'root_type %#x' % struct.unpack_from('<I', vb, 0x74)[0],
              'fext %#x' % struct.unpack_from('<Q', vb, 0x408)[0])
    print(udif.stats)
