// ssh : vérifier une signature Ed25519
//
// La plupart des serveurs SSH prouvent qui ils sont avec une clé Ed25519. BearSSL 0.6
// ne connaît pas ces signatures : ce fichier les vérifie. Il ne sait pas signer, ce qui
// demanderait plus de précautions : ici, tout ce qu'on manipule est public.
//
// La méthode est celle de la RFC 8032, et les calculs suivent TweetNaCl (domaine public,
// D. J. Bernstein et autres), la version la plus courte qui soit. Les constantes de la
// courbe ont été recalculées, et le tout est vérifié avec les exemples de la RFC
// (sshtest).
//
// En deux mots. Les calculs se font sur des nombres « modulo p », avec p = 2^255 - 19 :
// après chaque opération on ne garde que le reste de la division par p. Une courbe est
// un ensemble de points (x, y) qui vérifient une équation ; deux points s'additionnent
// pour en donner un troisième, et [n]P veut dire P + P + ... + P, n fois. Retrouver n à
// partir de P et de [n]P est hors de portée : c'est ce qui protège la clé secrète.
//   clé publique    A = [a]B, où a est le secret et B un point fixé une fois pour toutes
//   signature       deux moitiés de 32 octets, un point R et un nombre S
//   vérification    [S]B doit valoir R + [h]A, où h = SHA-512(R, A, message)
// Seul celui qui connaît a peut fabriquer un S qui tombe juste.
#include <string.h>
#include <bearssl.h>
#include "ssh.h"

// Un nombre modulo p : 16 morceaux de 16 bits, le plus faible d'abord. Chaque morceau
// est rangé dans 64 bits, ce qui laisse la place de déborder pendant un calcul : on ne
// « propage les retenues » que de temps en temps.
typedef int64_t field[16];

static const field
    zero,
    one = { 1 },
    // Les constantes de la courbe : d et 2d de son équation, le point B (X, Y), et I,
    // une racine carrée de -1
    D = { 0x78a3, 0x1359, 0x4dca, 0x75eb, 0xd8ab, 0x4141, 0x0a4d, 0x0070,
          0xe898, 0x7779, 0x4079, 0x8cc7, 0xfe73, 0x2b6f, 0x6cee, 0x5203 },
    D2 = { 0xf159, 0x26b2, 0x9b94, 0xebd6, 0xb156, 0x8283, 0x149a, 0x00e0,
           0xd130, 0xeef3, 0x80f2, 0x198e, 0xfce7, 0x56df, 0xd9dc, 0x2406 },
    X = { 0xd51a, 0x8f25, 0x2d60, 0xc956, 0xa7b2, 0x9525, 0xc760, 0x692c,
          0xdc5c, 0xfdd6, 0xe231, 0xc0a4, 0x53fe, 0xcd6e, 0x36d3, 0x2169 },
    Y = { 0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666,
          0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666 },
    I = { 0xa0b0, 0x4a0e, 0x1b27, 0xc4ee, 0xe478, 0xad2f, 0x1806, 0x2f43,
          0xd7a7, 0x3dfb, 0x0099, 0x2b4d, 0xdf0b, 0x4fc1, 0x2480, 0x2b83 };

static void copy(field to, const field from)
{
    memcpy(to, from, sizeof(field));
}

// Ramène chaque morceau sous 2^16 en passant le surplus au suivant. Ce qui sort du
// dernier revient dans le premier, multiplié par 38 : 2^256 vaut 38 modulo p.
static void carry(field o)
{
    for (int i = 0; i < 16; i++) {
        o[i] += 1LL << 16;
        int64_t c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c * 65536;
    }
}

