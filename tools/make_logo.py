"""Draws Hindcut's Discord pictures. Everything important sits inside a circle, because Discord cuts icons round."""
import math
from PIL import Image, ImageDraw, ImageFilter
OUT = 'assets/'
def background(n):
    im = Image.new('RGB', (n, n)); px = im.load()
    stops = [(0, (122, 52, 87)), (.45, (58, 26, 62)), (1, (14, 11, 18))]
    for y in range(n):
        for x in range(n):
            t = min(1, math.hypot(x - .66 * n, y - .98 * n) / (1.12 * n))
            for (a, c), (b, d) in zip(stops, stops[1:]):
                if t <= b: u = (t - a) / (b - a); px[x, y] = tuple(round(c[i] + (d[i] - c[i]) * u) for i in range(3)); break
    return im
def logo(size=1024):
    s = size * 2; im = background(256).resize((s, s), Image.BICUBIC).convert('RGBA'); u = s / 1024
    bars = [(192, 215, '#7a6c84'), (350, 330, '#a08fa9'), (508, 535, '#ffa9c0'), (666, 405, '#ffa9c0')]; w, base = 124, 792
    def draw(target, colour=None):
        d = ImageDraw.Draw(target)
        for x, h, c in bars: d.rounded_rectangle((x * u, (base - h) * u, (x + w) * u, base * u), 38 * u, fill=colour or c)
    glow = Image.new('RGBA', (s, s), (255, 169, 192, 0)); g = ImageDraw.Draw(glow)
    for x, h, _ in bars[2:]: g.rounded_rectangle((x * u, (base - h) * u, (x + w) * u, base * u), 30 * u, fill=(255, 169, 192, 130))
    small = glow.resize((s // 8, s // 8)).filter(ImageFilter.GaussianBlur(9)).resize((s, s), Image.BICUBIC); im.alpha_composite(small); draw(im)
    d = ImageDraw.Draw(im); d.ellipse((690 * u, 208 * u, 842 * u, 360 * u), fill='#ff5a52')
    return im.convert('RGB').resize((size, size), Image.LANCZOS)
def recording(size=512):
    s = size * 4; im = Image.new('RGB', (s, s), '#131117'); d = ImageDraw.Draw(im); c = s / 2
    d.ellipse((c - .34 * s, c - .34 * s, c + .34 * s, c + .34 * s), outline='#5c2a33', width=int(.045 * s)); d.ellipse((c - .21 * s, c - .21 * s, c + .21 * s, c + .21 * s), fill='#ff5a52')
    return im.resize((size, size), Image.LANCZOS)
a = logo(); a.save(OUT + 'hindcut_logo.png'); b = recording(); b.save(OUT + 'recording.png')
