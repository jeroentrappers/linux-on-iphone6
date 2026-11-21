# Stream llvm-objdump output of locationd; resolve adrp+add to C strings (TEXT segment: VA - 0x100000000 = file offset).
# usage: llvm-objdump ... | xref.py BIN > annotated   (annotates every line whose adrp+add target is a printable C string)
import re, sys
d = open(sys.argv[1], 'rb').read()
BASE = 0x100000000
def cstr(va):
    o = va - BASE
    if not (0 <= o < len(d)):
        return None
    e = d.find(b'\0', o, o + 200)
    if e <= o:
        return None
    s = d[o:e]
    if all(32 <= c < 127 for c in s) and len(s) >= 4:
        return s.decode()
    return None
pages = {}
for line in sys.stdin:
    line = line.rstrip('\n')
    m = re.search(r'adrp\s+(x\d+), 0x([0-9a-f]+)', line)
    if m:
        pages[m.group(1)] = int(m.group(2), 16)
    m = re.search(r'add\s+(x\d+), (x\d+), #0x([0-9a-f]+)', line)
    if m and m.group(2) in pages:
        s = cstr(pages[m.group(2)] + int(m.group(3), 16))
        if s:
            line += ' ; "' + s[:100] + '"'
    print(line)
