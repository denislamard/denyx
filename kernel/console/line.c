// kernel/console/line.c : lire une ligne tapée au clavier
#include "console/line.h"
#include "drivers/keyboard.h"
#include "drivers/keymap.h"
#include "lib/kprintf.h"

#define CTRL_C 3

// Le curseur est un simple « _ » : on l'écrit, puis on recule d'une case
#define SHOW_CURSOR "_\b"
#define HIDE_CURSOR " \b"

// Range un caractère en UTF-8 et renvoie son nombre d'octets. Notre clavier ne
// donne rien au-delà de 0xFFFF : 3 octets suffisent.
static int encode(uint32_t c, char bytes[4])
{
    int n = 0;
    if (c < 0x80)
        bytes[n++] = (char)c;
    else {
        if (c < 0x800)
            bytes[n++] = (char)(0xC0 | c >> 6);
        else {
            bytes[n++] = (char)(0xE0 | c >> 12);
            bytes[n++] = (char)(0x80 | (c >> 6 & 0x3F));
        }
        bytes[n++] = (char)(0x80 | (c & 0x3F));
    }
    bytes[n] = 0;
    return n;
}

static uint32_t read_character(void)
{
    static uint32_t pending[2];
    static int count, next;
    while (next == count) {
        next = 0;
        count = keymap_decode(keyboard_read_code(), pending);
    }
    return pending[next++];
}

int read_line(char *text, int size)
{
    int length = 0;
    kprintf(SHOW_CURSOR);
    for (;;) {
        uint32_t c = read_character();
        if (c == '\n' || c == CTRL_C) {
            kprintf(c == '\n' ? HIDE_CURSOR "\n" : "^C\n");
            text[length] = 0;
            return c == '\n';
        }
        if (c == '\b') {
            if (length == 0)
                continue;
            // En UTF-8, les octets de suite sont 10xxxxxx : on les retire avec
            // le premier octet du caractère
            while (--length > 0 && (text[length] & 0xC0) == 0x80)
                ;
            kprintf(HIDE_CURSOR "\b" SHOW_CURSOR);
            continue;
        }
        char bytes[4];
        int n = encode(c, bytes);
        if (c < ' ' || length + n >= size)      // Tab et autres, ou ligne pleine
            continue;
        for (int i = 0; i < n; i++)
            text[length++] = bytes[i];
        kprintf("%s" SHOW_CURSOR, bytes);
    }
}
