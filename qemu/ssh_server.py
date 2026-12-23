#!/usr/bin/env python3
# qemu/ssh_server.py : le serveur SSH que voit denyx pendant make test-ssh
#
# QEMU lance ce programme à chaque connexion vers 10.0.2.100 (option guestfwd) : la
# connexion est son entrée et sa sortie. Il n'écoute donc sur aucun port de ce PC.
# Avec --listen PORT, il attend au contraire sur 127.0.0.1 : c'est ainsi qu'on vérifie
# avec le vrai client OpenSSH qu'il parle bien SSH, et pas un dialecte que seul notre
# client comprendrait.
#
# Ce n'est pas un vrai serveur : aucun compte de ce PC, aucune commande lancée. Un seul
# utilisateur, « test », dont le mot de passe est écrit plus bas et dans sshtest.c, et
# un faux shell qui ne connaît que ces commandes :
#   echo MOTS      les réécrit                  exit N       finit avec le code N
#   cat            renvoie ce qu'il reçoit      count N      N octets : le n° i vaut i % 251
#   sum            compte ce qu'il reçoit et en fait la somme
#   err MOTS       les écrit sur la sortie d'erreur, code 3
#   tty            le terminal demandé et sa taille
#   rekey          change les clés de la connexion, à l'initiative du serveur
#   kill           finit comme un programme tué par un signal
#   keys           montre en hexadécimal chaque touche reçue, jusqu'à « q »
#   draw           dessine un écran comme le ferait vim, pour éprouver la console
#
# Les calculs viennent de la bibliothèque Python « cryptography », qui n'a rien de
# commun avec BearSSL : deux façons de calculer qui tombent d'accord.
#
# Les clés du serveur sont fabriquées à la première connexion et rangées dans --state
# (build/qemu) : aucune n'est dans le dépôt.
import argparse
import hashlib
import hmac
import os
import socket
import struct
import sys

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, ed25519, padding, rsa, utils, x25519
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from cryptography.hazmat.primitives.poly1305 import Poly1305

USER = "test"
PASSWORD = "not-a-secret"           # celui d'un faux serveur, qui n'ouvre sur rien
VERSION = b"SSH-2.0-denyxtest_1"

KEX = ["curve25519-sha256", "curve25519-sha256@libssh.org", "ecdh-sha2-nistp256"]
HOST_KEYS = {"ed25519": ["ssh-ed25519"], "ecdsa": ["ecdsa-sha2-nistp256"],
             "ecdsa384": ["ecdsa-sha2-nistp384"], "ecdsa521": ["ecdsa-sha2-nistp521"],
             "rsa": ["rsa-sha2-512", "rsa-sha2-256"]}
CIPHERS = ["chacha20-poly1305@openssh.com", "aes256-ctr", "aes192-ctr", "aes128-ctr"]
MACS = ["hmac-sha2-256-etm@openssh.com", "hmac-sha2-512-etm@openssh.com",
        "hmac-sha2-256", "hmac-sha2-512"]


def string(data):
    return struct.pack(">I", len(data)) + data


def text(words):
    return string(words.encode())


def big_number(data):                   # « mpint », à partir d'octets poids fort d'abord
    data = data.lstrip(b"\0")
    if data and data[0] & 0x80:
        data = b"\0" + data
    return string(data)


class Reader:
    def __init__(self, data):
        self.data, self.position = data, 0

    def take(self, count):
        if self.position + count > len(self.data):
            raise ValueError("message too short")
        self.position += count
        return self.data[self.position - count:self.position]

    def byte(self):
        return self.take(1)[0]

    def number(self):
        return struct.unpack(">I", self.take(4))[0]

    def string(self):
        return self.take(self.number())

    def names(self):
        return self.string().decode().split(",")


