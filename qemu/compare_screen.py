#!/usr/bin/env python3
"""Compare une capture faite par denyx avec l'écran de QEMU, pour make test-screenshot.

    compare_screen.py capture.png ecran.ppm

La commande screenshot de denyx ne relit pas l'écran : le noyau redessine en mémoire ce
que la console contient. QEMU, lui, sait donner une copie de ce que l'écran montre
vraiment (« screendump »). Les deux images doivent être les mêmes, au pixel près.
Le PNG est lu par Pillow, qui vérifie aussi ses sommes de contrôle : c'est en même temps
l'essai de notre façon d'écrire ce format (user/bin/screenshot/png.c).
"""
import sys

from PIL import Image

capture = Image.open(sys.argv[1]).convert("RGB")
screen = Image.open(sys.argv[2]).convert("RGB")
if capture.size != screen.size:
    sys.exit(f"compare_screen: the capture is {capture.size}, the screen is {screen.size}")

ours, theirs = capture.tobytes(), screen.tobytes()
if ours != theirs:
    width = capture.width
    wrong = [i // 3 for i in range(0, len(ours), 3) if ours[i:i + 3] != theirs[i:i + 3]]
    x, y = wrong[0] % width, wrong[0] // width
    sys.exit(f"compare_screen: {len(wrong)} pixels differ, the first at x={x} y={y}: "
             f"capture {ours[wrong[0] * 3:wrong[0] * 3 + 3].hex()}, "
             f"screen {theirs[wrong[0] * 3:wrong[0] * 3 + 3].hex()}")

# Une image d'une seule couleur ne prouverait rien
colors = len(capture.getcolors(1 << 24))
if colors < 16:
    sys.exit(f"compare_screen: only {colors} colors, the screen was almost empty")
print(f"same {capture.width}x{capture.height} pixels, {colors} colors")
