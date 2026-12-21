#!/usr/bin/env python3
# qemu/net_server.py : le serveur que voit denyx pendant make test-network
#
# QEMU lance ce programme à chaque connexion vers 10.0.2.100:80 (option guestfwd) : la
# connexion est son entrée et sa sortie. Deux demandes :
#   GET /size/N HTTP/1.0    une page HTTP de N octets : l'octet n° i vaut i % 251
#   ECHO                    renvoie tout ce qui arrive, jusqu'à la fin
import sys

def main():
    data_in, data_out = sys.stdin.buffer, sys.stdout.buffer
    line = data_in.readline()
    if line.startswith(b"ECHO"):
        while True:
            chunk = data_in.read1(65536)
            if not chunk:
                break
            data_out.write(chunk)
            data_out.flush()
        return
    while data_in.readline() not in (b"\r\n", b"\n", b""):     # le reste de l'en-tête
        pass
    words = line.split()
    if len(words) >= 2 and words[1].startswith(b"/size/") and words[1][6:].isdigit():
        size = int(words[1][6:])
        body = bytes(i % 251 for i in range(size))
        data_out.write(b"HTTP/1.0 200 OK\r\nContent-Length: %d\r\n\r\n" % size + body)
    else:
        data_out.write(b"HTTP/1.0 404 Not Found\r\n\r\n")
    data_out.flush()

main()
