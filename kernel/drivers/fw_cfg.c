// kernel/drivers/fw_cfg.c : les options passées par QEMU
//
// QEMU offre à la machine virtuelle une petite liste de fichiers, lue octet
// par octet sur un port. Les tests s'en servent pour demander au noyau de
// planter exprès. Sur un vrai PC ce port n'existe pas : on n'y touche que si
// le processeur se dit virtuel.
#include "drivers/fw_cfg.h"
#include "arch/x86_64/cpu.h"

#define PORT_SELECT   0x510
#define PORT_DATA     0x511
#define KEY_SIGNATURE 0x00
#define KEY_DIRECTORY 0x19
#define NAME_SIZE     56

static int is_virtual(void)
{
    uint32_t a = 1, b, c = 0, d;
    __asm__ volatile ("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
    return c >> 31;
}

// Les nombres sont écrits avec l'octet de poids fort en premier
static uint32_t read_number(int bytes)
{
    uint32_t v = 0;
    while (bytes--)
        v = v << 8 | inb(PORT_DATA);
    return v;
}

int fw_cfg_read(const char *name, char *value, int size)
{
    if (!is_virtual())
        return 0;
    outw(PORT_SELECT, KEY_SIGNATURE);
    if (read_number(4) != 0x51454D55)       // « QEMU »
        return 0;

    outw(PORT_SELECT, KEY_DIRECTORY);
    for (uint32_t count = read_number(4); count > 0; count--) {
        uint32_t length = read_number(4);
        uint16_t key = (uint16_t)read_number(2);
        read_number(2);                     // réservé
        int same = 1, ended = 0;
        for (int i = 0; i < NAME_SIZE; i++) {
            char c = (char)inb(PORT_DATA);
            if (!ended && c != name[i])
                same = 0;
            if (c == 0 || !same)
                ended = 1;
        }
        if (!same)
            continue;
        outw(PORT_SELECT, key);
        int n = 0;
        for (; n < size - 1 && (uint32_t)n < length; n++)
            value[n] = (char)inb(PORT_DATA);
        value[n] = 0;
        return 1;
    }
    return 0;
}
