"""Draws the application icon (resources/icons). Needs Pillow."""
import pathlib
from PIL import Image, ImageDraw

out = pathlib.Path(__file__).resolve().parent.parent / "resources" / "icons"
out.mkdir(parents=True, exist_ok=True)

def draw(size):
    s = 1024
    im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    d.rounded_rectangle((40, 40, 984, 984), 220, fill="#0B727A")
    # a list of results, the second one found
    for i, (w, c) in enumerate(((470, "#8CCFD3"), (600, "#FFFFFF"), (380, "#8CCFD3"))):
        y = 250 + i * 170
        d.rounded_rectangle((190, y, 190 + w, y + 78), 39, fill=c)
    # lens
    d.ellipse((470, 420, 800, 750), fill="#0B727A", outline="#FFD45E", width=64)
    d.line((752, 702, 858, 808), fill="#FFD45E", width=84)
    d.ellipse((816, 766, 900, 850), fill="#FFD45E")
    d.rounded_rectangle((546, 556, 724, 614), 29, fill="#FFFFFF")
    return im.resize((size, size), Image.LANCZOS)

draw(256).save(out / "all2it.png")
draw(256).save(out / "all2it.ico", sizes=[(n, n) for n in (16, 20, 24, 32, 40, 48, 64, 128, 256)])

# Arrows for combo boxes and number fields, one per theme. Drawn large; the style sheet scales them.
for theme, colour in (("light", "#55636B"), ("dark", "#A3B0B6")):
    for name, pts in (("down", ((8, 14), (20, 26), (32, 14))), ("up", ((8, 26), (20, 14), (32, 26)))):
        im = Image.new("RGBA", (160, 160), (0, 0, 0, 0))
        ImageDraw.Draw(im).line([(x * 4, y * 4) for x, y in pts], fill=colour, width=15, joint="curve")
        im.resize((40, 40), Image.LANCZOS).save(out / f"{name}-{theme}.png")
