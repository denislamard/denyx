// kernel/proc/area.c : les zones de mémoire, copy-on-write et mmap
#include "proc/area.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "mm/heap.h"
#include "mm/vmm.h"
#include "proc/process.h"

#define MAX_LENGTH   (1ull << 40)
#define MAX_SHARED   (1ull << 30)       // une zone partagée retient chacune de ses pages
#define MAX_AREAS    256

// Pour /proc/<pid>/maps, qui regarde les zones d'un autre programme. Lui seul les
// modifie, et il n'a donc pas besoin du verrou pour les lire.
static struct spinlock areas_lock;

static uint64_t page_of(uint64_t address)
{
    return address / PAGE_SIZE * PAGE_SIZE;
}

static int page_rights(const struct area *a, int writable)
{
    return (a->rights ? MAP_USER : 0) | (a->rights & MEMORY_EXECUTE ? MAP_EXEC : 0)
         | (writable && a->rights & MEMORY_WRITE ? MAP_WRITE : 0);
}

// ── Les pages partagées ──
// Chaque page est notée ici dès qu'un programme la touche : les autres reçoivent la
// même. Pour un fichier, tous ceux qui le partagent ont le même objet, et ce qui a été
// modifié retourne dans le fichier à la fin, ou avec msync. Entre les deux, read() et
// write() ne voient pas ces modifications.
struct shared {
    struct shared *next;                // ceux qui ont un fichier
    struct node *node;
    int references;
    struct mutex lock;                  // protège les pages
    uint64_t count;
    uint64_t *pages;                    // adresse, et le bit CHANGED
};
#define CHANGED 1ull

static struct shared *all_shared;
static struct mutex shared_lock;        // protège la liste et les références

static int shared_grow(struct shared *s, uint64_t count)
{
    if (count <= s->count)
        return 0;
    uint64_t *pages = pmm_free_pages() > PMM_RESERVE + count * 8 / PAGE_SIZE ? kmalloc(count * 8) : 0;
    if (!pages)
        return ERROR_NO_MEMORY;
    memset(pages, 0, count * 8);
    if (s->count)
        memcpy(pages, s->pages, s->count * 8);
    kfree(s->pages);
    s->pages = pages;
    s->count = count;
    return 0;
}

static struct shared *shared_get(struct node *node, uint64_t count)
{
    struct shared *s = 0;
    mutex_lock(&shared_lock);
    if (node)
        for (s = all_shared; s && s->node != node; s = s->next)
            ;
    if (s) {
        mutex_lock(&s->lock);
        int error = shared_grow(s, count);
        mutex_unlock(&s->lock);
        if (error)
            s = 0;
        else
            s->references++;
    } else if ((s = kmalloc(sizeof(*s)))) {
        memset(s, 0, sizeof(*s));
        if (shared_grow(s, count)) {
            kfree(s);
            s = 0;
        } else {
            s->references = 1;
            if ((s->node = node)) {
                node_get(node);
                s->next = all_shared;
                all_shared = s;
            }
        }
    }
    mutex_unlock(&shared_lock);
    return s;
}

static void shared_again(struct shared *s)
{
    mutex_lock(&shared_lock);
    s->references++;
    mutex_unlock(&shared_lock);
}

// Renvoie dans le fichier ce qui a changé
static int shared_write(struct shared *s, uint64_t first, uint64_t end)
{
    int error = 0;
    mutex_lock(&s->lock);
    for (uint64_t i = first; s->node && i < end && i < s->count; i++) {
        uint64_t offset = i * PAGE_SIZE, size = s->node->size;
        if (!(s->pages[i] & CHANGED) || offset >= size)
            continue;
        uint64_t n = size - offset < PAGE_SIZE ? size - offset : PAGE_SIZE;
        int64_t done = s->node->operations->write(s->node, phys_to_virt(s->pages[i] & ~CHANGED),
                                                  offset, n);
        if (done != (int64_t)n)
            error = done < 0 ? (int)done : ERROR_IO;
    }
    mutex_unlock(&s->lock);
    return error;
}

