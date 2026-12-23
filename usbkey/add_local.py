#!/usr/bin/env python3
"""Fabrique l'image écrite sur la clé USB : l'image ordinaire, plus les fichiers privés
de ce PC.

    add_local.py denyx.img denyx-usb.img local

Le dossier local/, à la racine du projet, a la forme de la racine de denyx :
local/etc/wifi.conf devient /etc/wifi.conf sur la clé. Il n'est pas dans le dépôt
(voir .gitignore) : c'est là qu'on range ce qui ne regarde que soi, comme la clé de
son réseau Wi-Fi (make wifi-key), pour ne pas avoir à le redonner chaque fois que la
clé USB est refaite.

Seule l'image de make usb reçoit ces fichiers. Celle de make image, qui sert aussi
aux tests, reste sans eux : on peut la publier.

Sur la clé, tout ce qui vient de local/ appartient à root et n'est lisible que par
lui. Comme pour le reste de l'image (set_rights.py), debugfs écrit dans la partition
sans avoir besoin d'être root.
"""
import os
import shutil
import subprocess
import sys

image, usb_image, local = sys.argv[1:]

# Où est la partition système dans l'image, et sa taille : voir usbkey/makefile
MB = 1024 * 1024
ROOT_AT, ROOT_SIZE = 65 * MB, 64 * MB


def debugfs(partition, commands, write=False):
    """Passe ces commandes à debugfs. Renvoie ce qu'il répond, sans les commandes."""
    result = subprocess.run(["debugfs"] + (["-w"] if write else []) + ["-f", "-", partition],
                            input="\n".join(commands) + "\n", text=True, capture_output=True)
    if result.returncode:
        sys.exit("add_local: debugfs failed")
    return [l for l in (result.stdout + result.stderr).splitlines()
            if l and not l.startswith(("debugfs:", "debugfs "))]


def exists(partition, path):
    return not any("not found" in l for l in debugfs(partition, [f'stat "{path}"']))


files = []
for place, folders, names in os.walk(local):
    folders.sort()
    for name in sorted(names):
        files.append(os.path.join(place, name)[len(local):])

# L'image de la clé peut contenir des secrets : pour nous seul, dès sa création
if os.path.exists(usb_image):
    os.remove(usb_image)
os.close(os.open(usb_image, os.O_WRONLY | os.O_CREAT, 0o600))
shutil.copyfile(image, usb_image)
if not files:
    sys.exit(0)

partition = usb_image + ".root.tmp"
try:
    os.close(os.open(partition, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600))
    with open(usb_image, "rb") as source, open(partition, "wb") as out:
        source.seek(ROOT_AT)
        out.write(source.read(ROOT_SIZE))

    commands = []
    made = set()
    for path in files:
        if any(c in path for c in '"\n'):
            sys.exit(f"add_local: cannot copy a file with such a name: {path!r}")
        # Les dossiers qui manquent, du plus haut au plus profond
        parts = path.strip("/").split("/")
        for depth in range(1, len(parts)):
            folder = "/" + "/".join(parts[:depth])
            if folder not in made and not exists(partition, folder):
                commands += [f'mkdir "{folder}"', f'set_inode_field "{folder}" mode 040700',
                             f'set_inode_field "{folder}" uid 0',
                             f'set_inode_field "{folder}" gid 0']
            made.add(folder)
        if exists(partition, path):         # le nôtre remplace celui du projet
            commands.append(f'rm "{path}"')
        commands += [f'write "{local + path}" "{path}"',
                     f'set_inode_field "{path}" mode 0100600',
                     f'set_inode_field "{path}" uid 0', f'set_inode_field "{path}" gid 0']
        print(f"  LOCAL {path} (from {local}/, on the USB stick only)")
    problems = debugfs(partition, commands, write=True)
    # « Allocated inode: 12 » : ce que write répond quand tout va bien
    problems = [l for l in problems if not l.startswith("Allocated inode")]
    if problems:
        sys.exit("add_local: " + "\n".join(problems))

    with open(partition, "rb") as source, open(usb_image, "r+b") as out:
        out.seek(ROOT_AT)
        out.write(source.read())
finally:
    if os.path.exists(partition):
        os.remove(partition)
