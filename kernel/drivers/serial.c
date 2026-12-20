// kernel/drivers/serial.c : le port série COM1
//
// QEMU l'enregistre dans un fichier, que make test lit. Un portable n'en a en
// général pas : les octets partent alors dans le vide, sans gêner.
#include "drivers/serial.h"
#include "arch/x86_64/cpu.h"

#define COM1 0x3F8

void serial_init(void)
{
    outb(COM1 + 1, 0);      // pas d'interruptions
    outb(COM1 + 3, 0x80);   // accès au diviseur de vitesse
    outb(COM1 + 0, 1);      // 115200 / 1 bauds
    outb(COM1 + 1, 0);
    outb(COM1 + 3, 0x03);   // 8 bits, pas de parité, 1 stop
    outb(COM1 + 2, 0xC7);   // files d'attente activées et vidées
}

void serial_putc(char c)
{
    if (c == '\n')
        serial_putc('\r');
    // Attend que le port soit prêt, mais pas pour toujours : un port en panne
    // ne doit pas bloquer le noyau
    for (int i = 0; i < 100000 && !(inb(COM1 + 5) & 0x20); i++)
        ;
    outb(COM1, (uint8_t)c);
}
