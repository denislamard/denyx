#!/usr/bin/env python3
"""Copie un dossier dans une image FAT32 vide, fabriquée par mkfs.fat.

    fill_fat32.py partition.img dossier

Monter une image demande d'être root. Ici on écrit les octets nous-mêmes, ce
qui montre aussi comment FAT32 range les fichiers :

  [secteurs réservés][FAT n°1][FAT n°2][clusters de données ...]

- Le disque est découpé en clusters, numérotés à partir de 2.
- La FAT est un tableau : FAT[n] = numéro du cluster qui suit n dans le même
  fichier, ou une marque de fin.
- Un répertoire est un fichier dont le contenu est une suite d'entrées de 32
  octets : nom (8 + 3 caractères), attribut, premier cluster, taille.

Seuls les noms courts 8.3 (BOOTX64.EFI, KERNEL.BIN...) sont acceptés.
"""
import re
import struct
import sys
from pathlib import Path

END = 0x0FFFFFFF                    # « dernier cluster du fichier »
VOLUME, DIRECTORY, ARCHIVE = 0x08, 0x10, 0x20     # attributs d'une entrée
DATE = (2026 - 1980) << 9 | 1 << 5 | 1      # date fixe : image reproductible


def dir_entry(name11, attribute, cluster, size):
    return struct.pack("<11sBBBHHHHHHHI", name11, attribute, 0, 0, 0, DATE, DATE,
                       cluster >> 16, 0, DATE, cluster & 0xFFFF, size)


def short_name(name):
    if not re.fullmatch(r"[A-Z0-9_-]{1,8}(\.[A-Z0-9_-]{1,3})?", name.upper()):
        sys.exit(f"not an 8.3 name: {name}")
    base, _, ext = name.upper().partition(".")
    return (base.ljust(8) + ext.ljust(3)).encode("ascii")


class Fat32:
    def __init__(self, image):
        self.f = image
        boot = image.read(512)      # secteur de boot : la géométrie
        self.sector_size, per_cluster, reserved, self.fat_count = struct.unpack_from("<HBHB", boot, 11)
        sectors = struct.unpack_from("<I", boot, 32)[0]
        fat_sectors = struct.unpack_from("<I", boot, 36)[0]
        self.root = struct.unpack_from("<I", boot, 44)[0]
        self.volume_label = boot[71:82]
        self.fsinfo = struct.unpack_from("<H", boot, 48)[0] * self.sector_size
        if boot[82:90] != b"FAT32   ":
            sys.exit("not a FAT32 partition")
        self.cluster = per_cluster * self.sector_size
        self.fat_start = reserved * self.sector_size
        self.fat_bytes = fat_sectors * self.sector_size
        start = reserved + self.fat_count * fat_sectors
        self.data_start = start * self.sector_size
        self.cluster_count = (sectors - start) // per_cluster
        image.seek(self.fat_start)
        self.fat = list(struct.unpack(f"<{self.fat_bytes // 4}I", image.read(self.fat_bytes)))
        if any(self.fat[3:self.cluster_count + 2]):
            sys.exit("the partition is not empty")
        self.next_free = 3          # 0 et 1 réservés, 2 = la racine

    def write(self, data, first=None):
        """Écrit data dans des clusters libres et renvoie le premier."""
        count = max(1, -(-len(data) // self.cluster))
        chain = [first] if first else []
        while len(chain) < count:
            if self.next_free >= self.cluster_count + 2:
                sys.exit("partition is full")
            chain.append(self.next_free)
            self.next_free += 1
        for i, n in enumerate(chain):
            self.fat[n] = chain[i + 1] if i + 1 < count else END
            self.f.seek(self.data_start + (n - 2) * self.cluster)
            self.f.write(data[i * self.cluster:(i + 1) * self.cluster].ljust(self.cluster, b"\0"))
        return chain[0]

    def add(self, folder, parent=None):
        """Copie folder et renvoie son cluster. parent=None : la racine."""
        if parent is None:
            here = self.root
            # Le nom du disque est lui aussi une entrée de la racine
            entries = [dir_entry(self.volume_label, VOLUME, 0, 0)]
        else:
            # Réserve tout de suite un cluster, que « . » désigne
            here = self.write(b"")
            # « .. » vaut 0 quand le parent est la racine
            up = 0 if parent == self.root else parent
            entries = [dir_entry(b".".ljust(11), DIRECTORY, here, 0),
                       dir_entry(b"..".ljust(11), DIRECTORY, up, 0)]
        for p in sorted(folder.iterdir()):
            if p.is_dir():
                entries.append(dir_entry(short_name(p.name), DIRECTORY, self.add(p, here), 0))
            else:
                content = p.read_bytes()
                start = self.write(content) if content else 0
                entries.append(dir_entry(short_name(p.name), ARCHIVE, start, len(content)))
        # L'entrée nulle à la fin marque la fin du répertoire
        self.write(b"".join(entries) + bytes(32), here)
        return here

    def finish(self):
        table = struct.pack(f"<{len(self.fat)}I", *self.fat)
        for i in range(self.fat_count):     # les deux copies de la FAT
            self.f.seek(self.fat_start + i * self.fat_bytes)
            self.f.write(table)
        # FSInfo : nombre de clusters libres, et où commencer à chercher
        self.f.seek(self.fsinfo + 488)
        self.f.write(struct.pack("<II", self.cluster_count + 2 - self.next_free, self.next_free))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    with open(sys.argv[1], "r+b") as image:
        fs = Fat32(image)
        fs.add(Path(sys.argv[2]))
        fs.finish()
