// kernel/console/line.c : lire une ligne tapée au clavier
#include "console/line.h"
#include "drivers/keyboard.h"
#include "lib/kprintf.h"
#include "sched/scheduler.h"
#include "syscall.h"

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

int read_line(char *text, int size)
{
    int length = 0;
    kprintf(SHOW_CURSOR);
    for (;;) {
        int64_t key = keyboard_read(0);
        if (key < 0) {
            kprintf(HIDE_CURSOR);
            return key == KEYBOARD_NOT_OURS ? LINE_NOT_OURS : LINE_ABANDONED;
        }
        uint32_t c = (uint32_t)key;
        if (c == '\n' || c == CTRL_C || (c == CTRL_D && length == 0)) {
            kprintf(c == CTRL_C ? "^C\n" : HIDE_CURSOR "\n");
            text[length] = 0;
            return c == '\n' ? LINE_READ : c == CTRL_D ? LINE_END : LINE_ABANDONED;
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
        int n = encode(c, bytes);       // une flèche donne 3 octets, ignorés
        if (c < ' ' || c >= KEY_UP || length + n >= size)      // Tab et autres, ou ligne pleine
            continue;
        for (int i = 0; i < n; i++)
            text[length++] = bytes[i];
        kprintf("%s" SHOW_CURSOR, bytes);
    }
}

int ctrl_c_pressed(void)
{
    if (thread_current()->interrupted)      // un programme nous a appelés
        return 1;
    while (keyboard_has_character())
        if (keyboard_read(0) == CTRL_C) {
            kprintf("^C\n");
            return 1;
        }
    return 0;
}
