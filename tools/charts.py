"""charts.py - the pictures in the README, drawn from rig runs (tests/rig). Needs numpy and Pillow only.

  charts.py frametimes OUT.png SECTION "TITLE" "SUBTITLE" OFF_RUN ON_RUN     every frame of one run each, same scale, one above the other
                                                                             (two more arguments name the two runs, if they are not "off" and "on")
  charts.py bars OUT.png "TITLE" "SUBTITLE" UNIT "LABEL=VALUE" ...            a few values of one kind, as horizontal bars
  charts.py hero OUT.jpg PICTURE "LINE 1" "LINE 2" ...                        a screenshot with the headline numbers on it
                                                                             (a line "A -> B | WHAT | +N %" becomes one row, a line "~ ..." small print)
  charts.py png OUT.png SHOT.raw                                             a screenshot of the rig (its `shot` command) as a PNG
  charts.py same OUT.jpg "TITLE" "SUBTITLE" "NAME=OFF.raw,ON.raw,OFF2.raw" ...  the same frozen scene with the fix off and on, side by
                                                                             side, and how much the two pictures differ
A run is a folder with frames.csv and LaughlessPerfFix.log. Colours and mark sizes: one fixed colour per side in every picture
(orange: the game as it is, blue: with the fix), text in the text colours only, thin marks, hairline grid."""
import sys, os, re, csv
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageFilter

SURFACE, PLANE = '#191919', '#0b0b0b'
INK, INK2, GRID, AXIS = '#efefef', '#9c9c9c', '#303030', '#474747'
OFF, ON, GOOD = '#e76624', '#338ced', '#53c556'     # series 2, series 1, "better" in a delta
K = 2                                               # everything is drawn at twice the size and scaled down: smooth edges
FONTS = r'C:\Windows\Fonts'
def font(px, weight='regular'):
    f = {'regular': 'segoeui.ttf', 'semibold': 'seguisb.ttf', 'bold': 'segoeuib.ttf'}[weight]
    try: return ImageFont.truetype(os.path.join(FONTS, f), int(px * K))
    except OSError: return ImageFont.load_default()

def clock(t): h, m, s = t.split(':'); return int(h) * 3600 + int(m) * 60 + float(s)
def load(run, section):
    """-> t (s from the start of the section), ms, and the times an autosave was asked for"""
    t, ms = [], []
    for x in csv.DictReader(open(os.path.join(run, 'frames.csv'), newline='')):
        if x['qpc'] and x['section'] == section: t.append(float(x['t'])); ms.append(float(x['ms']))
    t, ms = np.array(t), np.array(ms)
    saves, begin = [], None
    for l in open(os.path.join(run, 'LaughlessPerfFix.log'), encoding='utf-8', errors='replace'):
        m = re.match(r'(\d\d:\d\d:\d\d\.\d+) \[rig\] begin (.*)', l)
        if m and m[2].strip() == section: begin = clock(m[1])
    sec = None
    for l in open(os.path.join(run, 'LaughlessPerfFix.log'), encoding='utf-8', errors='replace'):  # every save the game made in the section
        m = re.match(r'(\d\d:\d\d:\d\d\.\d+) \[(rig|save)\] (.*)', l)
        if not m: continue
        if m[2] == 'rig' and m[3].startswith('begin '): sec = m[3][6:].strip()
        elif m[2] == 'rig' and m[3].startswith('end'): sec = None
        elif m[2] == 'save' and ' MB in ' in m[3] and sec == section and begin is not None: saves.append(clock(m[1]) - begin)
    return t - t[0], ms, saves
