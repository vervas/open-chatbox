#!/usr/bin/env python3
"""make_art.py — draw the demo's faces, album covers and the photo Dad
sends (Pillow).

The outputs are checked in (demo/faces/*.png, demo/music/**/cover.png,
demo/media/boat.png); re-run this only to change them:

    python3 demo/make_art.py

Everything is drawn here from shapes, so the art carries no licence of its
own. Titles use the kiosk's title font (pi/fonts, SIL OFL).
"""
import os
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
FONT = os.path.join(HERE, "..", "pi", "fonts", "MPLUSRounded1c-ExtraBold-latin-greek.ttf")
SS = 4  # supersampling factor


def canvas(w, h, bg=(0, 0, 0, 0)):
    img = Image.new("RGBA", (w * SS, h * SS), bg)
    return img, ImageDraw.Draw(img)


def S(*v):
    return [x * SS for x in v]


def finish(img, w, h, path):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    img.resize((w, h), Image.LANCZOS).save(path, optimize=True)
    print("wrote", os.path.relpath(path, HERE))


# ---- Avatars: a face in an 84 px circle centred on a 128 px canvas,
# ---- the same framing as `make avatar`.

SKIN = (247, 207, 170, 255)
INK = (60, 40, 40, 255)


def face(d, skin=SKIN, glasses=False, cheeks=(255, 150, 150, 255)):
    # head
    d.ellipse(S(34, 34, 94, 98), fill=skin)
    # eyes
    for x in (52, 76):
        d.ellipse(S(x - 4, 60, x + 4, 68), fill=INK)
    if glasses:
        for x in (52, 76):
            d.ellipse(S(x - 9, 55, x + 9, 73), outline=INK, width=2 * SS)
        d.line(S(61, 64, 67, 64), fill=INK, width=2 * SS)
    # cheeks
    for x in (46, 82):
        d.ellipse(S(x - 5, 72, x + 5, 78), fill=cheeks)
    # smile
    d.arc(S(54, 70, 74, 86), 20, 160, fill=INK, width=3 * SS)


def avatar(name, bg, draw_hair_back, draw_hair_front, **kw):
    img, d = canvas(128, 128)
    d.ellipse(S(22, 22, 106, 106), fill=bg)
    # clip everything to the circle: draw on a layer, mask it
    layer, ld = canvas(128, 128)
    draw_hair_back(ld)
    face(ld, **kw)
    draw_hair_front(ld)
    mask, md = canvas(128, 128)
    md.ellipse(S(22, 22, 106, 106), fill=(255, 255, 255, 255))
    img.paste(layer, (0, 0), Image.composite(layer, Image.new("RGBA", layer.size), mask.split()[3]))
    finish(img, 128, 128, os.path.join(HERE, "faces", name + ".png"))


def nothing(d):
    pass


def mom_back(d):
    d.rounded_rectangle(S(28, 30, 100, 112), radius=30 * SS, fill=(120, 70, 40, 255))


def mom_front(d):
    d.pieslice(S(32, 26, 96, 74), 180, 360, fill=(120, 70, 40, 255))


def dad_front(d):
    d.pieslice(S(32, 28, 96, 66), 180, 360, fill=(50, 40, 35, 255))
    d.rectangle(S(34, 44, 40, 60), fill=(50, 40, 35, 255))
    d.rectangle(S(88, 44, 94, 60), fill=(50, 40, 35, 255))


def yiayia_back(d):
    d.ellipse(S(48, 14, 80, 40), fill=(200, 200, 205, 255))  # bun


def yiayia_front(d):
    d.pieslice(S(32, 30, 96, 72), 180, 360, fill=(200, 200, 205, 255))


def mamie_front(d):
    for cx, cy in ((40, 44), (52, 36), (64, 33), (76, 36), (88, 44), (36, 56), (92, 56)):
        d.ellipse(S(cx - 10, cy - 10, cx + 10, cy + 10), fill=(245, 245, 240, 255))


def default_front(d):
    pass


# ---- Album covers (512 px; the indexer makes the thumbnails).

def title(d, text, y, fill, size=64):
    f = ImageFont.truetype(FONT, size * SS)
    w = d.textlength(text, font=f)
    d.text(((512 * SS - w) / 2, y * SS), text, font=f, fill=fill)