static void shared_put(struct shared *s)
{
    mutex_lock(&shared_lock);
    if (--s->references) {
        mutex_unlock(&shared_lock);
        return;
    }
    // Avec le verrou : qui rouvrirait le fichier maintenant lirait l'ancien contenu
    shared_write(s, 0, s->count);
    if (s->node) {
        struct shared **place = &all_shared;
        while (*place != s)
            place = &(*place)->next;
        *place = s->next;
    }
    mutex_unlock(&shared_lock);
    if (s->node)
        node_put(s->node);
    for (uint64_t i = 0; i < s->count; i++)
        if (s->pages[i])
            pmm_free(s->pages[i] & ~CHANGED, 1);
    kfree(s->pages);
    kfree(s);
}

// Lit une page d'un fichier. Ce qui dépasse sa fin vaut zéro.
static int read_page(struct node *node, uint64_t offset, uint64_t phys)
{
    if (offset >= node->size)
        return ERROR_IO;                // rien du tout à cet endroit
    int64_t n = node->operations->read(node, phys_to_virt(phys), offset, PAGE_SIZE);
    return n < 0 ? (int)n : 0;
}

static int shared_page(struct shared *s, uint64_t index, int writing, uint64_t *phys)
{
    int error = 0;
    mutex_lock(&s->lock);
    if (index >= s->count)
        error = ERROR_IO;
    else if (!s->pages[index]) {
        uint64_t new = pmm_alloc_user();
        error = new ? 0 : ERROR_NO_MEMORY;
        if (!error && s->node)
            error = read_page(s->node, index * PAGE_SIZE, new);
        if (!error)
            s->pages[index] = new;
        else if (new)
            pmm_free(new, 1);
    }
    if (!error) {
        s->pages[index] |= writing ? CHANGED : 0;
        *phys = s->pages[index] & ~CHANGED;
        pmm_share(*phys);               // une part pour l'objet, une pour la table
    }
    mutex_unlock(&s->lock);
    return error;
}

// ── Les zones ──
static void release_area(struct area *a)
{
    if (a->shared)
        shared_put(a->shared);
    if (a->node)
        node_put(a->node);
    kfree(a);
}

static struct area *copy_area(const struct area *a)
{
    struct area *copy = kmalloc(sizeof(*copy));
    if (!copy)
        return 0;
    *copy = *a;
    copy->next = 0;
    if (copy->shared)
        shared_again(copy->shared);
    if (copy->node)
        node_get(copy->node);
    return copy;
}

static struct area *find_area(const struct address_space *m, uint64_t address)
{
    struct area *a = m->areas;
    while (a && address >= a->end)
        a = a->next;
    return a && address >= a->start ? a : 0;
}

static void insert_area(struct address_space *m, struct area *new)
{
    uint64_t flags = spin_lock(&areas_lock);
    struct area **place = &m->areas;
    while (*place && (*place)->start <= new->start)
        place = &(*place)->next;
    new->next = *place;
    *place = new;
    spin_unlock(&areas_lock, flags);
}

static int is_free(const struct address_space *m, uint64_t start, uint64_t end)
{
    for (const struct area *a = m->areas; a; a = a->next)
        if (start < a->end && a->start < end)
            return 0;
    return 1;
}

static int has_room(const struct address_space *m)
{
    int count = 0;
    for (const struct area *a = m->areas; a; a = a->next)
        count++;
    return count < MAX_AREAS;
}

static struct area *new_area(uint64_t start, uint64_t end, int rights, const char *name)
{
    struct area *a = kmalloc(sizeof(*a));
    if (!a)
        return 0;
    memset(a, 0, sizeof(*a));
    a->start = start;
    a->end = end;
    a->rights = rights;
    format_text(a->name, sizeof(a->name), "%s", name);
    return a;
}

int memory_new(struct address_space *m)
{
    memset(m, 0, sizeof(*m));
    m->tables = vmm_new_space();
    return m->tables ? 0 : ERROR_NO_MEMORY;
}

int memory_add(struct address_space *m, uint64_t start, uint64_t end, int rights,
               const char *name)
{
    if (!is_free(m, start, end))
        return ERROR_NOT_PROGRAM;
    struct area *a = new_area(start, end, rights, name);
    if (!a)
        return ERROR_NO_MEMORY;
    a->fixed = name[0] == '[';          // [heap] et [stack]
    insert_area(m, a);
    return 0;
}

