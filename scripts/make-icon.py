"""Dibuja resources/lightcut.ico. Requiere Pillow. Solo hace falta si cambia el diseño."""
import os
from PIL import Image, ImageDraw


def draw(n):
    k = 8
    s = n * k
    im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    u = s / 32
    d.rounded_rectangle([u, u, s - u, s - u], 7 * u, fill=(201, 72, 16, 255))
    # Un tramo marcado entre dos manijas, partido por un corte en diagonal.
    d.rectangle([7 * u, 12.5 * u, 25 * u, 19.5 * u], fill=(255, 226, 209, 255))
    d.polygon([(17.6 * u, 9 * u), (20.6 * u, 9 * u), (14.4 * u, 23 * u), (11.4 * u, 23 * u)], fill=(201, 72, 16, 255))
    for x in (5, 23.4):
        d.rounded_rectangle([x * u, 8 * u, (x + 3.6) * u, 24 * u], 1.6 * u, fill=(255, 255, 255, 255))
    return im.resize((n, n), Image.LANCZOS)


out = os.path.join(os.path.dirname(__file__), "..", "resources", "lightcut.ico")
sizes = [256, 64, 48, 40, 32, 24, 20, 16]
ims = [draw(n) for n in sizes]
ims[0].save(out, format="ICO", sizes=[(n, n) for n in sizes], append_images=ims[1:])
print(os.path.getsize(out))