# ── Les chiffrements ──
class Chacha:
    """chacha20-poly1305@openssh.com : deux clés, une pour les longueurs, une pour le reste."""
    seal_size = 16

    def __init__(self, key, iv, mac_key, mac):
        self.data_key, self.length_key = key[:32], key[32:]

    @staticmethod
    def stream(key, sequence, counter, data):
        nonce = struct.pack("<Q", counter) + struct.pack(">Q", sequence)
        return Cipher(algorithms.ChaCha20(key, nonce), None).encryptor().update(data)

    def seal(self, sequence, length, body):
        length = self.stream(self.length_key, sequence, 0, length)
        body = self.stream(self.data_key, sequence, 1, body)
        seal_key = self.stream(self.data_key, sequence, 0, bytes(32))
        return length + body + Poly1305.generate_tag(seal_key, length + body)

    def read(self, sequence, read):
        length = read(4)
        count = struct.unpack(">I", self.stream(self.length_key, sequence, 0, length))[0]
        if count > 300000:
            raise ValueError("bad packet length")
        body, seal = read(count), read(16)
        seal_key = self.stream(self.data_key, sequence, 0, bytes(32))
        Poly1305.verify_tag(seal_key, length + body, seal)
        return self.stream(self.data_key, sequence, 1, body)


class AesCtr:
    """aes-ctr avec un HMAC : sur le texte clair, ou sur le texte chiffré (« etm »)."""

    def __init__(self, key, iv, mac_key, mac):
        self.aes = Cipher(algorithms.AES(key), modes.CTR(iv)).encryptor()   # déchiffrer = chiffrer
        self.mac_key = mac_key
        self.hash = hashlib.sha512 if "512" in mac else hashlib.sha256
        self.etm = mac.endswith("-etm@openssh.com")
        self.seal_size = self.hash().digest_size

    def mac(self, sequence, data):
        return hmac.new(self.mac_key, struct.pack(">I", sequence) + data, self.hash).digest()

    def seal(self, sequence, length, body):
        if self.etm:
            body = self.aes.update(body)
            return length + body + self.mac(sequence, length + body)
        seal = self.mac(sequence, length + body)
        return self.aes.update(length + body) + seal

    def read(self, sequence, read):
        if self.etm:
            length = read(4)
            count = struct.unpack(">I", length)[0]
            if count > 300000:
                raise ValueError("bad packet length")
            body, seal = read(count), read(self.seal_size)
            if not hmac.compare_digest(seal, self.mac(sequence, length + body)):
                raise ValueError("bad seal")
            return self.aes.update(body)
        first = self.aes.update(read(16))
        count = struct.unpack(">I", first[:4])[0]
        if count > 300000 or (count + 4) % 16:
            raise ValueError("bad packet length")
        packet = first + self.aes.update(read(count + 4 - 16))
        if not hmac.compare_digest(read(self.seal_size), self.mac(sequence, packet)):
            raise ValueError("bad seal")
        return packet[4:]


def key_sizes(cipher):
    if cipher.startswith("chacha"):
        return 64, 0, 8
    return int(cipher[3:6]) // 8, 16, 16


# ── La clé du serveur ──
def load_host_key(kind, state):
    path = os.path.join(state, "ssh_test_host_%s.pem" % kind)
    if os.path.exists(path):
        with open(path, "rb") as f:
            return serialization.load_pem_private_key(f.read(), None)
    if kind == "ed25519":
        key = ed25519.Ed25519PrivateKey.generate()
    elif kind == "rsa":
        key = rsa.generate_private_key(65537, 3072)
    else:
        key = ec.generate_private_key({"ecdsa": ec.SECP256R1(), "ecdsa384": ec.SECP384R1(),
                                       "ecdsa521": ec.SECP521R1()}[kind])
    os.makedirs(state, exist_ok=True)
    temporary = "%s.%d" % (path, os.getpid())       # deux connexions en même temps
    with open(os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "wb") as f:
        f.write(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                  serialization.NoEncryption()))
    try:
        os.link(temporary, path)                    # le premier arrivé gagne
    except FileExistsError:
        pass
    os.unlink(temporary)
    with open(path, "rb") as f:
        return serialization.load_pem_private_key(f.read(), None)


