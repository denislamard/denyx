#!/bin/bash
# usbkey/write_usb.sh : écrit l'image sur une clé USB (appelé par make usb)
#
#     write_usb.sh image.img /dev/sdX
#
# dd efface tout, sans question ni retour possible. Et les noms changent : la
# clé peut être sda aujourd'hui et sdb demain. D'où ces vérifications, avant
# la moindre écriture.
set -euo pipefail

refuse() { echo "REFUSED: $*" >&2; exit 1; }

img=$1
dev=${2:-}

if [ -z "$dev" ]; then
    echo "Usage: make usb DEV=/dev/sdX"
    echo "USB disks plugged in:"
    lsblk -dpno NAME,TRAN,SIZE,MODEL | awk '$2 == "usb" { print "  " $0; n++ }
                                            END { if (!n) print "  (none)" }'
    exit 1
fi

# /dev/disk/by-id/... est un lien : on suit jusqu'au vrai nom
dev=$(readlink -f -- "$dev")
[ -b "$dev" ] || refuse "$dev is not a disk."

type=$(lsblk -dno TYPE "$dev")
[ "$type" = disk ] || refuse "$dev has type \"$type\": give the whole disk (sdX, not sdX1)."
[ "$(lsblk -dno TRAN "$dev")" = usb ] || refuse "$dev is not a USB disk."
[ "$(lsblk -dno RO "$dev" | tr -d ' ')" = 0 ] || refuse "$dev is write-protected."

size=$(lsblk -bdno SIZE "$dev" | tr -d ' ')
[ "$size" -ge "$(stat -c %s "$img")" ] || refuse "$dev is too small for the image."

# Une clé ordinaire ne contient que des partitions (pas de LVM, de volume
# chiffré ouvert...), montées par le bureau dans /media ou /run/media. Toute
# autre situation (/, /boot, swap...) est suspecte.
types=$(lsblk -no TYPE "$dev")
if grep -qvxE 'disk|part' <<< "$types"; then
    refuse "$dev holds a volume in use (encrypted, LVM or RAID)."
fi
mounts=$(lsblk -no MOUNTPOINTS "$dev" | sed '/^[[:space:]]*$/d')
if [ -n "$mounts" ] && grep -qvE '^(/media/|/run/media/)' <<< "$mounts"; then
    refuse "$dev is used by the system:" $mounts
fi

echo "Disk to overwrite:"
lsblk -o NAME,SIZE,MODEL,FSTYPE,LABEL,MOUNTPOINTS "$dev"
echo
echo "EVERYTHING on $dev will be erased, permanently."
name=$(basename "$dev")
# Retaper le nom oblige à le relire, alors qu'on tape « oui » sans réfléchir
read -r -p "To confirm, type the disk name ($name): " answer || true
[ "$answer" = "$name" ] || { echo "Cancelled, nothing was written."; exit 1; }

# Démonter, sinon Linux pourrait écrire sur la clé en même temps que nous
while IFS= read -r m; do
    [ -z "$m" ] || sudo umount -- "$m"
done <<< "$mounts"

# conv=fsync : attendre que tout soit vraiment sur la clé
sudo dd if="$img" of="$dev" bs=4M conv=fsync status=progress

# Relire la clé (flushbufs : et non la copie gardée en mémoire) et comparer
sudo blockdev --flushbufs "$dev"
sudo cmp -n "$(stat -c %s "$img")" "$img" "$dev" \
    || { echo "FAILED: the USB stick does not contain what was written." >&2; exit 1; }
echo "USB stick ready and verified. You can remove it."
