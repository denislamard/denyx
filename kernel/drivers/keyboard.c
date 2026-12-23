// kernel/drivers/keyboard.c : les touches, d'où qu'elles viennent
#include "drivers/keyboard.h"
#include "console/console.h"
#include "drivers/keymap.h"
#include "fs/poll.h"
#include "lib/kprintf.h"
#include "proc/process.h"
#include "sched/scheduler.h"

static struct spinlock lock;            // protège tout ce qui suit, et keymap.c
static struct typed {                   // ce qui a été tapé pour chaque console
    struct thread_queue waiting;
    uint32_t buffer[256];               // tampon circulaire : les indices, sur
    uint8_t first, last;                // 8 bits, reviennent seuls à 0
} typed[CONSOLE_COUNT];
static int used[CONSOLE_COUNT] = { 1 }; // un programme s'est servi de cette console

int (*keyboard_on_signal)(int console, int signal);

void keyboard_use_console(int console)
{
    __atomic_store_n(&used[console], 1, __ATOMIC_RELEASE);
}

static int console_is_used(int console)
{
    return __atomic_load_n(&used[console], __ATOMIC_ACQUIRE);
}

// Alt+F2, ou Alt et une flèche. Sans programme, une console ne montrerait rien.
static void change_console(uint32_t key)
{
    int wanted = (int)(key - KEY_CONSOLE);
    if (key >= KEY_CONSOLE_PREVIOUS) {
        wanted = console_active();
        do
            wanted = (wanted + (key == KEY_CONSOLE_NEXT ? 1 : CONSOLE_COUNT - 1)) % CONSOLE_COUNT;
        while (!console_is_used(wanted));
    }
    if (console_is_used(wanted))
        kprint_show_console(wanted);
}

void keyboard_add_codes(const uint8_t *codes, int count)
{
    for (int i = 0; i < count; i++) {
        uint32_t characters[2];
        int console = console_active();
        struct typed *t = &typed[console];
        uint64_t flags = spin_lock(&lock);
        int n = keymap_decode(codes[i], characters);
        int signal = n != 1 ? 0 : characters[0] == CTRL_C ? SIGNAL_INTERRUPT
                   : characters[0] == CTRL_Z ? SIGNAL_STOP_KEY : 0;
        spin_unlock(&lock, flags);

        if (n == 1 && characters[0] >= KEY_CONSOLE) {
            change_console(characters[0]);
            continue;
        }
        if (signal && keyboard_on_signal && keyboard_on_signal(console, signal)) {
            flags = spin_lock(&lock);
            t->first = t->last;               // oublier ce qui était tapé d'avance
            spin_unlock(&lock, flags);
            kprint_bytes(console, signal == SIGNAL_INTERRUPT ? "^C\n" : "^Z\n", 3, 1);
            continue;
        }
        flags = spin_lock(&lock);
        for (int k = 0; k < n; k++)
            if ((uint8_t)(t->last + 1) != t->first) // plein : la touche est perdue
                t->buffer[t->last++] = characters[k];
        if (t->first != t->last)
            wake_one(&t->waiting);
        spin_unlock(&lock, flags);
        if (n)
            poll_notify();              // pour qui surveille le clavier avec SYS_POLL
    }
}

int64_t keyboard_read(uint32_t ms)
{
    struct typed *t = &typed[console_current()];
    uint64_t end = timer_ticks() + ((uint64_t)ms * TIMER_HZ + 999) / 1000;
    uint64_t flags = spin_lock(&lock);
    int64_t result = 0;
    while (!result && !(result = process_in_foreground() ? 0 : KEYBOARD_NOT_OURS)
           && t->first == t->last)
        result = !ms ? wait_or_interrupt(&t->waiting, &lock)
               : timer_ticks() >= end ? ERROR_TIMED_OUT
               : wait_or_interrupt_ms(&t->waiting, &lock,
                                      (uint32_t)((end - timer_ticks()) * 1000 / TIMER_HZ));
    if (!result)
        result = t->buffer[t->first++];
    if (t->first != t->last)                  // ce réveil n'était peut-être que pour un
        wake_one(&t->waiting);             // programme qui s'arrête
    spin_unlock(&lock, flags);
    return result;
}

int keyboard_has_character(void)
{
    struct typed *t = &typed[console_current()];
    uint64_t flags = spin_lock(&lock);
    int yes = t->first != t->last;
    spin_unlock(&lock, flags);
    return yes;
}

int keyboard_take_ctrl_c(void)
{
    struct typed *t = &typed[console_current()];
    uint64_t flags = spin_lock(&lock);
    int yes = 0;
    for (uint8_t i = t->first; i != t->last; i++)
        if (t->buffer[i] == CTRL_C) {
            t->first = i + 1;
            yes = 1;
        }
    spin_unlock(&lock, flags);
    return yes;
}

void keyboard_wake_readers(void)
{
    uint64_t flags = spin_lock(&lock);
    for (int i = 0; i < CONSOLE_COUNT; i++)
        wake_all(&typed[i].waiting);
    spin_unlock(&lock, flags);
    poll_notify();
}