void memory_free(struct address_space *m)
{
    uint64_t flags = spin_lock(&areas_lock);
    struct area *a = m->areas;
    m->areas = 0;
    spin_unlock(&areas_lock, flags);
    while (a) {
        struct area *next = a->next;
        release_area(a);
        a = next;
    }
    if (m->tables)
        vmm_free_space(m->tables);
    m->tables = m->pages = 0;
}

int memory_copy(struct address_space *from, struct address_space *to)
{
    *to = *from;
    to->areas = 0;
    to->tables = 0;
    struct area **last = &to->areas;
    for (const struct area *a = from->areas; a; a = a->next, last = &(*last)->next)
        if (!(*last = copy_area(a))) {
            memory_free(to);
            return ERROR_NO_MEMORY;
        }
    to->tables = vmm_share_space(from->tables);
    if (!to->tables)
        memory_free(to);
    return to->tables ? 0 : ERROR_NO_MEMORY;
}

// ── Les fautes de page ──
static int put_page(struct address_space *m, uint64_t page, uint64_t phys, int rights)
{
    if (!vmm_map(m->tables, page, phys, rights)) {
        pmm_free(phys, 1);
        return ERROR_NO_MEMORY;
    }
    m->pages++;
    return 0;
}

int memory_load_page(struct address_space *m, uint64_t page, uint64_t *phys)
{
    if (!(*phys = pmm_alloc_user()))
        return ERROR_NO_MEMORY;
    return put_page(m, page, *phys, page_rights(find_area(m, page), 1));
}

int memory_allows(const struct address_space *m, uint64_t address, int access)
{
    const struct area *a = find_area(m, address);
    return a && a->rights & access;
}

int memory_is_ready(const struct address_space *m, uint64_t address, int access)
{
    int rights;
    return address < USER_END && vmm_find(m->tables, address, &rights) && rights & MAP_USER
        && (access != MEMORY_WRITE || rights & MAP_WRITE)
        && (access != MEMORY_EXECUTE || rights & MAP_EXEC);
}

int memory_touch(struct address_space *m, uint64_t address, int access)
{
    const struct area *a = find_area(m, address);
    if (!a || !(a->rights & access))
        return ERROR_BAD_ADDRESS;
    uint64_t page = page_of(address), offset = a->offset + (page - a->start);
    int rights, writing = access == MEMORY_WRITE, error = 0;
    uint64_t phys = vmm_find(m->tables, page, &rights), new;
    if (memory_is_ready(m, page, access))
        return 0;

    if (a->shared) {
        error = shared_page(a->shared, offset / PAGE_SIZE, writing, &new);
        if (error)
            return error;
        if (!phys)
            return put_page(m, page, new, page_rights(a, writing));
        pmm_free(new, 1);               // la même, et la table a déjà sa part
        vmm_set_page(m->tables, page, phys, page_rights(a, writing));
        return 0;
    }
    if (!phys) {
        if (!(new = pmm_alloc_user()))
            return ERROR_NO_MEMORY;
        if (a->node && (error = read_page(a->node, offset, new))) {
            pmm_free(new, 1);
            return error;
        }
        return put_page(m, page, new, page_rights(a, 1));
    }
    // Présente, mais pas modifiable : est-on seul à s'en servir ?
    if (writing && pmm_is_shared(phys)) {
        if (!(new = pmm_copy_page(phys)))
            return ERROR_NO_MEMORY;
        vmm_set_page(m->tables, page, new, page_rights(a, 1));
        pmm_free(phys, 1);              // rend notre part
        return 0;
    }
    vmm_set_page(m->tables, page, phys, page_rights(a, writing));
    return 0;
}

// ── mmap ──

// Coupe en deux la zone qui contient cette adresse, s'il y en a une
static int split(struct address_space *m, uint64_t address)
{
    struct area *a = find_area(m, address);
    if (!a || a->start == address)
        return 0;
    struct area *second = has_room(m) ? copy_area(a) : 0;
    if (!second)
        return ERROR_NO_MEMORY;
    second->start = address;
    second->offset += address - a->start;
    uint64_t flags = spin_lock(&areas_lock);
    second->next = a->next;
    a->end = address;
    a->next = second;
    spin_unlock(&areas_lock, flags);
    return 0;
}

