# Renders AppIcon-1024.png: the fermata sign in brass on the dark ink body (macOS icon grid).
# Run with Python 3 and Pillow: python3 make_app_icon.py
import math
import os
from PIL import Image, ImageDraw, ImageFilter

S = 4                      # supersampling
N = 1024 * S

def lerp(a, b, t): return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(len(a)))

def vertical_gradient(size, top, bottom):
    w, h = size
    g = Image.new("RGBA", (1, h))
    for y in range(h):
        g.putpixel((0, y), lerp(top, bottom, y / (h - 1)))
    return g.resize((w, h))

canvas = Image.new("RGBA", (N, N), (0, 0, 0, 0))

# macOS icon grid: 824 px body centred in 1024, continuous-corner radius ~ 185
x0, y0, x1, y1 = 100 * S, 100 * S, 924 * S, 924 * S
radius = 185 * S

# Soft drop shadow
shadow = Image.new("RGBA", (N, N), (0, 0, 0, 0))
ImageDraw.Draw(shadow).rounded_rectangle((x0, y0 + 12 * S, x1, y1 + 12 * S), radius, fill=(0, 0, 0, 120))
shadow = shadow.filter(ImageFilter.GaussianBlur(18 * S))
canvas.alpha_composite(shadow)

# Body: dark ink with a gentle vertical gradient
mask = Image.new("L", (N, N), 0)
ImageDraw.Draw(mask).rounded_rectangle((x0, y0, x1, y1), radius, fill=255)
body = vertical_gradient((N, N), (30, 32, 38, 255), (12, 13, 16, 255))
canvas.paste(body, (0, 0), mask)

# Hairline rim, brighter at the top
rim = Image.new("RGBA", (N, N), (0, 0, 0, 0))
ImageDraw.Draw(rim).rounded_rectangle((x0, y0, x1, y1), radius, outline=(255, 255, 255, 34), width=3 * S)
fade = vertical_gradient((N, N), (255, 255, 255, 255), (255, 255, 255, 40)).getchannel("R")
rim.putalpha(Image.composite(rim.getchannel("A"), Image.new("L", (N, N), 0), fade).point(lambda a: a))
canvas.alpha_composite(rim)

# The fermata: a crescent arc, thick at the crown and tapering to fine points, over a dot.
cx, base = 512 * S, 600 * S
outer_rx, outer_ry = 250 * S, 222 * S
inner_rx, inner_ry = 236 * S, 168 * S
steps = 720
pts = []
for i in range(steps + 1):
    a = math.pi * i / steps
    pts.append((cx - outer_rx * math.cos(a), base - outer_ry * math.sin(a)))
for i in range(steps, -1, -1):
    a = math.pi * i / steps
    pts.append((cx - inner_rx * math.cos(a), base - inner_ry * math.sin(a)))

glyph_mask = Image.new("L", (N, N), 0)
d = ImageDraw.Draw(glyph_mask)
d.polygon(pts, fill=255)
# round the two tips slightly
tip = 7 * S
for sx in (-1, 1):
    tx = cx + sx * (outer_rx + inner_rx) / 2
    d.ellipse((tx - tip, base - tip, tx + tip, base + tip), fill=255)
dot_r = 40 * S
dot_cy = base - 52 * S
d.ellipse((cx - dot_r, dot_cy - dot_r, cx + dot_r, dot_cy + dot_r), fill=255)

brass = vertical_gradient((N, N), (236, 210, 156, 255), (190, 150, 88, 255))

# a faint warm glow under the glyph
glow = Image.new("RGBA", (N, N), (212, 180, 122, 0))
glow.putalpha(glyph_mask.filter(ImageFilter.GaussianBlur(30 * S)).point(lambda a: int(a * 0.22)))
glow_clip = Image.new("RGBA", (N, N), (0, 0, 0, 0))
glow_clip.paste(glow, (0, 0), mask)
canvas.alpha_composite(glow_clip)

canvas.paste(brass, (0, 0), glyph_mask)

out = canvas.resize((1024, 1024), Image.LANCZOS)
out.save(os.path.join(os.path.dirname(os.path.abspath(__file__)), "AppIcon-1024.png"), optimize=True)

print("written")