def host_key_blob(key):
    public = key.public_key()
    if isinstance(key, ed25519.Ed25519PrivateKey):
        raw = public.public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
        return text("ssh-ed25519") + string(raw)
    if isinstance(key, rsa.RSAPrivateKey):
        numbers = public.public_numbers()
        to_bytes = lambda n: n.to_bytes((n.bit_length() + 7) // 8, "big")
        return text("ssh-rsa") + big_number(to_bytes(numbers.e)) + big_number(to_bytes(numbers.n))
    curve = "nistp%d" % key.curve.key_size
    point = public.public_bytes(serialization.Encoding.X962,
                                serialization.PublicFormat.UncompressedPoint)
    return text("ecdsa-sha2-" + curve) + text(curve) + string(point)


def host_key_sign(key, algorithm, data):
    if algorithm == "ssh-ed25519":
        return text(algorithm) + string(key.sign(data))
    if algorithm.startswith("rsa-"):
        digest = hashes.SHA512() if algorithm.endswith("512") else hashes.SHA256()
        return text(algorithm) + string(key.sign(data, padding.PKCS1v15(), digest))
    digest = {256: hashes.SHA256(), 384: hashes.SHA384(), 521: hashes.SHA512()}[key.curve.key_size]
    r, s = utils.decode_dss_signature(key.sign(data, ec.ECDSA(digest)))
    to_bytes = lambda n: n.to_bytes((n.bit_length() + 7) // 8, "big")
    return text(algorithm) + string(big_number(to_bytes(r)) + big_number(to_bytes(s)))


# ── Le transport ──
class Closed(Exception):
    pass


class Server:
    def __init__(self, read, write, options):
        self.read_bytes, self.write_bytes, self.options = read, write, options
        self.sequence_in = self.sequence_out = 0
        self.cipher_in = self.cipher_out = None
        self.session_id = None
        self.strict = False
        self.host_key = load_host_key(options.host_key, options.state)

    def read(self, count):
        data = b""
        while len(data) < count:
            more = self.read_bytes(count - len(data))
            if not more:
                raise Closed()
            data += more
        return data

    def send(self, payload):
        apart = self.cipher_out and (isinstance(self.cipher_out, Chacha) or self.cipher_out.etm)
        block = 16 if isinstance(self.cipher_out, AesCtr) else 8
        padding_size = block - (1 + len(payload) + (0 if apart else 4)) % block
        if padding_size < 4:
            padding_size += block
        body = bytes([padding_size]) + payload + os.urandom(padding_size)
        length = struct.pack(">I", len(body))
        if self.cipher_out:
            self.write_bytes(self.cipher_out.seal(self.sequence_out, length, body))
        else:
            self.write_bytes(length + body)
        self.sequence_out = (self.sequence_out + 1) & 0xFFFFFFFF

    def receive_any(self):
        if self.cipher_in:
            body = self.cipher_in.read(self.sequence_in, self.read)
        else:
            count = struct.unpack(">I", self.read(4))[0]
            if count > 300000:
                raise ValueError("bad packet length")
            body = self.read(count)
        self.sequence_in = (self.sequence_in + 1) & 0xFFFFFFFF
        return body[1:len(body) - body[0]]

    def receive(self):
        """Le prochain message qui n'est pas du transport."""
        while True:
            payload = self.receive_any()
            if payload[0] == 20:                    # le client veut changer de clés
                self.exchange_keys(payload)
            elif payload[0] == 1:
                raise Closed()
            elif payload[0] not in (2, 3, 4):       # ignore, unimplemented, debug
                return payload

    def start(self):
        self.write_bytes(VERSION + b"\r\n")
        line = b""
        while not line.endswith(b"\n"):
            line += self.read(1)
        self.client_version = line.rstrip(b"\r\n")
        if not self.client_version.startswith(b"SSH-2.0-"):
            raise ValueError("not an SSH 2 client")
        self.exchange_keys(None)

    def exchange_keys(self, client_kexinit):
        o = self.options
        first = self.session_id is None
        kex_names = [o.kex] if o.kex else KEX
        if first and not o.no_strict:
            kex_names = kex_names + ["kex-strict-s-v00@openssh.com"]
        host_key_names = HOST_KEYS[o.host_key]
        ciphers = [o.cipher] if o.cipher else CIPHERS
        macs = [o.mac] if o.mac else MACS
        mine = bytes([20]) + os.urandom(16)
        for names in (kex_names, host_key_names, ciphers, ciphers, macs, macs,
                      ["none"], ["none"], [], []):
            mine += text(",".join(names))
        mine += bytes([0]) + struct.pack(">I", 0)
        self.send(mine)
        if o.ignore_first and first:                # un message de trop avant les clés :
            self.send(bytes([2]) + string(b"noise"))    # un client « strict » doit raccrocher
        while client_kexinit is None:
            payload = self.receive_any()
            if payload[0] == 20:
                client_kexinit = payload
        r = Reader(client_kexinit)
        r.take(17)
        lists = [r.names() for _ in range(10)]

        def choose(theirs, ours):
            for name in theirs:
                if name in ours:
                    return name
            raise ValueError("nothing in common: %s / %s" % (theirs, ours))
        kex = choose(lists[0], KEX if not o.kex else [o.kex])
        host_key_name = choose(lists[1], host_key_names)
        cipher_in, cipher_out = choose(lists[2], ciphers), choose(lists[3], ciphers)
        mac_in = "" if cipher_in.startswith("chacha") else choose(lists[4], macs)
        mac_out = "" if cipher_out.startswith("chacha") else choose(lists[5], macs)
        if first:
            self.strict = not o.no_strict and "kex-strict-c-v00@openssh.com" in lists[0]

        payload = self.receive_any()
        while payload[0] != 30:
            if first and self.strict:
                raise ValueError("unexpected message during a strict key exchange")
            payload = self.receive_any()
        r = Reader(payload[1:])
        client_public = r.string()
        if kex.startswith("curve25519"):
            secret = x25519.X25519PrivateKey.generate()
            shared = secret.exchange(x25519.X25519PublicKey.from_public_bytes(client_public))
            public = secret.public_key().public_bytes(serialization.Encoding.Raw,
                                                      serialization.PublicFormat.Raw)
        else:
            secret = ec.generate_private_key(ec.SECP256R1())
            peer = ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(), client_public)
            shared = secret.exchange(ec.ECDH(), peer)
            public = secret.public_key().public_bytes(
                serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)
        k = big_number(shared)
        blob = host_key_blob(self.host_key)
        h = hashlib.sha256(string(self.client_version) + string(VERSION) + string(client_kexinit)
                           + string(mine) + string(blob) + string(client_public)
                           + string(public) + k).digest()
        if first:
            self.session_id = h
        signature = host_key_sign(self.host_key, host_key_name, h)
        if o.bad_signature:                         # un imposteur : la signature est fausse
            signature = signature[:-1] + bytes([signature[-1] ^ 1])
        self.send(bytes([31]) + string(blob) + string(public) + string(signature))

        def derive(letter, size):
            out = hashlib.sha256(k + h + letter + self.session_id).digest()
            while len(out) < size:
                out += hashlib.sha256(k + h + out).digest()
            return out[:size]

        def make(cipher, mac, letters):
            key_size, iv_size, _ = key_sizes(cipher)
            mac_size = 64 if "512" in mac else 32
            kind = Chacha if cipher.startswith("chacha") else AesCtr
            return kind(derive(letters[1:2], key_size), derive(letters[0:1], iv_size),
                        derive(letters[2:3], mac_size), mac)
        self.send(bytes([21]))
        self.cipher_out = make(cipher_out, mac_out, b"BDF")
        if self.strict:
            self.sequence_out = 0
        payload = self.receive_any()
        while payload[0] != 21:
            if first and self.strict:
                raise ValueError("unexpected message during a strict key exchange")
            payload = self.receive_any()
        self.cipher_in = make(cipher_in, mac_in, b"ACE")
        if self.strict:
            self.sequence_in = 0

    # ── Entrer ──
    def authenticate(self):
        o = self.options
        payload = self.receive()
        if payload[0] != 5 or Reader(payload[1:]).string() != b"ssh-userauth":
            raise ValueError("expected a service request")
        self.send(bytes([6]) + text("ssh-userauth"))
        if o.banner:
            self.send(bytes([53]) + text("Welcome to the test server.\n\x1b[2Jtricky\n") + text(""))
        methods = text(o.auth)
        while True:
            payload = self.receive()
            if payload[0] != 50:
                raise ValueError("expected an authentication request")
            r = Reader(payload[1:])
            user, service, method = r.string().decode(), r.string(), r.string().decode()
            good = False
            if method == "password" and "password" in o.auth:
                r.byte()
                good = user == USER and r.string().decode() == PASSWORD
            elif method == "keyboard-interactive" and "keyboard-interactive" in o.auth:
                # Deux questions : la réponse à la seconde peut s'afficher
                self.send(bytes([60]) + text("Test server") + text("Answer both questions.")
                          + text("") + struct.pack(">I", 2) + text("Password: ") + bytes([0])
                          + text("Colour of the sky: ") + bytes([1]))
                answer = self.receive()
                if answer[0] != 61:
                    raise ValueError("expected answers")
                a = Reader(answer[1:])
                good = (a.number() == 2 and a.string().decode() == PASSWORD
                        and a.string() == b"blue" and user == USER)
            if good:
                self.send(bytes([52]))
                return
            self.send(bytes([51]) + methods + bytes([0]))

    # ── La session ──
    def serve(self):
        self.start()
        self.authenticate()
        payload = self.receive()
        r = Reader(payload[1:])
        if payload[0] != 90 or r.string() != b"session":
            raise ValueError("expected a session")
        self.channel, self.window_out, self.packet_out = r.number(), r.number(), r.number()
        self.window_in = 65536
        self.send(bytes([91]) + struct.pack(">IIII", self.channel, 0, self.window_in, 32768))
        self.terminal = None
        self.input = b""
        self.input_ended = False
        while True:
            payload = self.receive()
            r = Reader(payload[1:])
            if payload[0] != 98:
                continue
            r.number()
            request, wants_reply = r.string().decode(), r.byte()
            if request == "pty-req":
                self.terminal = (r.string().decode(), r.number(), r.number())
                self.reply(wants_reply, True)
            elif request == "shell":
                self.reply(wants_reply, True)
                self.finish(self.shell())
                return
            elif request == "exec":
                command = r.string().decode()
                self.reply(wants_reply, True)
                self.finish(self.run(command))
                return
            else:
                self.reply(wants_reply, False)

    def reply(self, wanted, ok):
        if wanted:
            self.send(bytes([99 if ok else 100]) + struct.pack(">I", self.channel))

    def pump(self):
        """Traite un message du client pendant la session."""
        payload = self.receive()
        r = Reader(payload[1:])
        if payload[0] == 93:
            r.number()
            self.window_out += r.number()
        elif payload[0] == 94:
            r.number()
            data = r.string()
            self.input += data
            self.window_in -= len(data)
            if self.window_in < 32768:
                self.send(bytes([93]) + struct.pack(">II", self.channel, 65536 - self.window_in))
                self.window_in = 65536
        elif payload[0] == 96:
            self.input_ended = True
        elif payload[0] == 97:
            raise Closed()

    def write(self, data, error=False):
        if isinstance(data, str):
            data = data.encode()
        if self.terminal:                           # comme un vrai terminal : \n devient \r\n
            data = data.replace(b"\n", b"\r\n")
        while data:
            while self.window_out == 0:             # le client n'en veut plus pour l'instant
                self.pump()
            part = data[:min(self.window_out, self.packet_out - 64, 16384)]
            data = data[len(part):]
            self.window_out -= len(part)
            head = struct.pack(">I", self.channel)
            if error:
                self.send(bytes([95]) + head + struct.pack(">I", 1) + string(part))
            else:
                self.send(bytes([94]) + head + string(part))

    def read_input(self, wanted=1):
        """Au moins `wanted` octets de l'entrée, ou moins si elle est finie."""
        while len(self.input) < wanted and not self.input_ended:
            self.pump()
        data, self.input = self.input, b""
        return data

    def finish(self, status):
        head = struct.pack(">I", self.channel)
        if status == "killed":
            self.send(bytes([98]) + head + text("exit-signal") + bytes([0]) + text("TERM")
                      + bytes([0]) + text("terminated") + text(""))
        else:
            self.send(bytes([98]) + head + text("exit-status") + bytes([0])
                      + struct.pack(">I", status))
        self.send(bytes([96]) + head)
        self.send(bytes([97]) + head)
        try:
            while True:                             # jusqu'à ce que le client ferme aussi
                self.pump()
        except Closed:
            pass

    def run(self, command):
        words = command.split()
        name, rest = (words[0], " ".join(words[1:])) if words else ("", "")
        if name == "echo":
            self.write(rest + "\n")
        elif name == "exit":
            return int(rest or 0)
        elif name == "cat":
            while True:
                data = self.read_input()
                if not data:
                    break
                self.write(data)
        elif name == "count":
            left, position = int(rest), 0
            while left:
                size = min(left, 65536)
                self.write(bytes((position + i) % 251 for i in range(size)))
                left -= size
                position += size
        elif name == "sum":
            total = count = 0
            while True:
                data = self.read_input()
                if not data:
                    break
                total, count = (total + sum(data)) & 0xFFFFFFFF, count + len(data)
            self.write("%d bytes, sum %d\n" % (count, total))
        elif name == "err":
            self.write(rest + "\n", error=True)
            return 3
        elif name == "tty":
            if self.terminal:
                self.write("terminal %s, %d columns, %d rows\n" % self.terminal)
            else:
                self.write("no terminal\n")
        elif name == "rekey":
            self.exchange_keys(None)
            self.write("new keys\n")
        elif name == "kill":
            return "killed"
        elif name == "keys":
            self.write("press keys, q to stop\n")
            while True:
                data = self.read_input()
                if not data or data == b"q":
                    break
                self.write(" ".join("%02x" % c for c in data) + "\n")
        elif name == "draw":
            self.draw()
        elif name == "drawn":
            self.drawn()
        elif name:
            self.write("fake shell: %s: unknown command\n" % name, error=True)
            return 127
        return 0

    def draw(self):
        """Un écran plein, avec les séquences qu'envoient vim ou less sur un xterm."""
        _, columns, rows = self.terminal or ("", 80, 24)
        out = "\x1b[?1049h\x1b[?1h\x1b=\x1b[H\x1b[2J"
        out += "\x1b]0;window title\x07"                 # un titre de fenêtre : rien à l'écran
        for row in range(1, rows):
            out += "\x1b[%d;1H\x1b[33m%3d \x1b[0mline %d" % (row, row, row)
        out += "\x1b[%d;1H\x1b[7m-- draw --\x1b[0m\x1b[K" % rows
        out += "\x1b[2;%dr\x1b[2;1H\x1b[2L\x1b[%d;1H\x1b[1M" % (rows - 1, rows - 1)   # défilement
        out += "\x1b[1;%dr\x1b[5;10H\x1b(0lqqk\x1b(B\x1b[6;10Hbox" % rows
        out += "\x1b[8;1Habcdef\x1b[8;3H\x1b[2P\x1b[2@\x1b[9;1Hxxxxxx\x1b[9;2H\x1b[3X"
        self.write(out.encode())
        self.read_input()                           # une touche pour finir
        self.write(b"\x1b[?1l\x1b>\x1b[?1049l")

    def drawn(self):
        """L'écran que `draw` doit laisser, décrit simplement : chaque ligne à sa place.

        Le test compare les deux images : les séquences compliquées de `draw` (zone qui
        défile, lignes et cases insérées ou supprimées, cadres, titre) doivent donner
        exactement la même chose."""
        _, columns, rows = self.terminal or ("", 80, 24)
        lines = {1: 1}                              # ligne de l'écran -> numéro écrit
        for row in range(4, rows - 1):              # deux lignes insérées sous la première
            lines[row] = row - 2
        out = "\x1b[?1049h\x1b[H\x1b[2J"
        for row, number in lines.items():
            out += "\x1b[%d;1H\x1b[33m%3d \x1b[0mline %d" % (row, number, number)
        out += "\x1b[%d;1H\x1b[7m-- draw --\x1b[0m" % rows
        out += "\x1b[5;10H\u250c\u2500\u2500\u2510\x1b[6;10Hbox"
        out += "\x1b[8;1Hab  efne 6\x1b[9;1Hx   xxne 7\x1b[9;2H"
        self.write(out.encode())
        self.read_input()
        self.write(b"\x1b[?1049l")

    def shell(self):
        """Le faux shell : il fait lui-même l'écho, comme le terminal d'un vrai serveur."""
        line = b""
        self.write("fake$ ")
        while True:
            data = self.read_input()
            if not data:
                return 0
            for c in data:
                key = bytes([c])
                if key in (b"\r", b"\n"):
                    self.write("\n")
                    command = line.decode(errors="replace")
                    line = b""
                    if command.split()[:1] == ["exit"]:
                        return int((command.split() + ["0"])[1])
                    status = self.run(command)
                    if status == "killed":
                        return status
                    self.write("fake$ ")
                elif key == b"\x7f":
                    if line:
                        line = line[:-1]
                        self.write("\b \b")
                elif key == b"\x03":
                    line = b""
                    self.write("^C\nfake$ ")
                elif key == b"\x04":
                    if not line:
                        self.write("logout\n")
                        return 0
                elif c >= 32:
                    line += key
                    if self.terminal:
                        self.write(key)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--state", default=".")
    parser.add_argument("--listen", type=int)
    parser.add_argument("--host-key", default="ed25519", choices=sorted(HOST_KEYS))
    parser.add_argument("--kex")
    parser.add_argument("--cipher")
    parser.add_argument("--mac")
    parser.add_argument("--auth", default="password")
    parser.add_argument("--banner", action="store_true")
    parser.add_argument("--no-strict", action="store_true")
    parser.add_argument("--ignore-first", action="store_true")
    parser.add_argument("--bad-signature", action="store_true")
    options = parser.parse_args()

    if options.listen is None:
        out = sys.stdout.buffer

        def write(data):
            out.write(data)
            out.flush()
        serve(Server(sys.stdin.buffer.raw.read, write, options))
        return
    listener = socket.socket()
    listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    listener.bind(("127.0.0.1", options.listen))        # jamais ailleurs que sur ce PC
    listener.listen(1)
    while True:
        connection, _ = listener.accept()
        with connection:
            serve(Server(connection.recv, connection.sendall, options))


def serve(server):
    try:
        server.serve()
    except Closed:
        pass
    except Exception as problem:                        # visible dans qemu.log
        print("ssh_server: %s: %s" % (type(problem).__name__, problem), file=sys.stderr)


main()
