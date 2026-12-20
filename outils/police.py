"""Genere src/police.h (DejaVu Sans Mono en niveaux de gris). Inutile pour compiler."""
from PIL import Image, ImageDraw, ImageFont
F = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"
print("/* Genere par outils/police.py : glyphes Latin-1, 32..255 */")
tab = []
for px in (10, 13, 16):
    f = ImageFont.truetype(F, px)
    asc, desc = f.getmetrics(); w = round(f.getlength("M")); h = asc + desc
    data = []
    for c in range(32, 256):
        im = Image.new("L", (w, h)); ImageDraw.Draw(im).text((0, 0), chr(c), 255, font=f)
        data += im.tobytes()
    print(f"static const unsigned char police{px}[] = {{")
    for i in range(0, len(data), 40): print(",".join(map(str, data[i:i+40])) + ",")
    print("};"); tab.append(f"{{{w},{h},police{px}}}")
print("static const struct { int w, h; const unsigned char *px; } polices[] = {" + ",".join(tab) + "};")
