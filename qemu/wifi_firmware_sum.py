#!/usr/bin/env python3
# qemu/wifi_firmware_sum.py : la somme attendue par make test-wifi-firmware
#
# Relit le fichier du microcode comme le fait le noyau (voir
# kernel/drivers/wifi/iwlwifi_firmware.c), mais avec un autre programme : si les
# deux trouvent la même somme, les deux ont retrouvé les mêmes morceaux.
#   usage : wifi_firmware_sum.py fichier.ucode
import struct
import sys

HEADER_SIZE = 88
TLV_SECTION = 19            # un morceau de microcode : adresse (4 octets), contenu
TLV_LOADER = 52             # le chargeur d'image
SEPARATORS = (0xFFFFCCCC, 0xAAAABBBB)

try:
    data = open(sys.argv[1], "rb").read()
except (IndexError, OSError):
    print("no-firmware-file")       # le test échouera, avec ce texte dans son nom
    sys.exit(0)

total = 0
at = HEADER_SIZE
while at + 8 <= len(data):
    kind, length = struct.unpack_from("<II", data, at)
    content = data[at + 8:at + 8 + length]
    if kind == TLV_LOADER:
        total += sum(content)
    elif kind == TLV_SECTION and struct.unpack_from("<I", content)[0] not in SEPARATORS:
        total += sum(content[4:])
    at += 8 + (length + 3) // 4 * 4
print(total)
