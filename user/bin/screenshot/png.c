// png.c : écrire une image au format PNG
//
// Un fichier PNG commence par 8 octets fixes, puis vient une suite de morceaux
// (« chunks »). Chacun a une taille, un nom de quatre lettres, son contenu, et une somme
// de contrôle (CRC) qui permet au lecteur de voir qu'il est abîmé. Il nous en faut trois :
//   IHDR   la largeur, la hauteur et la façon dont les pixels sont rangés
//   IDAT   les pixels, compressés ; il peut y en avoir plusieurs à la suite
//   IEND   la fin, vide
//
// Les pixels sont compressés par « deflate », la méthode de zip et de gzip, sans perte.
// Elle remplace ce qui se répète par un renvoi : « les 200 octets qui viennent sont les
// mêmes que ceux d'il y a 5760 octets ». Un écran de texte est fait de grandes plages de
// la même couleur et de lettres qui reviennent : il se réduit à quelques pour cent de sa
// taille. Le reste, ce qui ne ressemble à rien de déjà vu, est écrit tel quel.
#include "png.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

// ── Les sommes de contrôle ──

// Le CRC-32 de PNG, le même que celui d'Ethernet et de zip. La table donne l'effet d'un
// octet entier, au lieu de le traiter bit par bit.
static uint32_t crc_table[256];

static void crc_prepare(void)
{
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int bit = 0; bit < 8; bit++)
            c = c & 1 ? 0xEDB88320u ^ c >> 1 : c >> 1;
        crc_table[n] = c;
    }
}

static uint32_t crc_add(uint32_t crc, const uint8_t *bytes, size_t count)
{
    while (count--)
        crc = crc_table[(crc ^ *bytes++) & 0xFF] ^ crc >> 8;
    return crc;
}

// Adler-32 : la somme que deflate ajoute après les données, calculée sur ce qu'elles
// valaient avant la compression. Deux additions par octet, modulo 65521.
static uint32_t adler32(const uint8_t *bytes, size_t count)
{
    uint32_t a = 1, b = 0;
    while (count--) {
        a += *bytes++;
        if (a >= 65521)
            a -= 65521;
        b += a;
        if (b >= 65521)
            b -= 65521;
    }
    return b << 16 | a;
}

// ── Les morceaux ──

static void put_32(uint8_t *bytes, uint32_t value)      // l'octet de poids fort en premier
{
    bytes[0] = (uint8_t)(value >> 24);
    bytes[1] = (uint8_t)(value >> 16);
    bytes[2] = (uint8_t)(value >> 8);
    bytes[3] = (uint8_t)value;
}

static void put_chunk(FILE *file, const char *name, const uint8_t *content, uint32_t size)
{
    uint8_t start[8], end[4];
    put_32(start, size);
    memcpy(start + 4, name, 4);
    // Le CRC porte sur le nom et le contenu, pas sur la taille
    put_32(end, ~crc_add(crc_add(0xFFFFFFFFu, start + 4, 4), content, size));
    fwrite(start, 1, sizeof(start), file);
    fwrite(content, 1, size, file);
    fwrite(end, 1, sizeof(end), file);
}

// ── La sortie de deflate ──
// Deflate n'écrit pas des octets mais des bits, quelques-uns à la fois. On les range
// dans `bits` en commençant par le poids faible, et chaque octet plein part dans
// `bytes`. Quand `bytes` est plein, il devient un morceau IDAT du fichier : l'image
// compressée n'est donc jamais tout entière en mémoire.
#define IDAT_SIZE 32768

struct output {
    FILE *file;
    uint8_t bytes[IDAT_SIZE];
    uint32_t count;
    uint64_t bits;
    int bit_count;
};

static void flush_bytes(struct output *o)
{
    if (o->count)
        put_chunk(o->file, "IDAT", o->bytes, o->count);
    o->count = 0;
}

