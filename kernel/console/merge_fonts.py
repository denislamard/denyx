#!/usr/bin/env python3
"""Réunit les polices Terminus 8x16 d'Ubuntu en deux fichiers, normal et gras.

    python3 merge_fonts.py      (dans kernel/console, le résultat est déjà là)

Sur la console de Linux, une police n'a que 256 ou 512 dessins : Ubuntu a donc un
fichier par groupe de langues. Notre console n'a pas cette limite. Les fichiers sont
au format PSF2 : un en-tête de 32 octets, les dessins de 16 octets, puis pour chacun
les caractères qu'il représente, en UTF-8, et un octet 0xFF.
Le dessin n° 0 remplace les caractères absents : un « ? » en négatif.
"""
import gzip
import struct

SETS = ["Lat15", "Uni2", "Uni3", "FullGreek", "Vietnamese", "Hebrew", "FullCyrAsia"]
HEIGHT = 16


def load(name):
    """Le dessin de chaque caractère d'une police au format PSF1"""
    data = gzip.open("/usr/share/consolefonts/" + name + ".psf.gz").read()
    assert data[:2] == b"\x36\x04" and data[3] == HEIGHT
    count = 512 if data[2] & 1 else 256
    at, found, glyph = 4 + count * HEIGHT, {}, 0
    while glyph < count:
        code = data[at] | data[at + 1] << 8
        at += 2
        if code == 0xFFFF:
            glyph += 1
        elif code != 0xFFFE:
            found[code] = data[4 + glyph * HEIGHT:][:HEIGHT]
    return found


def merge(suffix):
    drawings = {}
    for name in SETS:
        for code, drawing in load(name + suffix).items():
            drawings.setdefault(code, drawing)
    return drawings


normal, bold = merge("-Terminus16"), merge("-TerminusBold16")
assert normal.keys() == bold.keys()

# Deux caractères au même dessin, en normal et en gras, n'en prennent qu'un
missing = [bytes(0xFF ^ b for b in font[ord("?")]) for font in (normal, bold)]
glyphs = {tuple(missing): [0xFFFD]}
for code in sorted(normal):
    if code != 0xFFFD:
        glyphs.setdefault((normal[code], bold[code]), []).append(code)

table = b"".join("".join(map(chr, codes)).encode() + b"\xff" for codes in glyphs.values())
for which, path in enumerate(["terminus16.psf", "terminus16-bold.psf"]):
    with open(path, "wb") as out:
        out.write(struct.pack("<8I", 0x864AB572, 0, 32, 1, len(glyphs), HEIGHT, HEIGHT, 8))
        for drawing in glyphs:
            out.write(drawing[which])
        out.write(table)
print(len(normal), "characters,", len(glyphs), "drawings")
