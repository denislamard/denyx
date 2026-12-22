#!/usr/bin/env python3
"""Tape des touches dans une machine QEMU, pour make test-keyboard.

    type_keys.py moniteur journal attente touches...

`moniteur` est le socket par lequel QEMU reçoit des ordres, et `journal` le
fichier du port série : on attend que le texte `attente` y apparaisse avant de
taper.
Les touches portent le nom de leur position sur un clavier AMÉRICAIN : « q » est
la touche marquée A sur un clavier français.

Un mot qui commence par @ est un ordre pour QEMU, avec / à la place des
espaces : @device_add/usb-kbd,id=k branche un clavier USB.
Un + attend une seconde, le temps qu'un programme démarre.
« screen:fichier » enregistre ce que montre l'écran dans ce fichier, au format PPM.
"""
import socket
import sys
import time

monitor, log, awaited, keys = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4:]

for _ in range(600):
    if awaited.encode() in open(log, "rb").read():
        break
    time.sleep(0.1)
else:
    sys.exit("type_keys: \"" + awaited + "\" did not appear")

with socket.socket(socket.AF_UNIX) as s:
    s.connect(monitor)
    for key in keys:
        if key.startswith("@"):
            s.sendall(key[1:].replace("/", " ").encode() + b"\n")
            time.sleep(1.5)             # laisser le noyau le reconnaître
            continue
        if key == "+":
            time.sleep(1)
            continue
        if key.startswith("screen:"):
            s.sendall(b"screendump " + key[7:].encode() + b"\n")
            time.sleep(1.5)             # laisser QEMU écrire le fichier
            continue
        s.sendall(f"sendkey {key} 20\n".encode())
        time.sleep(0.05)                # la laisser être relâchée
    s.settimeout(0.5)
    try:                                # lire les réponses avant de partir
        while s.recv(4096):
            pass
    except OSError:
        pass
