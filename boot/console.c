// boot/console.c : messages à l'écran, par la console du firmware
//
// Ces fonctions ne marchent que tant que le firmware est là, donc avant
// ExitBootServices.
#include "loader.h"

// Il faut "\r\n" pour aller à la ligne : \r revient au début de la ligne, \n
// descend d'une ligne.
void print(const CHAR16 *text)
{
    st->ConOut->OutputString(st->ConOut, text);
}

void print_dec(uint64_t n)
{
    CHAR16 t[21];               // 20 chiffres au plus, et le 0 final
    int i = 20;
    t[i] = 0;
    do {                        // les chiffres sortent de droite à gauche
        t[--i] = u'0' + n % 10;
        n /= 10;
    } while (n);
    print(t + i);
}

void print_hex(uint64_t n)
{
    CHAR16 t[19];
    int i = 18;
    t[i] = 0;
    do {
        t[--i] = u"0123456789abcdef"[n & 15];
        n >>= 4;
    } while (n);
    t[--i] = u'x';
    t[--i] = u'0';
    print(t + i);
}

// Une taille, dans l'unité qui convient et avec un chiffre après la virgule.
// On compte en dixièmes, pour ne pas avoir besoin de nombres à virgule.
void print_size(uint64_t bytes)
{
    static const CHAR16 *const units[] = { u" B", u" KB", u" MB", u" GB", u" TB" };
    uint64_t tenths = bytes * 10, unit = 1;
    int u = 0;
    while (tenths >= 10240 && u < 4) {
        unit *= 1024;
        u++;
        tenths = (bytes * 10 + unit / 2) / unit;
    }
    print_dec(tenths / 10);
    if (tenths % 10) {
        print(u".");
        print_dec(tenths % 10);
    }
    print(units[u]);
}

// Explique l'erreur, attend une touche, puis rend la main au firmware, qui
// essaie l'entrée de démarrage suivante ou ouvre son menu.
void fail(const CHAR16 *what, EFI_STATUS s)
{
    print(u"\r\nERROR: ");
    print(what);
    print(u" (code ");
    print_hex(s);
    print(u")\r\nPress any key to return to the firmware.\r\n");

    EFI_INPUT_KEY key;
    UINTN index;
    st->ConIn->Reset(st->ConIn, 0);         // oublie les touches déjà tapées
    bs->WaitForEvent(1, &st->ConIn->WaitForKey, &index);
    st->ConIn->ReadKeyStroke(st->ConIn, &key);
    bs->Exit(image, s, 0, NULL);
    for (;;)                                // Exit ne revient pas
        __asm__ volatile ("hlt");
}
