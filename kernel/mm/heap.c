// kernel/mm/heap.c : kmalloc et kfree
//
// Le PMM ne donne que des pages de 4 Ko, alors que le noyau a surtout besoin
// de petits morceaux. Chaque page du tas est donc découpée en cases d'une même
// taille, choisie dans une liste. Une demande va dans la plus petite case
// suffisante ; au-delà, elle reçoit ses propres pages.
//
//   page :  [ en-tête, 64 octets ][ case ][ case ][ case ] ...
//
// L'en-tête est au début de la page : kfree le retrouve en arrondissant
// l'adresse qu'on lui donne. Une case libre contient l'adresse de la case
// libre suivante : la liste ne prend donc pas de place en plus.
#include "mm/heap.h"
#include "lib/kprintf.h"
#include "mm/pmm.h"
#include "mm/vmm.h"
#include "sync/spinlock.h"

#define MAGIC       0x50414548u         // « HEAP »
#define HEADER_SIZE 64
#define LARGE       -1                  // en-tête d'une grande allocation

// Multiples de 16. Les trois dernières remplissent juste une page moins
// l'en-tête, en 8, 4 ou 2 cases.
static const uint16_t sizes[] = { 16, 32, 64, 128, 256, 496, 1008, 2016 };
#define CLASSES (int)(sizeof(sizes) / sizeof(sizes[0]))

struct free_slot {
    struct free_slot *next;
    uint64_t mark;                      // reconnaît une case déjà libérée
};

struct page {
    uint32_t magic;
    int32_t class;                      // numéro dans sizes, ou LARGE
    uint64_t pages;                     // grande allocation : nombre de pages
    uint32_t used;                      // cases occupées
    struct free_slot *free;
    struct page *previous, *next;       // pages de même taille avec de la place
};
_Static_assert(sizeof(struct page) <= HEADER_SIZE, "heap page: header too big");

static struct page *available[CLASSES];
static struct spinlock lock;            // protège les pages découpées en cases

// La marque dépend de l'adresse : une donnée ordinaire n'y ressemble pas
static uint64_t mark_of(const struct free_slot *s)
{
    return (uint64_t)s ^ 0xF4EEF4EEF4EEF4EEull;
}

static void link_page(struct page *p)
{
    p->previous = 0;
    p->next = available[p->class];
    if (p->next)
        p->next->previous = p;
    available[p->class] = p;
}

static void unlink_page(struct page *p)
{
    if (p->previous)
        p->previous->next = p->next;
    else
        available[p->class] = p->next;
    if (p->next)
        p->next->previous = p->previous;
}

static void push_slot(struct page *p, struct free_slot *s)
{
    s->next = p->free;
    s->mark = mark_of(s);
    p->free = s;
}

static struct page *new_page(int class, uint64_t pages)
{
    uint64_t phys = pmm_alloc(pages);
    if (!phys)
        return 0;
    struct page *p = phys_to_virt(phys);
    *p = (struct page){ .magic = MAGIC, .class = class, .pages = pages };
    return p;
}

static void *alloc_slot(int class)
{
    struct page *p = available[class];
    if (!p) {
        p = new_page(class, 1);
        if (!p)
            return 0;
        for (uint64_t o = HEADER_SIZE; o + sizes[class] <= PAGE_SIZE; o += sizes[class])
            push_slot(p, (struct free_slot *)((uint8_t *)p + o));
        link_page(p);
    }
    struct free_slot *s = p->free;
    if (s->mark != mark_of(s))
        panic("heap: %p was written after kfree", (void *)s);
    p->free = s->next;
    s->mark = 0;
    p->used++;
    if (!p->free)
        unlink_page(p);                 // pleine : plus rien à y prendre
    return s;
}

void *kmalloc(size_t size)
{
    int class = 0;
    while (class < CLASSES && size > sizes[class])
        class++;
    if (class == CLASSES) {
        if (size > ~0ull - HEADER_SIZE - PAGE_SIZE)     // l'addition déborderait
            return 0;
        struct page *p = new_page(LARGE, (size + HEADER_SIZE + PAGE_SIZE - 1) / PAGE_SIZE);
        return p ? (uint8_t *)p + HEADER_SIZE : 0;
    }

    uint64_t flags = spin_lock(&lock);
    void *address = alloc_slot(class);
    spin_unlock(&lock, flags);
    return address;
}

// Renvoie 1 si la page est devenue vide : il faut la rendre
static int free_slot(struct page *p, struct free_slot *s)
{
    if (s->mark == mark_of(s))
        panic("kfree: %p is already free", (void *)s);
    if (!p->free)
        link_page(p);                   // elle était pleine
    push_slot(p, s);
    if (--p->used)
        return 0;
    unlink_page(p);
    return 1;
}

void kfree(void *address)
{
    if (!address)
        return;
    struct page *p = (struct page *)((uint64_t)address & ~(PAGE_SIZE - 1));
    uint64_t offset = (uint64_t)address - (uint64_t)p;
    if (offset < HEADER_SIZE || p->magic != MAGIC
            || (offset - HEADER_SIZE) % (p->class == LARGE ? PAGE_SIZE : sizes[p->class]))
        panic("kfree: %p does not come from kmalloc", address);

    if (p->class != LARGE) {
        uint64_t flags = spin_lock(&lock);
        int empty = free_slot(p, address);
        spin_unlock(&lock, flags);
        if (!empty)
            return;
    }
    p->magic = 0;
    pmm_free(virt_to_phys(p), p->pages);
}
