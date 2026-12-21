// kernel/lib/crc32.c : une empreinte de 32 bits
#include "lib/crc32.h"

#define POLYNOMIAL 0xEDB88320u

// Le calcul se fait bit par bit. Pour aller plus vite, on prépare le résultat
// des 256 octets possibles.
static uint32_t table[256];

static void fill_table(void)
{
    for (uint32_t i = 1; i < 256; i++) {
        uint32_t v = i;
        for (int bit = 0; bit < 8; bit++)
            v = v & 1 ? v >> 1 ^ POLYNOMIAL : v >> 1;
        table[i] = v;       // deux threads peuvent le faire ensemble : même valeur
    }
}

uint32_t crc32(uint32_t previous, const void *data, size_t length)
{
    const uint8_t *bytes = data;
    uint32_t v = ~previous;
    static int ready;
    if (!__atomic_load_n(&ready, __ATOMIC_ACQUIRE)) {
        fill_table();
        __atomic_store_n(&ready, 1, __ATOMIC_RELEASE);
    }
    while (length--)
        v = v >> 8 ^ table[(v ^ *bytes++) & 0xFF];
    return ~v;
}
