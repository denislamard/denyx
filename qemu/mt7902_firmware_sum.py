#!/usr/bin/env python3
# qemu/mt7902_firmware_sum.py : la somme attendue par make test-mt7902-firmware
#
# Relit les deux fichiers du firmware de la carte MediaTek MT7902 comme le fait le
# noyau (voir kernel/drivers/wifi/mt7902_firmware.c), mais avec un autre programme :
# si les deux trouvent la même somme, les deux ont retrouvé les mêmes régions.
#   usage : mt7902_firmware_sum.py correctif.bin firmware.bin
import struct
import sys

NOT_DOWNLOADED = 1 << 6     # région présente dans le fichier, mais pas à charger


def patch_sum(data):
    """Le correctif : sommaire au début, en gros-boutiste."""
    count = struct.unpack_from(">I", data, 44)[0]
    total = 0
    for i in range(count):
        at, _size, _address, length = struct.unpack_from(">IIII", data, 96 + 64 * i + 4)
        total += sum(data[at:at + length])
    return total


def ram_sum(data):
    """Le firmware : sommaire à la fin, en petit-boutiste."""
    trailer = len(data) - 36
    count = data[trailer + 2]
    total = 0
    at = 0
    for i in range(count):
        region = trailer - 40 * (count - i)
        length = struct.unpack_from("<I", data, region + 20)[0]
        if not data[region + 24] & NOT_DOWNLOADED:
            total += sum(data[at:at + length])
        at += length
    return total


try:
    patch = open(sys.argv[1], "rb").read()
    ram = open(sys.argv[2], "rb").read()
    print(patch_sum(patch) + ram_sum(ram))
except (IndexError, OSError, struct.error):
    print("no-firmware-file")       # le test échouera, avec ce texte dans son nom
