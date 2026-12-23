// ssh : Poly1305, le sceau d'un paquet chiffré
//
// Un sceau (« MAC ») est un petit nombre calculé à partir d'un message et d'une clé
// secrète. Celui qui reçoit refait le calcul : si un seul bit a changé en route, le
// sceau ne correspond plus, et le paquet est refusé. Sans la clé, on ne peut pas
// fabriquer le sceau d'un message modifié.
//
// Poly1305 (D. J. Bernstein, RFC 8439) coupe le message en blocs de 16 octets, vus
// comme des nombres, et calcule
//     h = (h + bloc) × r   modulo 2^130 - 5
// pour chacun, où r est la première moitié de la clé. Le sceau est h plus la seconde
// moitié de la clé. Une clé ne sert que pour un seul message.
//
// BearSSL contient ce calcul, mais seulement enveloppé à la manière de TLS, qui n'est
// pas celle d'OpenSSH : on le refait ici. Les nombres de 130 bits sont rangés en cinq
// morceaux de 26 bits, ce qui laisse la place de multiplier sans déborder de 64 bits.
#include <string.h>
#include "ssh.h"

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

void poly1305(uint8_t tag[16], const void *message, size_t length, const uint8_t key[32])
{
    const uint8_t *m = message;
    // r, dont quelques bits sont toujours remis à zéro : c'est la règle
    uint32_t r0 = le32(key) & 0x3ffffff, r1 = le32(key + 3) >> 2 & 0x3ffff03,
             r2 = le32(key + 6) >> 4 & 0x3ffc0ff, r3 = le32(key + 9) >> 6 & 0x3f03fff,
             r4 = le32(key + 12) >> 8 & 0x00fffff;
    // 2^130 vaut 5 modulo 2^130 - 5 : ce qui dépasse revient en bas, multiplié par 5
    uint32_t s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
    uint32_t h0 = 0, h1 = 0, h2 = 0, h3 = 0, h4 = 0, c;

    while (length > 0) {
        uint8_t block[16] = { 0 };
        uint32_t high = 1 << 24;        // un bit ajouté au-dessus de chaque bloc entier
        size_t n = length < 16 ? length : 16;
        memcpy(block, m, n);
        if (n < 16) {                   // le dernier, incomplet : le bit vient juste après
            block[n] = 1;
            high = 0;
        }
        m += n;
        length -= n;

        h0 += le32(block) & 0x3ffffff;
        h1 += le32(block + 3) >> 2 & 0x3ffffff;
        h2 += le32(block + 6) >> 4 & 0x3ffffff;
        h3 += le32(block + 9) >> 6 & 0x3ffffff;
        h4 += le32(block + 12) >> 8 | high;

        uint64_t d0 = (uint64_t)h0 * r0 + (uint64_t)h1 * s4 + (uint64_t)h2 * s3
                    + (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
        uint64_t d1 = (uint64_t)h0 * r1 + (uint64_t)h1 * r0 + (uint64_t)h2 * s4
                    + (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
        uint64_t d2 = (uint64_t)h0 * r2 + (uint64_t)h1 * r1 + (uint64_t)h2 * r0
                    + (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
        uint64_t d3 = (uint64_t)h0 * r3 + (uint64_t)h1 * r2 + (uint64_t)h2 * r1
                    + (uint64_t)h3 * r0 + (uint64_t)h4 * s4;
        uint64_t d4 = (uint64_t)h0 * r4 + (uint64_t)h1 * r3 + (uint64_t)h2 * r2
                    + (uint64_t)h3 * r1 + (uint64_t)h4 * r0;

        d1 += d0 >> 26;  h0 = (uint32_t)d0 & 0x3ffffff;
        d2 += d1 >> 26;  h1 = (uint32_t)d1 & 0x3ffffff;
        d3 += d2 >> 26;  h2 = (uint32_t)d2 & 0x3ffffff;
        d4 += d3 >> 26;  h3 = (uint32_t)d3 & 0x3ffffff;
        h4 = (uint32_t)d4 & 0x3ffffff;
        h0 += (uint32_t)(d4 >> 26) * 5;
        h1 += h0 >> 26;  h0 &= 0x3ffffff;
    }

    // Finir les retenues
    c = h1 >> 26;  h1 &= 0x3ffffff;  h2 += c;
    c = h2 >> 26;  h2 &= 0x3ffffff;  h3 += c;
    c = h3 >> 26;  h3 &= 0x3ffffff;  h4 += c;
    c = h4 >> 26;  h4 &= 0x3ffffff;  h0 += c * 5;
    c = h0 >> 26;  h0 &= 0x3ffffff;  h1 += c;

    // h peut encore valoir 2^130 - 5 ou un peu plus : calculer g = h - (2^130 - 5), et
    // le garder s'il n'est pas négatif. Sans « if », pour que le temps du calcul ne
    // dise rien du résultat.
    uint32_t g0 = h0 + 5;  c = g0 >> 26;  g0 &= 0x3ffffff;
    uint32_t g1 = h1 + c;  c = g1 >> 26;  g1 &= 0x3ffffff;
    uint32_t g2 = h2 + c;  c = g2 >> 26;  g2 &= 0x3ffffff;
    uint32_t g3 = h3 + c;  c = g3 >> 26;  g3 &= 0x3ffffff;
    uint32_t g4 = h4 + c - (1 << 26);
    uint32_t keep_g = (g4 >> 31) - 1;   // que des 1 si g n'est pas négatif
    h0 = (h0 & ~keep_g) | (g0 & keep_g);
    h1 = (h1 & ~keep_g) | (g1 & keep_g);
    h2 = (h2 & ~keep_g) | (g2 & keep_g);
    h3 = (h3 & ~keep_g) | (g3 & keep_g);
    h4 = (h4 & ~keep_g) | (g4 & keep_g);

    // Les 128 bits du bas, en quatre mots de 32 bits, plus la seconde moitié de la clé
    uint32_t w0 = h0 | h1 << 26, w1 = h1 >> 6 | h2 << 20, w2 = h2 >> 12 | h3 << 14,
             w3 = h3 >> 18 | h4 << 8;
    uint64_t f = (uint64_t)w0 + le32(key + 16);
    uint32_t out[4];
    out[0] = (uint32_t)f;
    f = (uint64_t)w1 + le32(key + 20) + (f >> 32);
    out[1] = (uint32_t)f;
    f = (uint64_t)w2 + le32(key + 24) + (f >> 32);
    out[2] = (uint32_t)f;
    f = (uint64_t)w3 + le32(key + 28) + (f >> 32);
    out[3] = (uint32_t)f;
    for (int i = 0; i < 4; i++) {
        tag[4 * i] = (uint8_t)out[i];
        tag[4 * i + 1] = (uint8_t)(out[i] >> 8);
        tag[4 * i + 2] = (uint8_t)(out[i] >> 16);
        tag[4 * i + 3] = (uint8_t)(out[i] >> 24);
    }
}