def numbers(ms):
    v = np.sort(ms); w = v[-max(1, len(v) // 100):]
    return dict(fps=1000 * len(v) / v.sum(), low=1000 * len(w) / w.sum(), longest=v[-1], over33=int((v >= 33.3).sum()), over16=int((v > 16.7).sum()),
                frames=len(v), secs=v.sum() / 1000)

class Canvas:
    def __init__(self, w, h):
        self.w, self.h = w, h
        self.im = Image.new('RGB', (w * K, h * K), SURFACE); self.d = ImageDraw.Draw(self.im)
    def text(self, x, y, s, px=14, fill=INK, weight='regular', anchor='la'):
        self.d.text((x * K, y * K), s, font=font(px, weight), fill=fill, anchor=anchor)
    def width(self, s, px=14, weight='regular'): return self.d.textlength(s, font=font(px, weight)) / K
    def line(self, x0, y0, x1, y1, fill, w=1.0): self.d.line((x0 * K, y0 * K, x1 * K, y1 * K), fill=fill, width=max(1, round(w * K)))
    def dashed(self, x0, x1, y, fill, w=1.5, on=6, off=4):
        x = x0
        while x < x1: self.line(x, y, min(x + on, x1), y, fill, w); x += on + off
    def rect(self, x0, y0, x1, y1, fill, r=0, corners=None):
        self.d.rounded_rectangle((x0 * K, y0 * K, x1 * K, y1 * K), radius=r * K, fill=fill, corners=corners) if r else self.d.rectangle((x0 * K, y0 * K, x1 * K, y1 * K), fill=fill)
    def save(self, path):
        self.im.resize((self.w, self.h), Image.LANCZOS).save(path, optimize=True)
        print(path, os.path.getsize(path) // 1024, 'KB')

def frametimes(out, section, title, subtitle, off_run, on_run, names=('The game as it is', 'With the fix')):
    runs = [(names[0], OFF, load(off_run, section)), (names[1], ON, load(on_run, section))]
    W, H, L, R_, top, gap, ph = 1600, 900, 76, 40, 168, 84, 280
    c = Canvas(W, H)
    c.text(L, 30, title, 30, INK, 'semibold'); c.text(L, 76, subtitle, 16, INK2)
    if any(r[2][2] for r in runs):  # the key for the marks under the axes
        w = c.width('the game saves', 15); x = W - R_ - w
        c.text(x, 78, 'the game saves', 15, INK2); c.d.polygon([((x - 14) * K, 82 * K), ((x - 20) * K, 93 * K), ((x - 8) * K, 93 * K)], fill=INK)
    span = max(r[2][0][-1] for r in runs); peak = max(r[2][1].max() for r in runs)
    step = next(s for s in (10, 20, 25, 50, 100, 200) if peak / s <= 6.5); ymax = step * int(np.ceil(peak * 1.06 / step))
    xstep = next(s for s in (10, 15, 30, 60, 120) if span / s <= 14)
    pw = W - L - R_
    for i, (name, col, (t, ms, saves)) in enumerate(runs):
        y0 = top + i * (ph + gap); y1 = y0 + ph
        X = lambda v: L + v / span * pw
        Y = lambda v: y1 - min(v, ymax) / ymax * ph
        n = numbers(ms)
        # the panel's name with its key, and its numbers (text in the text colours; the key carries the colour)
        c.rect(L, y0 - 31, L + 14, y0 - 17, col, 3); c.text(L + 22, y0 - 37, name, 18, INK, 'semibold')
        c.text(W - R_, y0 - 35, '%.0f fps on average  ·  1 %% low %.0f fps  ·  longest frame %.0f ms  ·  %d frames of 33 ms or more' % (n['fps'], n['low'], n['longest'], n['over33']), 15, INK2, anchor='ra')
        for v in range(0, ymax + 1, step):
            c.line(L, Y(v), W - R_, Y(v), AXIS if v == 0 else GRID, 1); c.text(L - 10, Y(v), '%d' % v, 13, INK2, anchor='rm')
        c.text(L - 10, y0 - 14, 'ms', 13, INK2, anchor='rm')
        notes = []
        for ref, what in ((16.7, '16.7 ms = 60 fps'), (33.3, '33.3 ms = 30 fps')):
            if ref < ymax * 0.9: c.dashed(L, W - R_, Y(ref), INK2, 1.2); notes.append((Y(ref), what))
        # every frame is a point of the line: how long it took, at the moment it was shown
        c.d.line([(X(a) * K, Y(b) * K) for a, b in zip(t, ms)], fill=col, width=3, joint='curve')
        for y, what in notes:  # the names of the reference lines, on a patch of the surface so the data line does not cross them
            w = c.width(what, 12); c.rect(W - R_ - w - 10, y - 19, W - R_, y - 3, SURFACE); c.text(W - R_ - 4, y - 4, what, 12, INK2, anchor='rd')
        # the longest frame, named; every autosave, marked under the axis
        k = int(np.argmax(ms)); lx = X(t[k])
        c.text(min(max(lx, L + 40), W - R_ - 40), Y(ms[k]) - 6, '%.0f ms' % ms[k], 13, INK, 'semibold', anchor='md')
        for s in saves: c.d.polygon([(X(s) * K, (y1 + 4) * K), ((X(s) - 5) * K, (y1 + 13) * K), ((X(s) + 5) * K, (y1 + 13) * K)], fill=INK)
        for v in range(0, int(span) + 1, xstep): c.text(X(v), y1 + 20, '%d:%02d' % (v // 60, v % 60), 13, INK2, anchor='ma')
    c.text(W - R_, H - 28, 'time, min:s', 13, INK2, anchor='ra')
    c.save(out)
    for name, _, (t, ms, saves) in runs: print('  %-18s' % name, {k: round(v, 1) for k, v in numbers(ms).items()}, 'autosaves at', [round(s) for s in saves])

def bars(out, title, subtitle, unit, items):
    rows = [(a.split('=')[0], float(a.split('=')[1].split(':')[0]), a.split(':')[1] if ':' in a.split('=')[1] else 'on') for a in items]
    W, L, R_, top, rh = 1600, 330, 150, 130, 62
    H = top + rh * len(rows) + 24
    c = Canvas(W, H)
    c.text(60, 30, title, 30, INK, 'semibold'); c.text(60, 76, subtitle, 16, INK2)
    peak = max(v for _, v, _ in rows); pw = W - L - R_
    c.line(L, top - 8, L, top + rh * len(rows) - 14, AXIS, 1)
    for i, (label, v, kind) in enumerate(rows):
        y = top + i * rh
        c.text(L - 16, y + 11, label, 17, INK, anchor='rm')
        x1 = L + v / peak * pw
        c.rect(L, y, x1, y + 22, OFF if kind == 'off' else ON, 4, corners=(False, True, True, False))
        c.text(x1 + 10, y + 11, ('%.0f %s' if v >= 20 else '%.1f %s') % (v, unit), 17, INK, 'semibold', anchor='lm')
    c.save(out)

def hero(out, picture, lines, crop=None):
    W, H = 1280, 720
    im = Image.open(picture).convert('RGB')
    if crop: l, t_, r, b = [float(v) for v in crop.split(',')]; im = im.crop((int(l * im.width), int(t_ * im.height), int(r * im.width), int(b * im.height)))
    s = max(W / im.width, H / im.height); im = im.resize((round(im.width * s), round(im.height * s)), Image.LANCZOS)
    x = (im.width - W) // 2; y = (im.height - H) // 2; im = im.crop((x, y, x + W, y + H))
    # a soft dark band on the left so the text reads on any picture
    shade = Image.new('L', (W, H), 0); sd = ImageDraw.Draw(shade)
    for px in range(W): sd.line((px, 0, px, H), fill=int(190 * max(0.0, 1 - px / (W * 0.82)) ** 0.75))
    im = Image.composite(Image.new('RGB', (W, H), PLANE), im, shade)
    big = Image.new('RGBA', (W * K, H * K), (0, 0, 0, 0)); d = ImageDraw.Draw(big)
    def text(x, y, s, px, fill, weight='regular', spacing=0):
        f = font(px, weight)
        if not spacing: d.text((x * K, y * K), s, font=f, fill=fill); return d.textlength(s, font=f) / K
        cx = x
        for ch in s: d.text((cx * K, y * K), ch, font=f, fill=fill); cx += d.textlength(ch, font=f) / K + spacing
        return cx - x
    notes = [l[1:].strip() for l in lines if l.startswith('~')]; lines = [l for l in lines if not l.startswith('~')]
    rows = sum('|' in l for l in lines)
    y = 132 - 16 * max(0, rows - 3)
    for i, n in enumerate(notes): text(72, H - 34 - 22 * (len(notes) - 1 - i), n, 15, '#c9c9c9')
    text(72, y, lines[0].upper(), 22, '#d9c08a', 'semibold', spacing=7); y += 40
    text(72, y, lines[1].upper(), 64, INK, 'bold'); y += 92
    d.line((72 * K, y * K, 250 * K, y * K), fill='#d9c08a', width=2 * K); y += 26
    for l in lines[2:]:
        if '|' in l:
            vals, what, delta = [p.strip() for p in l.split('|')]
            a, b = [p.strip() for p in vals.split('->')]
            x = 72 + text(72, y, delta.replace('-', '\u2212'), 40, GOOD, 'bold') + 16
            x += text(x, y, what.upper(), 40, INK, 'semibold') + 18
            x += text(x, y + 9, a + '  \u2192  ', 30, INK2, 'semibold')
            text(x, y + 9, b, 30, INK, 'bold'); y += 62
        else:
            y += 10; text(72, y, l.upper(), 22, '#d9c08a', 'semibold', spacing=2); y += 36
    words = big.resize((W, H), Image.LANCZOS)
    dark = Image.new('RGBA', (W, H), (0, 0, 0, 0)); dark.putalpha(words.getchannel('A').filter(ImageFilter.GaussianBlur(7)).point(lambda v: min(255, v * 2)))  # a soft shadow under the words
    im = Image.alpha_composite(Image.alpha_composite(im.convert('RGBA'), dark), words).convert('RGB')
    im.save(out, quality=92); print(out, os.path.getsize(out) // 1024, 'KB')

def raw(path):
    """a picture of the rig: int32 width, height, then 16-bit RGB (value * 256), the average of several pictures"""
    b = np.fromfile(path, dtype=np.uint16); w, h = np.frombuffer(b[:4].tobytes(), np.int32)
    return (b[4:].reshape(h, w, 3) / 256).astype(np.float32)
def picture(a): return Image.fromarray(np.clip(a + .5, 0, 255).astype(np.uint8))
def differ(a, b):
    d = np.abs(a - b); return d.mean(), (d.max(2) > 4).mean() * 100

def same(out, title, subtitle, groups):
    W, M, G = 1600, 40, 16
    pw = (W - 2 * M - G) // 2; ph = pw * 9 // 16
    rows = []
    for g in groups:
        name, files = g.split('='); f = [raw(x) for x in files.split(',')]
        rows.append((name, f[0], f[1], differ(f[0], f[1]), differ(f[0], f[2]) if len(f) > 2 else None))
    top, rh = 120, ph + 74
    H = top + rh * len(rows) + 6
    c = Canvas(W, H)
    c.text(M, 28, title, 30, INK, 'semibold'); c.text(M, 74, subtitle, 16, INK2)
    for i, (name, off, on, d, noise) in enumerate(rows):
        y = top + i * rh
        for k, (a, label, col) in enumerate(((off, 'Every fix off', OFF), (on, 'Every fix on', ON))):
            x = M + k * (pw + G)
            c.im.paste(picture(a).resize((pw * K, ph * K), Image.LANCZOS), (x * K, y * K))
            w = c.width(label, 15, 'semibold')
            c.rect(x + 12, y + 12, x + 12 + w + 40, y + 44, SURFACE, 6); c.rect(x + 22, y + 22, x + 34, y + 34, col, 3)
            c.text(x + 42, y + 28, label, 15, INK, 'semibold', anchor='lm')
        note = '%s. Off against on: the pictures differ by %.2f of 255 brightness steps on average' % (name, d[0])
        if noise: note += '. Two pictures with every fix off both times differ by %.2f' % noise[0]
        c.text(M, y + ph + 12, note + '.', 15, INK2)
        print('  %s: off/on mean %.3f, over 4 steps %.2f %%' % (name, d[0], d[1]), ('| off/off mean %.3f, %.2f %%' % noise) if noise else '')
    c.im.resize((c.w, c.h), Image.LANCZOS).save(out, quality=90); print(out, os.path.getsize(out) // 1024, 'KB')

if __name__ == '__main__':
    a = sys.argv[1:]
    if a[0] == 'frametimes': frametimes(a[1], a[2], a[3], a[4], a[5], a[6], *([a[7:9]] if len(a) >= 9 else []))
    elif a[0] == 'bars': bars(a[1], a[2], a[3], a[4], a[5:])
    elif a[0] == 'hero': hero(a[1], a[2].split('@')[0], a[3:], a[2].split('@')[1] if '@' in a[2] else None)  # PICTURE@left,top,right,bottom as shares of it
    elif a[0] == 'png': picture(raw(a[2])).save(a[1]); print(a[1])
    elif a[0] == 'same': same(a[1], a[2], a[3], a[4:])
