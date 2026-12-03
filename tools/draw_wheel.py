#!/usr/bin/env python3
"""Draw the original (generic) VR steering wheel picture: a black three-spoke
sports wheel with a plain hub and a grey top-centre marker. Output is a
512x512 32-bit BMP with transparency, as res/vr_wheel.bmp expects.

usage: draw_wheel.py out.bmp [preview.png]
"""
import sys
import numpy as np
from PIL import Image

S = 2048                      # drawn large, then shrunk for smooth edges
OUT = 512
y, x = np.mgrid[0:S, 0:S].astype(np.float32)
cx = cy = (S - 1) / 2
dx, dy = (x - cx) / (S / 2), (cy - y) / (S / 2)          # unit radius, y up
r = np.hypot(dx, dy)
ang = np.degrees(np.arctan2(dy, dx))                      # 0 = right, 90 = up

L = np.array([-0.35, 0.55, 0.76]); L /= np.linalg.norm(L)  # light: upper left, front
H = L + np.array([0, 0, 1.0]); H /= np.linalg.norm(H)

rgb = np.zeros((S, S, 3), np.float32)
alpha = np.zeros((S, S), np.float32)

def shade(base, nx, ny, nz, spec=0.35, power=30.0):
    d = np.clip(nx * L[0] + ny * L[1] + nz * L[2], 0, 1)
    s = np.clip(nx * H[0] + ny * H[1] + nz * H[2], 0, 1) ** power
    return np.clip(base[None, None, :] * (0.35 + 0.75 * d[..., None]) + spec * s[..., None], 0, 1)

def paint(mask, colour):
    rgb[mask] = colour[mask]
    alpha[mask] = 1.0

# Spokes (left, right, down): flat bars with bevelled edges, tapering outwards.
def spoke(direction_deg, w_in, w_out):
    a = np.radians(direction_deg)
    ux, uy = np.cos(a), np.sin(a)
    along = dx * ux + dy * uy
    across = -dx * uy + dy * ux
    t = np.clip((along - 0.22) / (0.86 - 0.22), 0, 1)
    half = w_in + (w_out - w_in) * t
    m = (along > 0.1) & (along < 0.88) & (np.abs(across) < half)
    e = np.clip(across / half, -1, 1)                    # -1..1 across the spoke
    bevel = np.where(np.abs(e) > 0.75, (np.abs(e) - 0.75) / 0.25, 0.0) * np.sign(e)
    nx = -bevel * 0.7 * (-uy)
    ny = -bevel * 0.7 * ux
    nz = np.sqrt(np.clip(1 - nx * nx - ny * ny, 0, 1))
    paint(m, shade(np.array([0.11, 0.11, 0.12]), nx, ny, nz, spec=0.25, power=18))

spoke(180, 0.075, 0.055)
spoke(0, 0.075, 0.055)
spoke(270, 0.085, 0.065)

# Hub: metal ring around a matte centre cap (no badge).
ring = (r >= 0.205) & (r < 0.25)
t = (r - 0.2275) / 0.0225
nx, ny = (dx / np.maximum(r, 1e-6)) * t * 0.8, (dy / np.maximum(r, 1e-6)) * t * 0.8
nz = np.sqrt(np.clip(1 - nx * nx - ny * ny, 0, 1))
paint(ring, shade(np.array([0.50, 0.50, 0.52]), nx, ny, nz, spec=0.6, power=40))
cap = r < 0.205
dome = np.clip(r / 0.205, 0, 1)
nx, ny = dx / 0.205 * 0.35, dy / 0.205 * 0.35
nz = np.sqrt(np.clip(1 - nx * nx - ny * ny, 0, 1))
paint(cap, shade(np.array([0.13, 0.13, 0.14]), nx, ny, nz, spec=0.3, power=20))
cap_ring = cap & (np.abs(r - 0.15) < 0.006)                # fine groove
rgb[cap_ring] *= 0.55

# Rim: a round tube (leather), with a grey marker at the top centre.
rc, rw = 0.875, 0.085
rim = np.abs(r - rc) < rw
t = (r - rc) / rw                                         # -1 inner .. 1 outer
radx, rady = dx / np.maximum(r, 1e-6), dy / np.maximum(r, 1e-6)
nx, ny = radx * t, rady * t
nz = np.sqrt(np.clip(1 - t * t, 0, 1))
leather = np.array([0.075, 0.075, 0.08])
col = shade(leather, nx, ny, nz, spec=0.28, power=22)
# subtle stitching grooves either side of the grip
groove = rim & (np.abs(np.abs(t) - 0.62) < 0.035)
col[groove] *= 0.6
marker = rim & (np.abs(ang - 90) < 4.5)
col[marker] = shade(np.array([0.62, 0.62, 0.62]), nx, ny, nz, spec=0.35, power=22)[marker]
paint(rim, col)

img = np.dstack([rgb, alpha])
im = Image.fromarray((img * 255 + 0.5).astype(np.uint8), 'RGBA').resize((OUT, OUT), Image.LANCZOS)
im.save(sys.argv[1])
if len(sys.argv) > 2:
    bg = Image.new('RGBA', im.size, (90, 110, 140, 255))
    bg.alpha_composite(im)
    bg.convert('RGB').save(sys.argv[2])