// Échange p et q si b vaut 1
static void swap_if(field p, field q, int b)
{
    int64_t mask = ~((int64_t)b - 1);
    for (int i = 0; i < 16; i++) {
        int64_t t = mask & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

// Le nombre en 32 octets, entièrement réduit : entre 0 et p - 1
static void pack_field(uint8_t out[32], const field n)
{
    field m, t;
    copy(t, n);
    carry(t);
    carry(t);
    carry(t);
    for (int pass = 0; pass < 2; pass++) {      // retirer p, deux fois au plus
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++) {
            m[i] = t[i] - 0xffff - (m[i - 1] >> 16 & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - (m[14] >> 16 & 1);
        int negative = (int)(m[15] >> 16 & 1);
        m[14] &= 0xffff;
        swap_if(t, m, 1 - negative);
    }
    for (int i = 0; i < 16; i++) {
        out[2 * i] = (uint8_t)(t[i] & 0xff);
        out[2 * i + 1] = (uint8_t)(t[i] >> 8);
    }
}

static void unpack_field(field out, const uint8_t in[32])
{
    for (int i = 0; i < 16; i++)
        out[i] = in[2 * i] + ((int64_t)in[2 * i + 1] << 8);
    out[15] &= 0x7fff;
}

static int different(const field a, const field b)
{
    uint8_t c[32], d[32];
    pack_field(c, a);
    pack_field(d, b);
    return memcmp(c, d, 32) != 0;
}

static int is_odd(const field a)
{
    uint8_t d[32];
    pack_field(d, a);
    return d[0] & 1;
}

static void add(field o, const field a, const field b)
{
    for (int i = 0; i < 16; i++)
        o[i] = a[i] + b[i];
}

static void subtract(field o, const field a, const field b)
{
    for (int i = 0; i < 16; i++)
        o[i] = a[i] - b[i];
}

// Comme à la main : chaque morceau de a par chaque morceau de b. Ce qui dépasse 2^256
// revient en bas, multiplié par 38.
static void multiply(field o, const field a, const field b)
{
    int64_t t[31] = { 0 };
    for (int i = 0; i < 16; i++)
        for (int j = 0; j < 16; j++)
            t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; i++)
        t[i] += 38 * t[i + 16];
    memcpy(o, t, sizeof(field));
    carry(o);
    carry(o);
}

static void square(field o, const field a)
{
    multiply(o, a, a);
}

// L'inverse : a^(p-2), d'après le petit théorème de Fermat. C'est notre division.
static void invert(field o, const field a)
{
    field c;
    copy(c, a);
    for (int bit = 253; bit >= 0; bit--) {
        square(c, c);
        if (bit != 2 && bit != 4)
            multiply(c, c, a);
    }
    copy(o, c);
}

// a^((p-5)/8), qui sert à calculer une racine carrée
static void power_2523(field o, const field a)
{
    field c;
    copy(c, a);
    for (int bit = 250; bit >= 0; bit--) {
        square(c, c);
        if (bit != 1)
            multiply(c, c, a);
    }
    copy(o, c);
}

// Un point de la courbe, en quatre nombres (X, Y, Z, T) : x = X/Z, y = Y/Z, T = XY/Z.
// Cette forme évite les divisions, qui coûtent cher, jusqu'au tout dernier moment.
typedef field point[4];

static void add_points(point p, point q)        // p = p + q
{
    field a, b, c, d, t, e, f, g, h;
    subtract(a, p[1], p[0]);
    subtract(t, q[1], q[0]);
    multiply(a, a, t);
    add(b, p[0], p[1]);
    add(t, q[0], q[1]);
    multiply(b, b, t);
    multiply(c, p[3], q[3]);
    multiply(c, c, D2);
    multiply(d, p[2], q[2]);
    add(d, d, d);
    subtract(e, b, a);
    subtract(f, d, c);
    add(g, d, c);
    add(h, b, a);
    multiply(p[0], e, f);
    multiply(p[1], h, g);
    multiply(p[2], g, f);
    multiply(p[3], e, h);
}

static void swap_points(point p, point q, int b)
{
    for (int i = 0; i < 4; i++)
        swap_if(p[i], q[i], b);
}

// Un point en 32 octets : y, et le bit de poids fort dit si x est impair
static void pack_point(uint8_t out[32], point p)
{
    field tx, ty, zi;
    invert(zi, p[2]);
    multiply(tx, p[0], zi);
    multiply(ty, p[1], zi);
    pack_field(out, ty);
    out[31] ^= (uint8_t)(is_odd(tx) << 7);
}

// p = [s]q, bit après bit : doubler, et ajouter q quand le bit vaut 1. q est modifié.
static void scalar_multiply(point p, point q, const uint8_t s[32])
{
    copy(p[0], zero);                   // le point neutre : p + neutre = p
    copy(p[1], one);
    copy(p[2], one);
    copy(p[3], zero);
    for (int i = 255; i >= 0; i--) {
        int bit = s[i / 8] >> (i & 7) & 1;
        swap_points(p, q, bit);
        add_points(q, p);
        add_points(p, p);
        swap_points(p, q, bit);
    }
}

static void scalar_base(point p, const uint8_t s[32])   // p = [s]B
{
    point q;
    copy(q[0], X);
    copy(q[1], Y);
    copy(q[2], one);
    multiply(q[3], X, Y);
    scalar_multiply(p, q, s);
}

// Retrouve un point à partir de ses 32 octets, et donne son opposé (-x, y) : c'est de
// lui que la vérification a besoin. x se calcule à partir de y par l'équation de la
// courbe, x² = (y² - 1) / (d y² + 1), d'où une racine carrée. Renvoie 0 si ces octets
// ne sont pas ceux d'un point.
static int unpack_negative(point r, const uint8_t in[32])
{
    field t, check, numerator, denominator, den2, den4, den6;
    copy(r[2], one);
    unpack_field(r[1], in);
    square(numerator, r[1]);
    multiply(denominator, numerator, D);
    subtract(numerator, numerator, r[2]);
    add(denominator, r[2], denominator);

    square(den2, denominator);
    square(den4, den2);
    multiply(den6, den4, den2);
    multiply(t, den6, numerator);
    multiply(t, t, denominator);
    power_2523(t, t);
    multiply(t, t, numerator);
    multiply(t, t, denominator);
    multiply(t, t, denominator);
    multiply(r[0], t, denominator);

    // Il y a deux candidats pour la racine : celui-ci, ou lui multiplié par I
    square(check, r[0]);
    multiply(check, check, denominator);
    if (different(check, numerator))
        multiply(r[0], r[0], I);
    square(check, r[0]);
    multiply(check, check, denominator);
    if (different(check, numerator))
        return 0;

    if (is_odd(r[0]) == in[31] >> 7)
        subtract(r[0], zero, r[0]);
    multiply(r[3], r[0], r[1]);
    return 1;
}

// L, le nombre de points que B permet d'atteindre : [L]B est le point neutre. Les
// nombres S et h se comptent modulo L. Octet de poids faible d'abord.
static const uint8_t L[32] = {
    0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10,
};

// Le reste de la division par L d'un nombre de 64 octets (un SHA-512)
static void reduce(uint8_t out[32], const uint8_t in[64])
{
    int64_t x[64], c;
    for (int i = 0; i < 64; i++)
        x[i] = in[i];
    for (int i = 63; i >= 32; i--) {
        int j;
        c = 0;
        for (j = i - 32; j < i - 12; j++) {
            x[j] += c - 16 * x[i] * L[j - (i - 32)];
            c = (x[j] + 128) >> 8;
            x[j] -= c * 256;
        }
        x[j] += c;
        x[i] = 0;
    }
    c = 0;
    for (int j = 0; j < 32; j++) {
        x[j] += c - (x[31] >> 4) * L[j];
        c = x[j] >> 8;
        x[j] &= 255;
    }
    for (int j = 0; j < 32; j++)
        x[j] -= c * L[j];
    for (int i = 0; i < 32; i++) {
        x[i + 1] += x[i] >> 8;
        out[i] = (uint8_t)(x[i] & 255);
    }
}

int ed25519_verify(const uint8_t key[32], const uint8_t signature[64],
                   const void *message, size_t length)
{
    // S doit être plus petit que L : sinon S + L signerait aussi, et une signature
    // pourrait s'écrire de deux façons
    for (int i = 31; i >= 0; i--) {
        if (signature[32 + i] < L[i])
            break;
        if (signature[32 + i] > L[i] || i == 0)
            return 0;
    }
    point a, p, q;
    if (!unpack_negative(a, key))
        return 0;

    // h = SHA-512(R, A, message), modulo L
    uint8_t digest[64], h[32], r[32];
    br_sha512_context hash;
    br_sha512_init(&hash);
    br_sha512_update(&hash, signature, 32);
    br_sha512_update(&hash, key, 32);
    br_sha512_update(&hash, message, length);
    br_sha512_out(&hash, digest);
    reduce(h, digest);

    // [S]B - [h]A doit redonner R, octet pour octet
    scalar_multiply(p, a, h);
    scalar_base(q, signature + 32);
    add_points(p, q);
    pack_point(r, p);
    return memcmp(r, signature, 32) == 0;
}
