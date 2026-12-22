#!/usr/bin/env python3
"""Cherche la mire de colors.png dans une copie de l'écran de QEMU, pour make test-img.

    find_colors.py écran.ppm

L'écran est au format PPM, celui de la commande « screendump » de QEMU : un en-tête
en texte (P6, largeur, hauteur, 255), puis trois octets par pixel, rouge, vert et bleu.
La mire commence par huit barres de 80 pixels de large et 200 de haut (voir
rootfs/make_pictures.py). On les veut au pixel près, sur 200 lignes de suite : c'est la
preuve que l'image est décodée, envoyée au noyau et dessinée sans être déformée.
"""
import sys

BARS = [(255, 255, 255), (255, 255, 0), (0, 255, 255), (0, 255, 0),
        (255, 0, 255), (255, 0, 0), (0, 0, 255), (0, 0, 0)]
BAR_WIDTH, BAR_HEIGHT = 80, 200

data = open(sys.argv[1], "rb").read()
kind, width, height, most = data.split(None, 4)[:4]
if kind != b"P6" or most != b"255":
    sys.exit("find_colors: not a PPM picture")
width, height = int(width), int(height)
pixels = data[len(data) - 3 * width * height:]

wanted = b"".join(bytes(color) * BAR_WIDTH for color in BARS)
found = {}                              # colonne de la mire : nombre de lignes de suite
for y in range(height):
    row = pixels[3 * width * y:][:3 * width]
    at = row.find(wanted)
    while at >= 0 and at % 3:           # à cheval sur deux pixels : chercher plus loin
        at = row.find(wanted, at + 1)
    found = {at: found.get(at, 0) + 1} if at >= 0 else {}
    if found.get(at) == BAR_HEIGHT:
        print("color bars found at", at // 3, y + 1 - BAR_HEIGHT)
        sys.exit(0)
sys.exit("find_colors: the color bars are not on the screen")
