#!/usr/bin/env python3
"""Fabrique les images de /usr/share/pictures, pour essayer la commande img.

    python3 make_pictures.py      (dans rootfs, le résultat est déjà là)

Il faut le module Pillow (paquet python3-pil). Ce fichier n'est pas dans un dossier :
il ne va donc pas sur la partition.

  colors.png   une mire de 640×400, qui tient sur tous les écrans. make test-img
               retrouve ses huit barres de couleur dans l'écran de QEMU (voir
               qemu/find_colors.py) : ne pas les changer sans changer le test.
  julia.jpg    un ensemble de Julia de 2400×1500, plus grand que la plupart des
               écrans : img doit le réduire.
"""
import colorsys
import math
from multiprocessing import Pool

from PIL import Image, ImageDraw

FOLDER = "usr/share/pictures/"
# Blanc, jaune, cyan, vert, magenta, rouge, bleu, noir : les barres d'une mire de télévision
BARS = [(255, 255, 255), (255, 255, 0), (0, 255, 255), (0, 255, 0),
        (255, 0, 255), (255, 0, 0), (0, 0, 255), (0, 0, 0)]


def colors():
    width, height = 640, 400
    picture = Image.new("RGB", (width, height))
    draw = ImageDraw.Draw(picture)
    for i, color in enumerate(BARS):
        draw.rectangle([i * 80, 0, i * 80 + 79, 199], fill=color)
    for x in range(width):
        # Un dégradé de gris, puis toutes les teintes
        gray = x * 255 // (width - 1)
        draw.line([x, 200, x, 259], fill=(gray, gray, gray))
        r, g, b = colorsys.hsv_to_rgb(x / width, 1, 1)
        draw.line([x, 260, x, 319], fill=(int(r * 255), int(g * 255), int(b * 255)))
        # Des traits d'un pixel, puis de deux, de quatre et de huit : nets si l'image
        # est montrée pixel pour pixel
        thickness = 1 << (x * 4 // width)
        stripe = 255 * (x // thickness % 2)
        draw.line([x, 320, x, 399], fill=(stripe, stripe, stripe))
    picture.save(FOLDER + "colors.png", optimize=True)


JULIA_SIZE = (2400, 1500)
JULIA_C = complex(-0.8, 0.156)
JULIA_STEPS = 300


def julia_row(y):
    width, height = JULIA_SIZE
    row = bytearray()
    for x in range(width):
        z = complex((x - width / 2) * 3.2 / width, (y - height / 2) * 3.2 / width)
        n = 0
        while n < JULIA_STEPS and abs(z) < 16:
            z = z * z + JULIA_C
            n += 1
        if n == JULIA_STEPS:
            row += bytes((0, 0, 0))
            continue
        # Entre deux nombres de pas, pour un dégradé sans marches
        smooth = n + 1 - math.log2(math.log(abs(z)))
        r, g, b = colorsys.hsv_to_rgb(0.55 + smooth / 90, 0.75, min(1, smooth / 25))
        row += bytes((int(r * 255), int(g * 255), int(b * 255)))
    return bytes(row)


def julia():
    with Pool() as pool:
        rows = pool.map(julia_row, range(JULIA_SIZE[1]), chunksize=8)
    Image.frombytes("RGB", JULIA_SIZE, b"".join(rows)).save(FOLDER + "julia.jpg", quality=88)


if __name__ == "__main__":
    colors()
    julia()
