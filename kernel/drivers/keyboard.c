// kernel/drivers/keyboard.c : les touches, d'où qu'elles viennent
#include "drivers/keyboard.h"
#include "sched/scheduler.h"

static struct spinlock lock;            // protège tout ce qui suit
static struct thread_queue waiting;
static uint8_t buffer[256];             // tampon circulaire : les indices, sur
static uint8_t first, last;             // 8 bits, reviennent seuls à 0

void keyboard_add_codes(const uint8_t *codes, int count)
{
    uint64_t flags = spin_lock(&lock);
    for (int i = 0; i < count; i++)
        if ((uint8_t)(last + 1) != first)           // plein : la touche est perdue
            buffer[last++] = codes[i];
    if (first != last)
        wake_one(&waiting);
    spin_unlock(&lock, flags);
}

uint8_t keyboard_read_code(void)
{
    uint64_t flags = spin_lock(&lock);
    while (first == last)
        wait_on(&waiting, &lock);
    uint8_t code = buffer[first++];
    spin_unlock(&lock, flags);
    return code;
}
