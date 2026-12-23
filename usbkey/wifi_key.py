#!/usr/bin/env python3
"""Retient le réseau Wi-Fi de la maison pour les prochaines clés USB (make wifi-key).

    wifi_key.py local/etc/wifi.conf

Demande le nom du réseau et son mot de passe, et écrit le fichier que denyx range
lui-même dans /etc/wifi.conf après un « sudo wifi connect » réussi : le nom, et la
clé de 256 bits tirée du mot de passe. Le mot de passe lui-même n'est écrit nulle
part. make usb copie ensuite ce fichier sur chaque clé (usbkey/add_local.py), et
denyx se connecte tout seul au démarrage (wifi auto).

Le calcul est celui de WPA2, le même que dans user/lib/wpa/wpa.c : PBKDF2 avec
HMAC-SHA1, le nom du réseau comme sel, 4096 tours, 32 octets.

Le mot de passe s'affiche pendant la saisie, comme dans denyx : sur un mot de passe
de box, long et sans mot connu, on veut voir ce qu'on tape. Ici, rien ne permet de
vérifier qu'il est juste : une faute donnerait une clé fausse, et denyx dirait
« wrong password? » en essayant de se connecter.
"""
import hashlib
import os
import sys


def key(password, name):
    return hashlib.pbkdf2_hmac("sha1", password.encode(), name.encode(), 4096, 32).hex()


# Les exemples de la norme (IEEE 802.11, annexe J.4), les mêmes que make test-wpa
assert key("password", "IEEE").startswith("f42c6fc52df0ebef")
assert key("ThisIsAPassword", "ThisIsASSID").startswith("0dc0d6eb90555ed6")

path = sys.argv[1]
name = input("Wi-Fi network name: ").strip()
if not 1 <= len(name.encode()) <= 32:
    sys.exit("a network name has 1 to 32 bytes")
password = input(f"password of {name}: ")
if not 8 <= len(password) <= 63:
    sys.exit("a WPA2 password has 8 to 63 characters")

os.makedirs(os.path.dirname(path), exist_ok=True)
# Pour nous seul dès sa création : cette clé ouvre le réseau
with os.fdopen(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w") as out:
    out.write(f"# written by make wifi-key; copied to the USB stick by make usb\n"
              f"ssid={name}\npsk={key(password, name)}\n")
os.chmod(path, 0o600)
print(f"{name} is kept in {path}: make usb will copy it to every USB stick.")
