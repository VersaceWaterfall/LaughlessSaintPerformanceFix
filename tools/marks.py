"""Lists where a save file holds engine names and byte arrays, so the self-test can replay the save through the game's code.
Usage: python marks.py AutoSave.sav out.marks      (only reads the save)"""
import struct, sys
b = open(sys.argv[1], 'rb').read(); N = len(b)
I = struct.Struct('<i').unpack_from
marks = []  # (offset, length, kind): 1 = name (length-prefixed text), 2 = byte array (count + bytes)
def i32(o): return I(b, o)[0]
def end(o): n = i32(o); return o + 4 + (n if n >= 0 else -2 * n)
def text(o):
    n = i32(o)
    return ('' if n == 0 else b[o+4:o+3+n].decode('latin1') if n > 0 else b[o+4:o+4-2*n-2].decode('utf-16le')), end(o)
def name(o):
    s, e = text(o)
    marks.append((o, e - o, 1)); return s, e
o = 26; _, o = text(o); o += 4; n = i32(o); o += 4 + 20 * n; _, o = text(o)
body = o
def typename(o):
    s, o = name(o); k = i32(o); o += 4; ch = []
    for _ in range(k): c, o = typename(o); ch.append(c)
    return (s, ch), o
NATIVE = {'Vector','Rotator','Quat','Guid','DateTime','Timespan','LinearColor','Color','IntVector','Vector2D','IntPoint'}
def props(o, stop):
    while True:
        s, o = name(o)
        if s == 'None': return o
        t, o = typename(o); size = i32(o); fl = b[o+4]; o += 5
        if fl & 1: o += 4
        if fl & 2: o += 16
        if fl & 4: x = b[o]; o += 1 + (2 if x & 2 else 0)
        mark = len(marks)
        try: value(t, o, size, fl)
        except Exception: del marks[mark:]  # a layout this script does not know: replayed as plain bytes
        o += size
        if o > stop: raise ValueError
def struct_(t, o, size, fl):
    if fl & 8 or t[1][0][0] in NATIVE: return
    if props(o, o + size) != o + size: raise ValueError
def value(t, o, size, fl):
    k = t[0]
    if k == 'NameProperty': name(o)
    elif k == 'StructProperty': struct_(t, o, size, fl)
    elif k == 'ArrayProperty':
        inner, c = t[1][0], i32(o)
        if inner[0] == 'ByteProperty' and size == 4 + c: marks.append((o, size, 2))
        elif inner[0] == 'NameProperty':
            p = o + 4
            for _ in range(c): _, p = name(p)
        elif inner[0] == 'StructProperty' and not fl & 8:
            p = o + 4
            for _ in range(c): p = props(p, o + size)
            if p != o + size: raise ValueError
    elif k == 'MapProperty' and t[1][1][0] == 'StructProperty':
        p = o + 4; c = i32(p); p += 4
        for _ in range(c):
            if t[1][0][0] == 'StructProperty': p += 16
            else: _, p = name(p)
            p = props(p, o + size)
        if p != o + size: raise ValueError
props(body + 1, N)
marks.sort()
last = body
for m in marks:
    assert m[0] >= last; last = m[0] + m[1]
with open(sys.argv[2], 'wb') as f:
    f.write(struct.pack('<qi', body, len(marks)))
    for m in marks: f.write(struct.pack('<qii', *m))
print('body at', body, 'of', N, '| names', sum(m[2] == 1 for m in marks), '| byte arrays', sum(m[2] == 2 for m in marks),
      '| array bytes', sum(m[1] - 4 for m in marks if m[2] == 2))
