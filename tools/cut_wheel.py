# Cut the steering wheel out of a photo on a light background.
# Usage: cut_wheel.py <in.jpg> <outdir>
import sys, math
from PIL import Image, ImageFilter
src = Image.open(sys.argv[1]).convert('RGB')
W, H = src.size
px = src.load()
lum = lambda c: 0.299*c[0] + 0.587*c[1] + 0.114*c[2]
# Dark-pixel extents give the rim's outer circle.
xs, ys = [], []
for y in range(0, H, 2):
    for x in range(0, W, 2):
        if lum(px[x, y]) < 90:
            xs.append(x); ys.append(y)
x0, x1, y0, y1 = min(xs), max(xs), min(ys), max(ys)
cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
r_out = max(x1 - x0, y1 - y0) / 2 + 3
print("bbox", x0, x1, y0, y1, "centre", cx, cy, "radius", r_out)
# Hub: find the yellow badge (saturated, bright) for its centre and radius.
hx, hy = [], []
for y in range(0, H, 2):
    for x in range(0, W, 2):
        r, g, b = px[x, y]
        if r > 170 and g > 150 and b < 120:
            hx.append(x); hy.append(y)
hcx, hcy = (min(hx) + max(hx)) / 2, (min(hy) + max(hy)) / 2
hr = max(max(hx) - min(hx), max(hy) - min(hy)) / 2
print("badge centre", hcx, hcy, "radius", hr)
alpha = Image.new('L', (W, H), 0)
ap = alpha.load()
for y in range(H):
    for x in range(W):
        d = math.hypot(x - cx, y - cy)
        if d > r_out + 1:
            continue
        a = max(0.0, min(1.0, (178 - lum(px[x, y])) / 32.0))
        if math.hypot(x - hcx, y - hcy) < hr + 22:        # badge + its dark bezel: solid
            a = 1.0
        edge = max(0.0, min(1.0, (r_out + 1 - d) / 2.0))   # soft outer edge
        ap[x, y] = int(255 * a * edge)
alpha = alpha.filter(ImageFilter.MedianFilter(3))
alpha = alpha.filter(ImageFilter.MaxFilter(7)).filter(ImageFilter.MinFilter(7))   # fill highlight specks
full = src.convert('RGBA'); full.putalpha(alpha)
box = (int(cx - r_out - 2), int(cy - r_out - 2), int(cx + r_out + 2), int(cy + r_out + 2))
full = full.crop(box).resize((512, 512), Image.LANCZOS)
# Plain hub version: badge replaced by a dark plastic cap with a soft rim highlight.
plain = full.copy(); pp = plain.load()
s = 512 / (box[2] - box[0])
bx, by, br = (hcx - box[0]) * s, (hcy - box[1]) * s, (hr + 4) * s
for y in range(512):
    for x in range(512):
        d = math.hypot(x - bx, y - by)
        if d <= br:
            t = d / br
            v = int(34 + 16 * (1 - t) + (22 if 0.86 < t < 0.94 else 0))
            pp[x, y] = (v, v, v + 2, 255)
out = sys.argv[2]
plain.save(out + '/vr_wheel.png'); full.save(out + '/wheel_full.png')
plain.save(out + '/vr_wheel.bmp'); full.save(out + '/wheel.bmp')
for name, im in (('plain', plain), ('full', full)):
    bg = Image.new('RGBA', im.size, (255, 0, 255, 255)); bg.alpha_composite(im); bg.convert('RGB').save(out + '/preview_' + name + '.png')
print("hub", bx, by, br)