def cover_silly(path):
    img, d = canvas(512, 512, (255, 176, 59, 255))
    for (x, y, r, c) in ((80, 90, 60, (255, 99, 132, 255)), (430, 120, 80, (72, 201, 176, 255)),
                         (420, 420, 70, (155, 89, 182, 255)), (70, 430, 50, (52, 152, 219, 255))):
        d.ellipse(S(x - r, y - r, x + r, y + r), fill=c)
    # a monkey face
    brown, light = (140, 90, 55, 255), (235, 200, 160, 255)
    d.ellipse(S(146, 150, 206, 210), fill=brown)
    d.ellipse(S(306, 150, 366, 210), fill=brown)
    d.ellipse(S(176, 130, 336, 290), fill=brown)
    d.ellipse(S(200, 190, 312, 285), fill=light)
    for x in (226, 286):
        d.ellipse(S(x - 10, 185, x + 10, 205), fill=INK)
    d.arc(S(226, 225, 286, 268), 20, 160, fill=INK, width=6 * SS)
    title(d, "Silly Songs", 330, (60, 30, 20, 255), 72)
    finish(img, 512, 512, path)


def cover_sunny(path):
    img, d = canvas(512, 512, (120, 200, 250, 255))
    d.ellipse(S(-80, 300, 340, 700), fill=(110, 190, 90, 255))
    d.ellipse(S(200, 330, 620, 720), fill=(80, 165, 75, 255))
    cx, cy = 256, 170
    import math
    for i in range(12):
        a = i * math.pi / 6
        d.line(S(cx + 95 * math.cos(a), cy + 95 * math.sin(a),
                 cx + 135 * math.cos(a), cy + 135 * math.sin(a)),
               fill=(255, 210, 60, 255), width=12 * SS)
    d.ellipse(S(cx - 80, cy - 80, cx + 80, cy + 80), fill=(255, 220, 70, 255))
    title(d, "Sunny Afternoon", 380, (255, 255, 255, 255), 58)
    finish(img, 512, 512, path)


def cover_sleepy(path):
    img, d = canvas(512, 512, (34, 40, 90, 255))
    import random
    rnd = random.Random(7)
    for _ in range(40):
        x, y, r = rnd.randint(10, 500), rnd.randint(10, 330), rnd.choice((2, 3, 4))
        d.ellipse(S(x - r, y - r, x + r, y + r), fill=(255, 245, 200, 255))
    d.ellipse(S(176, 70, 336, 230), fill=(255, 236, 150, 255))
    d.ellipse(S(220, 50, 380, 210), fill=(34, 40, 90, 255))
    title(d, "Sleepy Time", 330, (255, 236, 150, 255), 72)
    finish(img, 512, 512, path)


def photo_boat(path):
    """A 'photo' for a chat: a sailing boat on the sea, 4:3."""
    import math
    w, h = 1200, 900
    img, d = canvas(w, h, (150, 210, 245, 255))
    for i in range(8):     # sky getting lighter towards the sea
        d.rectangle(S(0, i * 60, w, i * 60 + 60), fill=(150 + 8 * i, 210 + 4 * i, 245, 255))
    d.ellipse(S(880, 90, 1060, 270), fill=(255, 225, 90, 255))
    for cx, cy in ((260, 170), (560, 110)):
        for dx, dy, r in ((0, 0, 55), (60, -20, 65), (125, 0, 55), (60, 20, 50)):
            d.ellipse(S(cx + dx - r, cy + dy - r, cx + dx + r, cy + dy + r),
                      fill=(255, 255, 255, 255))
    d.rectangle(S(0, 520, w, h), fill=(40, 120, 190, 255))
    for row in range(6):
        y = 560 + row * 55
        for x in range(-40, w + 40, 120):
            d.arc(S(x + (row % 2) * 60, y, x + (row % 2) * 60 + 80, y + 30), 200, 340,
                  fill=(120, 190, 235, 255), width=5 * SS)
    d.polygon(S(430, 600, 770, 600, 720, 670, 480, 670), fill=(200, 70, 60, 255))
    d.rectangle(S(593, 300, 607, 600), fill=(90, 60, 40, 255))
    d.polygon(S(612, 310, 612, 580, 760, 580), fill=(255, 255, 255, 255))
    d.polygon(S(588, 340, 588, 580, 470, 580), fill=(255, 240, 200, 255))
    d.polygon(S(600, 300, 600, 250, 650, 270), fill=(255, 200, 60, 255))
    finish(img, w, h, path)


if __name__ == "__main__":
    avatar("mom", (255, 200, 220, 255), mom_back, mom_front)
    avatar("dad", (180, 220, 255, 255), nothing, dad_front)
    avatar("yiayia", (200, 235, 200, 255), yiayia_back, yiayia_front, glasses=True)
    avatar("mamie", (230, 210, 255, 255), nothing, mamie_front, glasses=True)
    avatar("default", (220, 220, 220, 255), nothing, default_front)
    m = os.path.join(HERE, "music", "Kevin MacLeod")
    cover_silly(os.path.join(m, "Silly Songs", "cover.png"))
    cover_sunny(os.path.join(m, "Sunny Afternoon", "cover.png"))
    cover_sleepy(os.path.join(m, "Sleepy Time", "cover.png"))
    photo_boat(os.path.join(HERE, "media", "boat.png"))
