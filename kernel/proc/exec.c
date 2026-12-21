// kernel/proc/exec.c : charger un programme
//
// Un fichier ELF dit quels morceaux copier, à quelles adresses et avec quels
// droits. C'est le même format que le noyau lui-même, que le chargeur lit aussi
// (boot/elf.c). Ici, le fichier vient d'un programme : on ne lui fait pas confiance.
#include "fs/rights.h"
#include "lib/memory.h"
#include "lib/string.h"
#include "mm/vmm.h"
#include "proc/process.h"

struct elf_header {
    uint8_t magic[4], class, order, version, rest[9];
    uint16_t type, machine;
    uint32_t version2;
    uint64_t entry, segments, sections;
    uint32_t flags;
    uint16_t header_size, segment_size, segment_count;
    uint16_t section_size, section_count, names;
};
_Static_assert(sizeof(struct elf_header) == 64, "elf_header: wrong size");

struct elf_segment {
    uint32_t type, flags;
    uint64_t offset, address, physical, file_size, memory_size, align;
};
#define TYPE_PROGRAM     2              // à une adresse fixe
#define MACHINE_X86_64   62
#define SEGMENT_LOAD     1
#define SEGMENT_EXECUTE  1
#define SEGMENT_WRITE    2
#define MAX_SEGMENTS     16

static int read_exactly(struct node *n, void *to, uint64_t offset, uint64_t size)
{
    int64_t got = n->operations->read(n, to, offset, size);
    return got < 0 ? (int)got : (uint64_t)got == size ? 0 : ERROR_NOT_PROGRAM;
}

// Un morceau à charger : une zone, et tout de suite les pages dont le contenu est dans
// le fichier. Les autres valent zéro, et viendront quand le programme s'en servira.
static int load_segment(struct node *n, struct image *image, const struct elf_segment *s)
{
    struct address_space *m = &image->memory;
    int rights = MEMORY_READ | (s->flags & SEGMENT_WRITE ? MEMORY_WRITE : 0)
               | (s->flags & SEGMENT_EXECUTE ? MEMORY_EXECUTE : 0);
    if (s->address < USER_START || s->address >= STACK_START
        || s->memory_size > STACK_START - s->address || s->file_size > s->memory_size
        || s->offset + s->file_size < s->offset
        || (rights & MEMORY_WRITE && rights & MEMORY_EXECUTE))      // jamais les deux
        return ERROR_NOT_PROGRAM;

    uint64_t start = s->address / PAGE_SIZE * PAGE_SIZE;
    uint64_t end = s->address + s->memory_size, file_end = s->address + s->file_size;
    // Échoue si deux morceaux sont dans la même page
    int error = memory_add(m, start, (end + PAGE_SIZE - 1) / PAGE_SIZE * PAGE_SIZE, rights,
                           rights & MEMORY_EXECUTE ? "code"
                           : rights & MEMORY_WRITE ? "data" : "constants");
    for (uint64_t page = start; page < file_end && !error; page += PAGE_SIZE) {
        uint64_t phys;
        error = memory_load_page(m, page, &phys);
        if (error)
            break;
        uint64_t from = page > s->address ? page : s->address;
        uint64_t to = page + PAGE_SIZE < file_end ? page + PAGE_SIZE : file_end;
        error = read_exactly(n, (uint8_t *)phys_to_virt(phys) + from % PAGE_SIZE,
                             s->offset + (from - s->address), to - from);
    }
    return error;
}

static int load_file(struct node *n, struct image *image)
{
    struct elf_header h;
    struct elf_segment segments[MAX_SEGMENTS];
    uint64_t heap_start = 0;
    int error = read_exactly(n, &h, 0, sizeof(h));
    if (error)
        return error;
    if (!memory_equal(h.magic, "\177ELF", 4) || h.class != 2 || h.order != 1
        || h.type != TYPE_PROGRAM || h.machine != MACHINE_X86_64
        || h.segment_size != sizeof(segments[0]) || h.segment_count > MAX_SEGMENTS)
        return ERROR_NOT_PROGRAM;
    error = read_exactly(n, segments, h.segments, h.segment_count * sizeof(segments[0]));
    for (int i = 0; i < h.segment_count && !error; i++) {
        const struct elf_segment *s = &segments[i];
        if (s->type != SEGMENT_LOAD || !s->memory_size)
            continue;
        error = load_segment(n, image, s);
        if (!error && s->address + s->memory_size > heap_start)
            heap_start = s->address + s->memory_size;
    }
    if (error)
        return error;
    // Sysret échoue dans le noyau si l'adresse est impossible : elle doit être à nous
    if (!memory_allows(&image->memory, h.entry, MEMORY_READ))
        return ERROR_NOT_PROGRAM;
    image->entry = h.entry;
    if ((error = memory_add(&image->memory, STACK_START, USER_END, MEMORY_READ | MEMORY_WRITE,
                            "[stack]")))
        return error;
    return memory_start_heap(&image->memory,
                             (heap_start + PAGE_SIZE - 1) / PAGE_SIZE * PAGE_SIZE);
}

// Le haut de la pile, tel que le programme le trouve (comme sous Linux) :
//   argc | argv[0] ... argv[argc-1] | 0 | envp[0] ... | 0 | 0 0 | les textes
static int build_stack(const struct arguments *a, struct image *image)
{
    uint64_t tables = image->memory.tables;
    uint64_t text = (USER_END - a->size) & ~15ull;
    uint64_t numbers = 1 + (uint64_t)a->count + 1 + (uint64_t)a->environment_count + 1 + 2;
    uint64_t stack = (text - numbers * 8) & ~15ull;     // exigé au départ

    int error = 0;
    for (uint64_t page = stack / PAGE_SIZE * PAGE_SIZE, phys; page < USER_END && !error;
         page += PAGE_SIZE)
        error = memory_load_page(&image->memory, page, &phys);
    uint64_t at = stack, value = (uint64_t)a->count;
    if (!error)
        error = space_write(tables, at, &value, 8);
    const char *t = a->text;
    for (int i = 0; i < a->count + a->environment_count && !error; i++) {
        at += i == a->count ? 16 : 8;                   // sauter le 0 après argv
        value = text + (uint64_t)(t - a->text);
        error = space_write(tables, at, &value, 8);
        t += string_length(t) + 1;
    }
    image->stack = stack;
    return error ? error : space_write(tables, text, a->text, a->size);
}

int image_load(const char *path, const struct arguments *a, struct image *image)
{
    struct node *n;
    int error = vfs_find(path, &n);
    if (error)
        return error;
    *image = (struct image){ .set_uid = KEEP_OWNER, .set_gid = KEEP_OWNER };
    struct file_info info;
    vfs_node_info(n, &info);
    if (info.mode & MODE_SET_USER)
        image->set_uid = info.uid;
    if (info.mode & MODE_SET_GROUP)
        image->set_gid = info.gid;
    if (n->type != NODE_FILE || !n->operations->read)
        error = n->type == NODE_DIRECTORY ? ERROR_IS_DIRECTORY : ERROR_NOT_PROGRAM;
    else if (!(error = rights_check(n, RIGHT_EXECUTE))
             && !(error = memory_new(&image->memory)))
        error = load_file(n, image);
    node_put(n);
    if (!error)
        error = build_stack(a, image);
    if (error)
        memory_free(&image->memory);
    return error;
}
