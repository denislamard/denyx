// libc/src/malloc.c : la mémoire demandée en cours de route
//
// Le tas est une suite de blocs, chacun précédé de sa taille. Les blocs libres sont
// dans une liste, par adresse croissante : en rendant un bloc, on le recolle à ses
// voisins libres. Quand aucun ne convient, on agrandit le tas.
#include "libc.h"
#include <sys/mman.h>

struct block {
    size_t size;                    // en-tête compris
    struct block *next;             // seulement si le bloc est libre
};
#define HEADER 16                   // ce qu'on donne est un multiple de 16
#define GROW   65536

static struct block *available;

static void give_back(struct block *b)
{
    struct block *before = 0, *after = available;
    while (after && after < b) {
        before = after;
        after = after->next;
    }
    b->next = after;
    if (after && (char *)b + b->size == (char *)after) {
        b->size += after->size;
        b->next = after->next;
    }
    if (!before)
        available = b;
    else if ((char *)before + before->size == (char *)b) {
        before->size += b->size;
        before->next = b->next;
    } else
        before->next = b;
}

void *malloc(size_t size)
{
    if (size > 1ul << 40) {
        errno = ENOMEM;
        return 0;
    }
    size = (size + HEADER + 15) / 16 * 16;
    if (size < 2 * HEADER)
        size = 2 * HEADER;
    for (;;) {
        for (struct block **place = &available, *b; (b = *place); place = &b->next) {
            if (b->size < size)
                continue;
            if (b->size >= size + 2 * HEADER) {     // trop grand : garder le reste
                struct block *rest = (struct block *)((char *)b + size);
                *rest = (struct block){ b->size - size, b->next };
                b->size = size;
                *place = rest;
            } else
                *place = b->next;
            return (char *)b + HEADER;
        }
        size_t more = (size + GROW - 1) / GROW * GROW;
        struct block *b = sbrk((long)more);
        if (b == (void *)-1)
            return 0;               // errno vaut déjà ENOMEM
        b->size = more;
        give_back(b);
    }
}

void free(void *p)
{
    if (p)
        give_back((struct block *)((char *)p - HEADER));
}

void *calloc(size_t count, size_t size)
{
    size_t total;
    if (__builtin_mul_overflow(count, size, &total)) {
        errno = ENOMEM;
        return 0;
    }
    void *p = malloc(total);
    if (p)
        memset(p, 0, total);
    return p;
}

// Ici, on ne sait pas agrandir sur place : on copie dans un nouveau bloc
void *realloc(void *p, size_t size)
{
    if (!p)
        return malloc(size);
    if (!size) {
        free(p);
        return 0;
    }
    size_t had = ((struct block *)((char *)p - HEADER))->size - HEADER;
    if (size <= had)
        return p;
    void *bigger = malloc(size);
    if (bigger) {
        memcpy(bigger, p, had);
        free(p);
    }
    return bigger;
}

// ── mmap : une zone à part, hors du tas ──
void *mmap(void *address, size_t size, int rights, int kind, int fd, off_t offset)
{
    long result = syscall6(SYS_MMAP, (long)address, (long)size, rights, kind, fd, offset);
    return libc_result(result) < 0 ? MAP_FAILED : (void *)result;
}

int munmap(void *address, size_t size)
{
    return (int)libc_result(syscall(SYS_MUNMAP, (long)address, (long)size, 0));
}

int mprotect(void *address, size_t size, int rights)
{
    return (int)libc_result(syscall(SYS_MPROTECT, (long)address, (long)size, rights));
}

int msync(void *address, size_t size, int flags)
{
    (void)flags;                    // toujours MS_SYNC
    return (int)libc_result(syscall(SYS_MSYNC, (long)address, (long)size, 0));
}
