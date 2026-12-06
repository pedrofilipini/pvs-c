# SPDX-License-Identifier: AGPL-3.0-or-later
"""Draw the pvsapp icon (app/icon/pvsapp.ico), its grey "offline" variant and the
dashboard favicon.

Run from the project folder:  python app\\icon\\make_icon.py
Needs Pillow (pip install pillow). The .ico files are committed, so this is only
needed to change the design.

Design: a sunrise in flat colours. A white sun rises over a navy ground, with
tapered white rays fanning across a dark-yellow sky; the horizon is in the middle. It is an
original design; keep it clearly different from any vendor's logo or app icon.
The dashboard logo (web/index.html, .logo) is the same picture as inline SVG.
"""
import math
import os

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
S = 1024                      # master canvas; every size is drawn here, then scaled down
SKY = (218, 156, 20)                                   # dark yellow
SUN = (255, 255, 255)                                  # white
RAY = (255, 255, 255)
GROUND = (28, 34, 86)                                  # navy
HORIZON = (255, 255, 255)
RADIUS = 230                  # tile corner radius


def tile_mask():
    m = Image.new("L", (S, S), 0)
    ImageDraw.Draw(m).rounded_rectangle([0, 0, S - 1, S - 1], radius=RADIUS, fill=255)
    return m


def ray(d, cx, cy, deg, r_in, r_out, w_in, w_out, fill):
    """Tapered ray: wide at the sun, narrower and rounded at the tip."""
    a = math.radians(deg)
    ux, uy = math.cos(a), math.sin(a)      # along the ray
    px, py = -uy, ux                        # across it
    x0, y0 = cx + r_in * ux, cy + r_in * uy
    x1, y1 = cx + r_out * ux, cy + r_out * uy
    d.polygon([(x0 + px * w_in / 2, y0 + py * w_in / 2), (x1 + px * w_out / 2, y1 + py * w_out / 2),
               (x1 - px * w_out / 2, y1 - py * w_out / 2), (x0 - px * w_in / 2, y0 - py * w_in / 2)], fill=fill)
    d.ellipse([x1 - w_out / 2, y1 - w_out / 2, x1 + w_out / 2, y1 + w_out / 2], fill=fill)


def draw(size):
    small = size <= 32
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    mask = tile_mask()
    hy = 512 if not small else 560          # horizon: the middle of the tile
    r = 200 if not small else 250           # sun radius

    scene = Image.new("RGBA", (S, S), SKY + (255,))

    # 5 rays fanning over the whole upper half: 39 degrees apart, the outer ones just
    # above the horizon, the middle one straight up
    rays = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(rays)
    for deg in (192, 231, 270, 309, 348):
        if small:
            ray(d, 512, hy, deg, r + 55, r + 165, 110, 80, RAY + (255,))
        else:
            ray(d, 512, hy, deg, r + 50, r + 185, 76, 48, RAY + (255,))
    scene.alpha_composite(rays)

    # the sun
    ImageDraw.Draw(scene).ellipse([512 - r, hy - r, 512 + r, hy + r], fill=SUN + (255,))

    # ground and horizon line, across the whole tile
    d = ImageDraw.Draw(scene)
    d.rectangle([0, hy, S, S], fill=GROUND + (255,))
    d.rectangle([0, hy - (9 if not small else 14), S, hy + (9 if not small else 14)], fill=HORIZON + (255,))

    img.paste(scene, (0, 0), mask)
    return img.resize((size, size), Image.LANCZOS)


def offline(img):
    """Grey version, shown in the tray while the PVS is unreachable."""
    r, g, b, a = img.split()
    grey = Image.merge("RGB", (r, g, b)).convert("L")
    grey = grey.point(lambda v: 70 + v * 0.62)      # lift and flatten: clearly "inactive"
    return Image.merge("RGBA", (grey, grey, grey, a))


if __name__ == "__main__":
    sizes = [16, 24, 32, 48, 64, 128, 256]
    imgs = [draw(s) for s in sizes]
    ico = os.path.join(HERE, "pvsapp.ico")
    imgs[-1].save(ico, format="ICO", sizes=[(s, s) for s in sizes], append_images=imgs[:-1])
    greys = [offline(i) for i in imgs]
    greys[-1].save(os.path.join(HERE, "pvsapp_offline.ico"), format="ICO",
                   sizes=[(s, s) for s in sizes], append_images=greys[:-1])
    greys[-1].save(os.path.join(HERE, "preview_offline.png"))
    # favicon for the dashboard (served from web/)
    imgs[-1].save(os.path.join(HERE, "..", "web", "favicon.ico"), format="ICO",
                  sizes=[(16, 16), (32, 32), (48, 48)], append_images=[imgs[0], imgs[2], imgs[3]])
    imgs[-1].save(os.path.join(HERE, "preview.png"))
    # a strip of every size, for checking the small ones
    strip = Image.new("RGBA", (sum(sizes) + 10 * len(sizes), 256), (255, 255, 255, 255))
    x = 0
    for s, im in zip(sizes, imgs):
        strip.alpha_composite(im, (x, 256 - s))
        x += s + 10
    strip.save(os.path.join(HERE, "preview_sizes.png"))
    print("wrote", ico)
