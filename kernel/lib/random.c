// kernel/lib/random.c : des nombres que personne ne peut deviner
//
// On part de ce qui change à chaque démarrage : le générateur du processeur (RDRAND)
// s'il en a un, l'heure, et le compteur de cycles mesuré de nombreuses fois, dont les
// derniers chiffres dépendent de tout ce que fait le PC. Cela donne une clé secrète.
// ChaCha20, un chiffre connu, en tire ensuite autant d'octets qu'on veut.
//
// À chaque demande, la clé est remplacée par le début du résultat : même en lisant la
// mémoire du noyau, on ne retrouverait pas les nombres déjà donnés.
#include "lib/random.h"
#include "drivers/rtc.h"
#include "lib/memory.h"
#include "sync/spinlock.h"

static uint32_t key[8];
static uint64_t counter;
static struct spinlock lock;

static uint64_t cycles(void)
{
    uint32_t low, high;
    __asm__ volatile ("rdtsc" : "=a"(low), "=d"(high));
    return (uint64_t)high << 32 | low;
}

static int has_rdrand(void)
{
    uint32_t a = 1, b, c = 0, d;
    __asm__ volatile ("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
    return c >> 30 & 1;
}

static uint64_t from_processor(void)
{
    uint64_t value;
    uint8_t ok;
    for (int i = 0; i < 10; i++) {
        __asm__ volatile ("rdrand %0; setc %1" : "=r"(value), "=qm"(ok) : : "cc");
        if (ok)
            return value;
    }
    return 0;
}

static uint32_t rotate(uint32_t x, int n)
{
    return x << n | x >> (32 - n);
}

static void quarter(uint32_t *s, int a, int b, int c, int d)
{
    s[a] += s[b]; s[d] = rotate(s[d] ^ s[a], 16);
    s[c] += s[d]; s[b] = rotate(s[b] ^ s[c], 12);
    s[a] += s[b]; s[d] = rotate(s[d] ^ s[a], 8);
    s[c] += s[d]; s[b] = rotate(s[b] ^ s[c], 7);
}

static void next_block(uint32_t out[16])        // avec le verrou
{
    uint32_t start[16] = { 0x61707865, 0x3320646e, 0x79622d32, 0x6b206574 };
    memcpy(start + 4, key, sizeof(key));
    start[12] = (uint32_t)counter;
    start[13] = (uint32_t)(counter >> 32);
    counter++;
    memcpy(out, start, sizeof(start));
    for (int i = 0; i < 10; i++) {
        for (int k = 0; k < 4; k++)             // les colonnes, puis les diagonales
            quarter(out, k, k + 4, k + 8, k + 12);
        for (int k = 0; k < 4; k++)
            quarter(out, k, 4 + (k + 1) % 4, 8 + (k + 2) % 4, 12 + (k + 3) % 4);
    }
    for (int i = 0; i < 16; i++)
        out[i] += start[i];
}

// Ajoute à la clé quelque chose de nouveau, sans rien perdre de ce qu'elle contenait
static void mix(uint64_t a, uint64_t b)
{
    uint32_t block[16];
    key[0] ^= (uint32_t)a;
    key[1] ^= (uint32_t)(a >> 32);
    key[2] ^= (uint32_t)b;
    key[3] ^= (uint32_t)(b >> 32);
    next_block(block);
    memcpy(key, block, sizeof(key));
}

void random_init(void)
{
    int rdrand = has_rdrand();
    uint64_t flags = spin_lock(&lock);
    mix(time_now(), cycles());
    for (int i = 0; i < 256; i++)
        mix(rdrand ? from_processor() : 0, cycles());
    spin_unlock(&lock, flags);
}

void random_fill(void *buffer, size_t size)
{
    uint8_t *out = buffer;
    uint32_t block[16];
    while (size) {                              // par morceaux : le verrou coupe les interruptions
        uint64_t flags = spin_lock(&lock);
        mix(cycles(), 0);
        for (int i = 0; i < 16 && size; i++) {
            next_block(block);
            size_t n = size < sizeof(block) ? size : sizeof(block);
            memcpy(out, block, n);
            out += n;
            size -= n;
        }
        mix(0, 0);
        spin_unlock(&lock, flags);
    }
}
