// kernel/lib/kprintf.c : le printf du noyau
#include "lib/kprintf.h"

#include <stdarg.h>
#include <stdint.h>

#include "arch/x86_64/cpu.h"
#include "arch/x86_64/smp.h"
#include "console/console.h"
#include "drivers/serial.h"
#include "sync/spinlock.h"

// Un seul processeur affiche à la fois : chaque appel à kprintf sort d'un bloc
static struct spinlock lock;
static int panicking;

static void put_char(char c)
{
    serial_putc(c);
    console_putc(c);
}

static void put_repeat(char c, int n)
{
    while (n-- > 0)
        put_char(c);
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

static void put_text(const char *s, int width, int left)
{
    int padding = width - text_length(s);
    if (!left)
        put_repeat(' ', padding);
    while (*s)
        put_char(*s++);
    if (left)
        put_repeat(' ', padding);
}

static void put_number(uint64_t n, unsigned base, int negative, int width, int zeros, int left)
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
            put_char('-');
        put_repeat('0', width - negative - (int)(sizeof(t) - 1 - i));
        put_text(t + i, 0, 0);
        return;
    }
    if (negative)
        t[--i] = '-';
    put_text(t + i, width, left);
}

static void vkprintf(const char *f, va_list args)
{
    for (; *f; f++) {
        if (*f != '%') {
            put_char(*f);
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
            put_text(s ? s : "(null)", width, left);
            break;
        }
        case 'c':
            put_char((char)va_arg(args, int));
            break;
        case 'd': {
            int64_t n = l ? va_arg(args, int64_t) : va_arg(args, int);
            // 0 - (uint64_t)n : juste même pour le plus petit nombre négatif
            put_number(n < 0 ? 0 - (uint64_t)n : (uint64_t)n, 10, n < 0, width, zeros, left);
            break;
        }
        case 'u':
        case 'x': {
            uint64_t n = l ? va_arg(args, uint64_t) : va_arg(args, unsigned);
            put_number(n, *f == 'x' ? 16 : 10, 0, width, zeros, left);
            break;
        }
        case 'p':
            put_text("0x", 0, 0);
            put_number((uint64_t)va_arg(args, void *), 16, 0, 16, 1, 0);
            break;
        case '%':
            put_char('%');
            break;
        default:                    // format inconnu : on le montre tel quel
            while (start < f)
                put_char(*start++);
            if (!*f)
                return;
            put_char(*f);
        }
    }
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