static void put_byte(struct output *o, uint8_t byte)
{
    if (o->count == IDAT_SIZE)
        flush_bytes(o);
    o->bytes[o->count++] = byte;
}

static void put_bits(struct output *o, uint32_t value, int count)
{
    o->bits |= (uint64_t)value << o->bit_count;
    o->bit_count += count;
    for (; o->bit_count >= 8; o->bit_count -= 8, o->bits >>= 8)
        put_byte(o, (uint8_t)o->bits);
}

// Un code : contrairement au reste, deflate les veut le bit de poids fort en premier
static void put_code(struct output *o, uint32_t code, int length)
{
    uint32_t reversed = 0;
    for (int i = 0; i < length; i++)
        reversed = reversed << 1 | (code >> i & 1);
    put_bits(o, reversed, length);
}

// ── Les codes ──
// Deflate écrit une suite de symboles :
//   0 à 255      cet octet, tel quel
//   256          la fin
//   257 à 285    un renvoi : « recopier N octets déjà écrits, D octets en arrière ». Le
//                symbole donne la longueur N, de 3 à 258, puis un second code donne la
//                distance D, de 1 à 32768.
// Il y a trop de longueurs et de distances pour donner un symbole à chacune : un symbole
// en couvre plusieurs (le 269 va de 19 à 22), et quelques bits ajoutés disent laquelle.
// Ces deux tables donnent la première valeur de chaque symbole, et son nombre de bits
// ajoutés.
static const uint16_t length_start[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115,
    131, 163, 195, 227, 258,
};
static const uint8_t length_bits[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0,
};
static const uint16_t distance_start[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537,
    2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577,
};
static const uint8_t distance_bits[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12,
    13, 13,
};

// Chaque symbole s'écrit avec un code de quelques bits. Deflate permet de calculer les
// codes les mieux adaptés aux données (les symboles fréquents sur peu de bits), ou de
// prendre ceux, tout prêts, de la norme : c'est ce que nous faisons. Le fichier est un
// peu plus gros, et le programme bien plus court.
static void put_symbol(struct output *o, int symbol)
{
    if (symbol < 144)
        put_code(o, 0x30 + (uint32_t)symbol, 8);
    else if (symbol < 256)
        put_code(o, 0x190 + (uint32_t)symbol - 144, 9);
    else if (symbol < 280)
        put_code(o, (uint32_t)symbol - 256, 7);
    else
        put_code(o, 0xC0 + (uint32_t)symbol - 280, 8);
}

static void put_copy(struct output *o, int length, int distance)
{
    int l = 28, d = 29;                 // le dernier symbole qui commence avant la valeur
    while (length_start[l] > length)
        l--;
    put_symbol(o, 257 + l);
    put_bits(o, (uint32_t)(length - length_start[l]), length_bits[l]);
    while (distance_start[d] > distance)
        d--;
    put_code(o, (uint32_t)d, 5);
    put_bits(o, (uint32_t)(distance - distance_start[d]), distance_bits[d]);
}

// ── Chercher ce qui se répète ──
// À chaque position, on cherche plus haut la plus longue suite d'octets identique à
// celle qui vient. Tout comparer serait bien trop long. On ne regarde donc que les
// positions qui commencent par les trois mêmes octets : `head` donne la dernière, pour
// un numéro calculé à partir de ces trois octets, et `previous` mène de chacune à celle
// d'avant. Deflate ne peut pas renvoyer plus loin que 32768 octets en arrière :
// `previous` n'a besoin de retenir que ces positions-là.
#define WINDOW      32768
#define HEADS       32768
#define MIN_COPY    3
#define MAX_COPY    258
#define MAX_TRIES   32                  // positions essayées, les plus proches d'abord

static uint32_t hash(const uint8_t *p)  // de trois octets vers un numéro de 0 à HEADS - 1
{
    return ((uint32_t)(p[0] << 16 | p[1] << 8 | p[2]) * 0x9E3779B1u) >> 17;
}

