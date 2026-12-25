"""Draws Hindcut's own icon: a row of seconds with the last ones cut out and kept."""
from PIL import Image, ImageDraw
def draw(n, live):
    k = 8; s = n * k; im = Image.new('RGBA', (s, s)); d = ImageDraw.Draw(im); u = s / 32
    d.rounded_rectangle((u, u, 31*u, 31*u), 8*u, fill='#131117')
    for i, h in enumerate((7, 11, 17, 13)):
        x = (6 + i * 5.4) * u
        d.rounded_rectangle((x, (24.5 - h) * u, x + 3.8*u, 24.5*u), 1.1*u, fill=('#ffa9c0' if i > 1 else '#6a6073') if live else '#827889')
    if live: d.ellipse((20.5*u, 3*u, 29*u, 11.5*u), fill='#ff5a52', outline='#131117', width=int(1.2*u))
    return im.resize((n, n), Image.LANCZOS)
for name, live in (('recording', 1), ('paused', 0)):
    a = [draw(n, live) for n in (256, 64, 48, 40, 32, 24, 20, 16)]
    a[0].save(f'assets/{name}.ico', append_images=a[1:], sizes=[i.size for i in a])