// Vérifie une demande, et l'arrondit à des pages entières
static int check_range(const struct address_space *m, uint64_t address, uint64_t *size)
{
    if (address % PAGE_SIZE || !*size || *size > MAX_LENGTH || address < USER_START
        || address >= USER_END)
        return ERROR_INVALID;
    *size = (*size + PAGE_SIZE - 1) / PAGE_SIZE * PAGE_SIZE;
    if (*size > USER_END - address)
        return ERROR_INVALID;
    for (const struct area *a = m->areas; a; a = a->next)
        if (a->fixed && address < a->end && a->start < address + *size)
            return ERROR_INVALID;
    return 0;
}

int memory_unmap(struct address_space *m, uint64_t address, uint64_t size)
{
    int error = check_range(m, address, &size);
    if (!error)
        error = split(m, address);
    if (!error)
        error = split(m, address + size);
    if (error)
        return error;
    struct area *removed = 0, **last = &removed;
    uint64_t flags = spin_lock(&areas_lock);
    for (struct area **place = &m->areas; *place;) {
        struct area *a = *place;
        if (a->fixed || a->start < address || a->start >= address + size) {
            place = &a->next;
            continue;
        }
        *place = a->next;
        a->next = 0;
        *last = a;
        last = &a->next;
    }
    spin_unlock(&areas_lock, flags);
    m->pages -= vmm_clear(m->tables, address, address + size);
    while (removed) {
        struct area *next = removed->next;
        release_area(removed);
        removed = next;
    }
    return 0;
}

// Une place libre, la plus haute possible sous la pile
static uint64_t find_place(const struct address_space *m, uint64_t size)
{
    uint64_t place = 0, low = USER_START;
    for (const struct area *a = m->areas; a; a = a->next) {
        uint64_t high = a->start < STACK_START ? a->start : STACK_START - PAGE_SIZE;
        if (high > low && high - low >= size)
            place = high - size;
        low = a->end;
        // Laisser au tas de quoi grandir
        if (a->fixed && a->start == m->heap_start && m->heap_start)
            low = m->heap_start + HEAP_LIMIT;
    }
    return place;
}

static int full_rights(int rights)
{
    return rights ? rights | MEMORY_READ : 0;       // le processeur ne sait pas faire moins
}

int64_t memory_map(struct address_space *m, uint64_t address, uint64_t size, int rights,
                   int kind, struct node *node, int flags, uint64_t offset)
{
    int sharing = kind & 3, error;
    if (rights & ~(MEMORY_READ | MEMORY_WRITE | MEMORY_EXECUTE) || offset % PAGE_SIZE
        || kind & ~(3 | MAP_FIXED | MAP_ANONYMOUS) || (sharing != MAP_SHARED && sharing != MAP_PRIVATE)
        || (rights & MEMORY_WRITE && rights & MEMORY_EXECUTE)       // jamais les deux
        || offset > MAX_LENGTH || !size || size > MAX_LENGTH)
        return ERROR_INVALID;
    if (node && ((flags & 3) == OPEN_WRITE
                 || (sharing == MAP_SHARED && rights & MEMORY_WRITE && (flags & 3) != OPEN_READ_WRITE)))
        return ERROR_DENIED;
    if (node && (node->type != NODE_FILE || !node->operations->read))
        return ERROR_NO_DEVICE;
    if (!has_room(m) || (sharing == MAP_SHARED && size + offset > MAX_SHARED))
        return ERROR_NO_MEMORY;
    if (kind & MAP_FIXED) {
        if ((error = check_range(m, address, &size)))
            return error;
    } else {
        size = (size + PAGE_SIZE - 1) / PAGE_SIZE * PAGE_SIZE;
        if (!(address = find_place(m, size)))
            return ERROR_NO_MEMORY;
    }
    struct area *a = new_area(address, address + size, full_rights(rights),
                              node ? "file" : sharing == MAP_SHARED ? "shared" : "");
    if (!a)
        return ERROR_NO_MEMORY;
    a->offset = node ? offset : 0;
    if (sharing == MAP_SHARED) {
        if (!(a->shared = shared_get(node, (a->offset + size) / PAGE_SIZE))) {
            kfree(a);
            return ERROR_NO_MEMORY;
        }
        a->read_only_file = node && (flags & 3) == OPEN_READ;
        if (node)
            format_text(a->name, sizeof(a->name), "shared file");
    } else if (node) {
        node_get(node);
        a->node = node;
    }
    if (kind & MAP_FIXED && (error = memory_unmap(m, address, size))) {
        release_area(a);
        return error;
    }
    insert_area(m, a);
    return (int64_t)address;
}

