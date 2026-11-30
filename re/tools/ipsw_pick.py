#!/usr/bin/env python3
"""Extract selected members of a remote IPSW (zip) with HTTP range requests, without downloading it whole.
usage: ipsw_pick.py URL OUTDIR [substring ...]   (no substrings: list members with their sizes)
IPSW URLs: https://api.ipsw.me/v4/device/<ProductType>?type=ipsw"""
import io, os, sys, urllib.request, zipfile


class HTTPFile(io.RawIOBase):
    def __init__(self, url):
        self.url, self.pos = url, 0
        req = urllib.request.Request(url, method="HEAD")
        self.size = int(urllib.request.urlopen(req).headers["Content-Length"])

    def seekable(self): return True
    def readable(self): return True
    def tell(self): return self.pos

    def seek(self, off, whence=0):
        self.pos = {0: off, 1: self.pos + off, 2: self.size + off}[whence]
        return self.pos

    def readinto(self, b):
        if self.pos >= self.size:
            return 0
        end = min(self.pos + len(b), self.size) - 1
        req = urllib.request.Request(self.url, headers={"Range": f"bytes={self.pos}-{end}"})
        data = urllib.request.urlopen(req).read()
        b[:len(data)] = data
        self.pos += len(data)
        return len(data)


url, out, pats = sys.argv[1], sys.argv[2], sys.argv[3:]
z = zipfile.ZipFile(io.BufferedReader(HTTPFile(url), buffer_size=1 << 20))
for i in z.infolist():
    if not pats:
        print(i.file_size, i.filename)
        continue
    if any(p in i.filename for p in pats) and not i.is_dir():
        dst = os.path.join(out, os.path.basename(i.filename))
        with z.open(i) as src, open(dst, "wb") as f:
            while chunk := src.read(1 << 20):
                f.write(chunk)
        print("got", i.filename, i.file_size)
