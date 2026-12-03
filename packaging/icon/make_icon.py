"""Draws the TinkerFab icon. Run from this folder: python3 make_icon.py"""
from PIL import Image, ImageDraw

S = 1024
img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
d = ImageDraw.Draw(img)
d.rounded_rectangle([32, 32, S - 32, S - 32], radius=200, fill=(46, 52, 60), outline=(112, 124, 140), width=24)
top, left, right, mid = (512, 168), (214, 340), (810, 340), (512, 512)
bottom, low_left, low_right = (512, 862), (214, 690), (810, 690)
d.polygon([top, right, mid, left], fill=(110, 182, 255))
d.polygon([left, mid, bottom, low_left], fill=(47, 128, 237))
d.polygon([mid, right, low_right, bottom], fill=(28, 86, 168))
# the hole in the top face
d.ellipse([392, 276, 632, 412], fill=(28, 40, 56))
d.chord([392, 300, 632, 436], 200, 340, fill=(28, 40, 56))
for a, b in [(top, right), (right, low_right), (low_right, bottom), (bottom, low_left),
             (low_left, left), (left, top), (left, mid), (mid, right), (mid, bottom)]:
    d.line([a, b], fill=(232, 240, 250), width=14, joint="curve")
img.resize((256, 256), Image.LANCZOS).save("tinkerfab.png")
img.resize((256, 256), Image.LANCZOS).save("tinkerfab.ico", sizes=[(n, n) for n in (16, 24, 32, 48, 64, 128, 256)])
