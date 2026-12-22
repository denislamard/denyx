#!/usr/bin/env python3
"""Donne aux fichiers d'une partition ext2 leur propriétaire et leurs droits.

    set_rights.py partition dossier rights.conf

mkfs.ext2 a rempli la partition avec le contenu du dossier, qui appartient à celui
qui compile. debugfs (du paquet e2fsprogs, comme mkfs.ext2) corrige ensuite chaque
inode, sans avoir besoin d'être root.

Les droits des fichiers s'écrivent « 644 », ou « 644/755 » : 755 pour ceux qu'on peut
lancer sur ce PC (ils ont un x, comme un programme tout juste compilé), 644 pour les
autres.
"""
import os
import subprocess
import sys

partition, folder, conf = sys.argv[1:]

rules = []
for number, line in enumerate(open(conf), 1):
    words = line.split("#")[0].split()
    if not words:
        continue
    if len(words) != 4:
        sys.exit(f"{conf}, line {number}: expected PATH USER:GROUP FILES DIRECTORIES")
    rules.append((words[0].rstrip("/"), *map(int, words[1].split(":")), words[2], words[3]))

commands = []


def add(path, is_directory):
    for start, uid, gid, files, directories in rules:
        if path == start or path.startswith(start + "/"):
            found = uid, gid, directories if is_directory else files
    rights = found[2]
    if "/" in rights:                   # « 644/755 » : le second s'il a un x sur ce PC
        plain, program = rights.split("/")
        rights = program if os.stat(folder + path).st_mode & 0o111 else plain
    kind = 0o040000 if is_directory else 0o100000
    for field, value in ("uid", found[0]), ("gid", found[1]), ("mode", oct(kind | int(rights, 8))):
        commands.append(f'set_inode_field "{path or "/"}" {field} {value.replace("0o", "0") if field == "mode" else value}')


for place, folders, files in os.walk(folder):
    inside = place[len(folder):]
    add(inside, True)
    for name in files:
        add(inside + "/" + name, False)
if os.path.isdir(folder):
    commands.append('set_inode_field "/lost+found" mode 040700')

result = subprocess.run(["debugfs", "-w", "-f", "-", partition], input="\n".join(commands) + "\n",
                        text=True, capture_output=True)
# debugfs recopie chaque commande, et ne se termine pas en erreur quand l'une échoue
problems = [l for l in (result.stdout + result.stderr).splitlines()
            if l and not l.startswith(("debugfs:", "debugfs "))]
if result.returncode or problems:
    sys.exit("set_rights: " + "\n".join(problems or ["debugfs failed"]))
