// kernel/lib/kprintf.c : le printf du noyau
#include "lib/kprintf.h"

#include <stdarg.h>
#include <stdint.h>

#include "arch/x86_64/cpu.h"
#include "arch/x86_64/smp.h"
#include "console/console.h"
#include "drivers/serial.h"
#include "error_codes.h"
#include "mm/heap.h"
#include "sync/spinlock.h"

// Un seul processeur affiche à la fois : chaque appel à kprintf sort d'un bloc
static struct spinlock lock;
static int panicking;

// Où va le résultat : à l'écran et sur le port série, ou dans un texte
struct output {
    char *text;                     // 0 = à l'écran
    int size, length;
    int console, serial;            // à l'écran : laquelle, et aussi sur le port série
};

static struct output to_console(int console)
{
    return (struct output){ .console = console,
                            .serial = console == 0 || console == console_active() };
}

static void put_char(struct output *o, char c)
{
    if (!o->text) {
        if (o->serial)
            serial_putc(c);
        console_putc(o->console, c);
    } else if (o->length < o->size - 1)     // garder une place pour le 0 final
        o->text[o->length++] = c;
}

static void put_repeat(struct output *o, char c, int n)
{
    while (n-- > 0)
        put_char(o, c);
}

// Nombre de caractères affichés, et non d'octets : en UTF-8, « é » occupe deux
// octets. Les octets de suite ont la forme 10xxxxxx, on ne les compte pas.
static int text_length(const char *s)
{
    int n = 0;
    for (; *s; s++)
        if ((*s & 0xC0) != 0x80)
            n++;
    return n;
}

static void put_text(struct output *o, const char *s, int width, int left)
{
    int padding = width - text_length(s);
    if (!left)
        put_repeat(o, ' ', padding);
    while (*s)
        put_char(o, *s++);
    if (left)
        put_repeat(o, ' ', padding);
}

static void put_number(struct output *o, uint64_t n, unsigned base, int negative, int width, int zeros, int left)
{
    char t[22];                     // signe + 20 chiffres + 0 final
    int i = sizeof(t) - 1;
    t[i] = 0;
    do {                            // les chiffres sortent de droite à gauche
        t[--i] = "0123456789abcdef"[n % base];
        n /= base;
    } while (n);
    if (zeros && !left) {           // le signe passe avant les zéros
        if (negative)
            put_char(o, '-');
        put_repeat(o, '0', width - negative - (int)(sizeof(t) - 1 - i));
        put_text(o, t + i, 0, 0);
        return;
    }
    if (negative)
        t[--i] = '-';
    put_text(o, t + i, width, left);
}

static void format_to(struct output *o, const char *f, va_list args)
{
    for (; *f; f++) {
        if (*f != '%') {
            put_char(o, *f);
            continue;
        }
        const char *start = f++;
        int left = 0, zeros = 0, width = 0, l = 0;
        for (; *f == '-' || *f == '0'; f++) {
            if (*f == '-')
                left = 1;
            else
                zeros = 1;
        }
        for (; *f >= '0' && *f <= '9'; f++)
            width = width * 10 + *f - '0';
        for (; *f == 'l'; f++)
            l = 1;

        switch (*f) {
        case 's': {
            const char *s = va_arg(args, const char *);
            put_text(o, s ? s : "(null)", width, left);
            break;
        }
        case 'c':
            put_char(o, (char)va_arg(args, int));
            break;
        case 'd': {
            int64_t n = l ? va_arg(args, int64_t) : va_arg(args, int);
            // 0 - (uint64_t)n : juste même pour le plus petit nombre négatif
            put_number(o, n < 0 ? 0 - (uint64_t)n : (uint64_t)n, 10, n < 0, width, zeros, left);
            break;
        }
        case 'u':
        case 'x': {
            uint64_t n = l ? va_arg(args, uint64_t) : va_arg(args, unsigned);
            put_number(o, n, *f == 'x' ? 16 : 10, 0, width, zeros, left);
            break;
        }
        case 'p':
            put_text(o, "0x", 0, 0);
            put_number(o, (uint64_t)va_arg(args, void *), 16, 0, 16, 1, 0);
            break;
        case '%':
            put_char(o, '%');
            break;
        default:                    // format inconnu : on le montre tel quel
            while (start < f)
                put_char(o, *start++);
            if (!*f)
                return;
            put_char(o, *f);
        }
    }
}

static void vkprintf(const char *format, va_list args)
{
    struct output screen = to_console(console_current());
    format_to(&screen, format, args);
    console_draw();
}

int format_text(char *text, int size, const char *format, ...)
{
    struct output o = { .text = text, .size = size };
    va_list args;
    va_start(args, format);
    format_to(&o, format, args);
    va_end(args);
    text[o.length] = 0;
    return o.length;
}

void kprint_bytes(int console, const char *bytes, size_t count, int draw)
{
    uint64_t flags = spin_lock(&lock);
    struct output screen = to_console(console);
    while (count--)
        put_char(&screen, *bytes++);
    if (draw)
        console_draw();
    spin_unlock(&lock, flags);
}

void kprint_show_console(int console)
{
    uint64_t flags = spin_lock(&lock);
    console_show(console);
    spin_unlock(&lock, flags);
}

int kprint_image(int console, uint32_t *pixels, uint32_t width, uint32_t height)
{
    // D'abord la place. La console dit quelles images elle abandonne, et leur mémoire
    // est rendue ici, verrou ouvert : kfree peut être long, et il a ses propres verrous.
    // Le verrou s'ouvre donc entre « il y a la place » et « pose-la » : si un autre
    // processeur en profite pour poser la sienne, on recommence.
    int error;
    do {
        uint64_t flags;
        for (;;) {
            flags = spin_lock(&lock);
            uint32_t *old = console_retire_image((uint64_t)width * height);
            spin_unlock(&lock, flags);
            if (!old)
                break;
            kfree(old);
        }
        flags = spin_lock(&lock);
        error = console_put_image(console, pixels, width, height);
        console_draw();
        spin_unlock(&lock, flags);
    } while (error == ERROR_BUSY);
    return error;
}

int kprint_capture(int console, uint32_t *pixels)
{
    // Verrou fermé, pour que personne n'écrive pendant le dessin : l'image serait faite
    // de deux moments différents
    uint64_t flags = spin_lock(&lock);
    int error = console_capture(console, pixels);
    spin_unlock(&lock, flags);
    return error;
}

void kprintf(const char *format, ...)
{
    // Pendant un plantage, on est seul, et le verrou a pu rester fermé
    int alone = panic_in_progress();
    uint64_t flags = alone ? 0 : spin_lock(&lock);
    va_list args;
    va_start(args, format);
    vkprintf(format, args);
    va_end(args);
    if (!alone)
        spin_unlock(&lock, flags);
}

int panic_in_progress(void)
{
    return __atomic_load_n(&panicking, __ATOMIC_ACQUIRE);
}

void panic_begin(void)
{
    interrupts_save();
    if (__atomic_exchange_n(&panicking, 1, __ATOMIC_ACQ_REL))
        cpu_halt();
    smp_stop_others();
}

void panic(const char *format, ...)
{
    panic_begin();
    console_set_color(RED);
    kprintf("\nPANIC: ");
    va_list args;
    va_start(args, format);
    vkprintf(format, args);
    va_end(args);
    kprintf("\nThe kernel is halted.\n");
    cpu_halt();
}