static void compress(struct output *o, const uint8_t *data, size_t size, int32_t *head,
                     int32_t *previous)
{
    for (int i = 0; i < HEADS; i++)
        head[i] = -1;
    for (size_t at = 0; at < size;) {
        int most = size - at < MAX_COPY ? (int)(size - at) : MAX_COPY;
        int best = 0, best_distance = 0;
        if (most >= MIN_COPY) {
            int32_t from = head[hash(data + at)];
            for (int tries = 0; tries < MAX_TRIES && from >= 0 && at - (size_t)from <= WINDOW;
                 tries++, from = previous[from % WINDOW]) {
                int same = 0;
                while (same < most && data[(size_t)from + (size_t)same] == data[at + (size_t)same])
                    same++;
                if (same > best) {
                    best = same;
                    best_distance = (int)(at - (size_t)from);
                    if (same == most)
                        break;
                }
            }
        }
        if (best >= MIN_COPY)
            put_copy(o, best, best_distance);
        else {
            put_symbol(o, data[at]);
            best = 1;
        }
        // Les positions qu'on vient de passer pourront servir de modèle aux suivantes
        for (; best > 0; best--, at++)
            if (size - at >= MIN_COPY) {
                uint32_t h = hash(data + at);
                previous[at % WINDOW] = head[h];
                head[h] = (int32_t)at;
            }
    }
}

int png_write(FILE *file, const uint8_t *pixels, int width, int height)
{
    // Ce que PNG compresse : pour chaque ligne, un octet qui dit comment elle a été
    // préparée (0 : pas du tout), puis trois octets par pixel
    size_t line = 1 + 3 * (size_t)width, size = line * (size_t)height;
    uint8_t *data = 0;
    int32_t *head = 0, *previous = 0;
    struct output *o = 0;
    if (width < 1 || height < 1 || size > INT32_MAX      // les positions tiennent sur 31 bits
        || !(data = malloc(size)) || !(head = malloc(HEADS * sizeof(*head)))
        || !(previous = malloc(WINDOW * sizeof(*previous))) || !(o = calloc(1, sizeof(*o)))) {
        free(data);
        free(head);
        free(previous);
        errno = ENOMEM;
        return -1;
    }
    for (int y = 0; y < height; y++) {
        uint8_t *to = data + (size_t)y * line;
        const uint8_t *from = pixels + (size_t)y * (size_t)width * 4;
        *to++ = 0;
        for (int x = 0; x < width; x++, from += 4, to += 3)
            memcpy(to, from, 3);
    }

    static const uint8_t signature[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    // 8 bits par couleur ; 2 : rouge, vert, bleu ; puis trois réglages qui n'ont qu'une
    // valeur possible, ou dont on ne se sert pas
    uint8_t header[13] = { 0, 0, 0, 0, 0, 0, 0, 0, 8, 2, 0, 0, 0 }, sum[4];
    crc_prepare();
    put_32(header, (uint32_t)width);
    put_32(header + 4, (uint32_t)height);
    fwrite(signature, 1, sizeof(signature), file);
    put_chunk(file, "IHDR", header, sizeof(header));

    o->file = file;
    put_byte(o, 0x78);                  // deflate, renvois jusqu'à 32768 octets
    put_byte(o, 0x01);                  // complète le précédent en un multiple de 31
    put_bits(o, 1, 1);                  // un seul bloc, donc le dernier
    put_bits(o, 1, 2);                  // avec les codes tout prêts
    compress(o, data, size, head, previous);
    put_symbol(o, 256);
    if (o->bit_count)                   // finir l'octet commencé
        put_bits(o, 0, 8 - o->bit_count);
    put_32(sum, adler32(data, size));
    for (int i = 0; i < 4; i++)
        put_byte(o, sum[i]);
    flush_bytes(o);
    put_chunk(file, "IEND", 0, 0);

    free(data);
    free(head);
    free(previous);
    free(o);
    return fflush(file) == EOF || ferror(file) ? -1 : 0;
}
