#!/usr/bin/env python3
"""Tape des touches dans une machine QEMU, pour make test-keyboard.

    type_keys.py moniteur journal touches...

`moniteur` est le socket par lequel QEMU reçoit des ordres, et `journal` le
fichier du port série : on attend que l'invite y apparaisse avant de taper.
Les touches portent le nom de leur position sur un clavier AMÉRICAIN : « q » est
la touche marquée A sur un clavier français.

Un mot qui commence par @ est un ordre pour QEMU, avec / à la place des
espaces : @device_add/usb-kbd,id=k branche un clavier USB.
"""
import socket
import sys
import time

monitor, log, keys = sys.argv[1], sys.argv[2], sys.argv[3:]

for _ in range(300):
    if b"os-fi> " in open(log, "rb").read():
        break
    time.sleep(0.1)
else:
    sys.exit("type_keys: the prompt did not appear")

with socket.socket(socket.AF_UNIX) as s:
    s.connect(monitor)
    for key in keys:
        if key.startswith("@"):
            s.sendall(key[1:].replace("/", " ").encode() + b"\n")
            time.sleep(1.5)             # laisser le noyau le reconnaître
            continue
        s.sendall(f"sendkey {key} 20\n".encode())
        time.sleep(0.05)                # la laisser être relâchée
    s.settimeout(0.5)
    try:                                # lire les réponses avant de partir
        while s.recv(4096):
            pass
    except OSError:
        pass