int memory_protect(struct address_space *m, uint64_t address, uint64_t size, int rights)
{
    int error = check_range(m, address, &size);
    if (rights & ~(MEMORY_READ | MEMORY_WRITE | MEMORY_EXECUTE)
        || (rights & MEMORY_WRITE && rights & MEMORY_EXECUTE))
        return ERROR_INVALID;
    if (error)
        return error;
    uint64_t end = address + size, covered = address;
    for (const struct area *a = m->areas; a && covered < end; a = a->next)
        if (a->end > covered) {
            if (a->start > covered)
                break;
            if (a->read_only_file && rights & MEMORY_WRITE)
                return ERROR_DENIED;
            covered = a->end;
        }
    if (covered < end)
        return ERROR_NO_MEMORY;         // un trou
    if ((error = split(m, address)) || (error = split(m, end)))
        return error;
    for (struct area *a = m->areas; a; a = a->next) {
        if (a->fixed || a->start < address || a->start >= end)
            continue;
        a->rights = full_rights(rights);
        // Sans le droit d'écrire pour l'instant : memory_touch le rendra, après avoir
        // regardé si la page est à nous seuls
        vmm_protect(m->tables, a->start, a->end, page_rights(a, 0));
    }
    return 0;
}

int memory_sync(struct address_space *m, uint64_t address, uint64_t size)
{
    int error = check_range(m, address, &size);
    for (const struct area *a = m->areas; a && !error; a = a->next)
        if (a->shared && a->start < address + size && address < a->end) {
            uint64_t start = address > a->start ? address : a->start;
            uint64_t end = address + size < a->end ? address + size : a->end;
            error = shared_write(a->shared, (a->offset + start - a->start) / PAGE_SIZE,
                                 (a->offset + end - a->start) / PAGE_SIZE);
        }
    return error;
}

// ── Le tas ──
int memory_start_heap(struct address_space *m, uint64_t start)
{
    if (start >= STACK_START)
        return ERROR_NOT_PROGRAM;
    m->heap_start = m->heap_end = start;
    return memory_add(m, start, start, MEMORY_READ | MEMORY_WRITE, "[heap]");
}

uint64_t memory_set_heap_end(struct address_space *m, uint64_t end)
{
    struct area *heap = m->areas;
    while (heap && !(heap->fixed && heap->start == m->heap_start))
        heap = heap->next;
    if (!heap || end < m->heap_start || end > m->heap_start + HEAP_LIMIT)
        return m->heap_end;
    uint64_t limit = (end + PAGE_SIZE - 1) / PAGE_SIZE * PAGE_SIZE, old = heap->end;
    if (heap->next && limit > heap->next->start)
        return m->heap_end;
    uint64_t flags = spin_lock(&areas_lock);
    heap->end = limit;                  // les pages viendront quand il s'en servira
    spin_unlock(&areas_lock, flags);
    if (limit < old)
        m->pages -= vmm_clear(m->tables, limit, old);
    return m->heap_end = end;
}

int memory_list(const struct address_space *m, char *text, int size)
{
    int n = 0;
    uint64_t flags = spin_lock(&areas_lock);
    for (const struct area *a = m->areas; a && n < size - 1; a = a->next)
        if (a->start < a->end)
            n += format_text(text + n, size - n, "%012lx-%012lx %s%s%s%s %8lu kB  %s\n", a->start,
                             a->end, a->rights & MEMORY_READ ? "r" : "-",
                             a->rights & MEMORY_WRITE ? "w" : "-",
                             a->rights & MEMORY_EXECUTE ? "x" : "-", a->shared ? "s" : "p",
                             (a->end - a->start) / 1024, a->name);
    spin_unlock(&areas_lock, flags);
    return n;
}
