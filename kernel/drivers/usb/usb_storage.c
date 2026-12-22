// kernel/drivers/usb/usb_storage.c : les clés et disques USB
//
// Une clé USB comprend les mêmes commandes que les disques SCSI des années 80,
// emballées dans un protocole très simple, « Bulk-Only Transport » :
//   1. on envoie une fiche de 31 octets (CBW) qui contient la commande
//   2. on reçoit ou on envoie les données
//   3. on reçoit une fiche de 13 octets (CSW) : réussi ou non
//
// L'écriture n'est donnée qu'à kernel/block, qui la réserve aux partitions
// DENYX-ROOT : voir block_set_write.
#include "drivers/usb/usb_storage.h"
#include "arch/x86_64/timer.h"
#include "block/block.h"
#include "drivers/usb/xhci.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "mm/heap.h"
#include "mm/pmm.h"
#include "mm/vmm.h"

#define CBW_SIGNATURE   0x43425355u     // « USBC »
#define CSW_SIGNATURE   0x53425355u     // « USBS »
#define CBW_SIZE        31
#define CSW_SIZE        13

// Au plus 32 Ko à la fois. Un transfert ne doit pas passer une limite de 64 Ko :
// on demande donc deux fois trop de mémoire, pour y choisir un morceau aligné.
#define CHUNK           32768u
#define BUFFER_PAGES    (2 * CHUNK / PAGE_SIZE)

#define READY_SECONDS   8               // au plus, pour être prêt

enum { IN = 0, OUT = 1 };               // les canaux, rangés ainsi par usb.c

// Commandes SCSI. Leurs nombres sont écrits le plus gros octet d'abord.
#define TEST_UNIT_READY 0x00
#define REQUEST_SENSE   0x03
#define INQUIRY         0x12
#define READ_CAPACITY   0x25
#define READ_10         0x28
#define WRITE_10        0x2A
#define SYNCHRONIZE     0x35            // vide le cache du disque
#define READ_16         0x88
#define WRITE_16        0x8A
#define READ_CAPACITY_16 0x9E

// Pourquoi une commande a échoué (« sense »)
#define SENSE_NOT_READY 2
#define SENSE_ATTENTION 6               // il s'est passé quelque chose : réessayer
#define SENSE_PROTECTED 7               // protégé contre l'écriture
#define NO_MEDIUM       0x3A

struct usb_storage {
    struct usb_device *device;          // 0 = débranché
    struct xhci *controller;
    struct block_device *disk;
    int interface;
    uint32_t tag;                       // numéro de la commande en cours
    uint64_t memory, buffer;            // adresses physiques
    uint8_t sense, sense_code;
};

enum request_kind { READ, WRITE, FLUSH };

struct disk_request {
    struct usb_storage *storage;
    enum request_kind kind;
    uint64_t first;
    uint32_t count;
    uint8_t *buffer;                    // seulement lu si on écrit sur le disque
    int error;
};

static uint32_t read_big32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void write_big32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (24 - 8 * i));
}

// Remet le protocole à zéro quand les deux côtés ne sont plus d'accord
static int reset(struct usb_storage *s)
{
    usb_request(s->device, 0x21, 0xFF, 0, (uint16_t)s->interface, 0);
    usb_clear_halt(s->device, IN);
    usb_clear_halt(s->device, OUT);
    return ERROR_IO;
}

// Exécute une commande, et transfère `length` octets de s->buffer dans le sens
// demandé. Renvoie le nombre d'octets transférés, ou une erreur.
static int transfer(struct usb_storage *s, const uint8_t *command, int size, int way,
                    uint32_t length)
{
    struct usb_device *d = s->device;
    uint32_t *sheet = (uint32_t *)d->data;
    uint64_t sheet_phys = virt_to_phys(d->data);

    memset(sheet, 0, CBW_SIZE);
    sheet[0] = CBW_SIGNATURE;
    sheet[1] = ++s->tag;
    sheet[2] = length;
    d->data[12] = way == IN ? 0x80 : 0;
    d->data[14] = (uint8_t)size;
    memcpy(d->data + 15, command, (size_t)size);
    if (usb_bulk(d, OUT, sheet_phys, CBW_SIZE) != CBW_SIZE)
        return reset(s);

    int moved = 0;
    if (length) {
        moved = usb_bulk(d, way, s->buffer, length);
        if (moved < 0) {
            if (d->transfer_code != CODE_STALL)
                return reset(s);
            usb_clear_halt(d, way);     // il refuse, et dira pourquoi dans la fiche
            moved = 0;
        }
    }
    int n = usb_bulk(d, IN, sheet_phys, CSW_SIZE);
    if (n < 0 && d->transfer_code == CODE_STALL) {
        usb_clear_halt(d, IN);
        n = usb_bulk(d, IN, sheet_phys, CSW_SIZE);
    }
    if (n != CSW_SIZE || sheet[0] != CSW_SIGNATURE || sheet[1] != s->tag || d->data[12] > 1)
        return reset(s);
    if (d->data[12])
        return ERROR_IO;
    uint32_t missing = sheet[2];
    if (missing > length)
        return ERROR_IO;
    return moved < (int)(length - missing) ? moved : (int)(length - missing);
}

// Le cas le plus courant : une commande qui reçoit une réponse
static int run_command(struct usb_storage *s, const uint8_t *command, int size, uint32_t length)
{
    return transfer(s, command, size, IN, length);
}

// Après un échec, demande au disque ce qui n'allait pas
static void read_sense(struct usb_storage *s)
{
    static const uint8_t command[6] = { REQUEST_SENSE, 0, 0, 0, 18, 0 };
    const uint8_t *answer = phys_to_virt(s->buffer);
    s->sense = s->sense_code = 0;
    if (run_command(s, command, 6, 18) >= 13) {
        s->sense = answer[2] & 15;
        s->sense_code = answer[12];
    }
}

static int move_chunk(struct usb_storage *s, int writing, uint64_t first, uint32_t count,
                      uint8_t *buffer)
{
    uint32_t bytes = count * s->disk->block_size;
    uint8_t command[16] = { writing ? WRITE_10 : READ_10 };
    int size = 10;
    if (first + count > 0xFFFFFFFF) {   // au-delà de 2 To
        command[0] = writing ? WRITE_16 : READ_16;
        write_big32(command + 2, (uint32_t)(first >> 32));
        write_big32(command + 6, (uint32_t)first);
        write_big32(command + 10, count);
        size = 16;
    } else {
        write_big32(command + 2, (uint32_t)first);
        command[7] = (uint8_t)(count >> 8);
        command[8] = (uint8_t)count;
    }
    for (int attempt = 0; attempt < 3; attempt++) {
        // À chaque essai, car read_sense se sert aussi de s->buffer
        if (writing)
            memcpy(phys_to_virt(s->buffer), buffer, bytes);
        if (transfer(s, command, size, writing ? OUT : IN, bytes) == (int)bytes) {
            if (!writing)
                memcpy(buffer, phys_to_virt(s->buffer), bytes);
            return 0;
        }
        if (s->controller->problem)
            break;
        read_sense(s);
    }
    return s->sense == SENSE_PROTECTED ? ERROR_READ_ONLY : ERROR_IO;
}

// Exécutée par le thread du contrôleur, le seul à pouvoir s'en servir
static void serve_request(void *argument)
{
    struct disk_request *r = argument;
    struct usb_storage *s = r->storage;
    r->error = s->device ? 0 : ERROR_NO_DEVICE;
    if (r->kind == FLUSH) {
        // Beaucoup de clés refusent cette commande, car elles n'ont pas de cache
        static const uint8_t command[10] = { SYNCHRONIZE };
        if (!r->error && transfer(s, command, 10, OUT, 0) < 0 && s->controller->problem)
            r->error = ERROR_IO;
        return;
    }
    while (r->count && !r->error) {
        uint32_t block = s->disk->block_size, count = CHUNK / block;
        if (count > r->count)
            count = r->count;
        r->error = move_chunk(s, r->kind == WRITE, r->first, count, r->buffer);
        r->first += count;
        r->count -= count;
        r->buffer += count * block;
    }
}

static int request(struct block_device *b, enum request_kind kind, uint64_t first,
                   uint32_t count, void *buffer)
{
    struct usb_storage *s = b->data;
    if (first > b->block_count || count > b->block_count - first)
        return ERROR_INVALID;
    struct disk_request r = { .storage = s, .kind = kind, .first = first, .count = count,
                              .buffer = buffer };
    usb_run(s->controller, serve_request, &r);
    return r.error;
}

static int storage_read(struct block_device *b, uint64_t first, uint32_t count, void *buffer)
{
    return request(b, READ, first, count, buffer);
}

static int storage_write(struct block_device *b, uint64_t first, uint32_t count,
                         const void *buffer)
{
    return request(b, WRITE, first, count, (void *)buffer);
}

static int storage_flush(struct block_device *b)
{
    return request(b, FLUSH, 0, 0, 0);
}

static void storage_release(struct block_device *b)
{
    struct usb_storage *s = b->data;
    pmm_free(s->memory, BUFFER_PAGES);
    kfree(s);
}

static int fail(struct usb_device *d, const char *problem, int code)
{
    d->problem = problem;
    d->problem_code = code;
    return 0;
}

// Un disque met parfois un moment à être prêt. Un lecteur de cartes vide ne le
// sera jamais.
static int wait_ready(struct usb_storage *s)
{
    static const uint8_t command[6] = { TEST_UNIT_READY };
    uint64_t end = timer_ticks() + READY_SECONDS * TIMER_HZ;
    while (timer_ticks() < end && !s->controller->problem) {
        if (run_command(s, command, 6, 0) >= 0)
            return 1;
        read_sense(s);
        if (s->sense == SENSE_NOT_READY && s->sense_code == NO_MEDIUM)
            return 0;
        if (s->sense != SENSE_ATTENTION)
            thread_sleep_ms(100);
    }
    return 0;
}

static int read_capacity(struct usb_storage *s)
{
    static const uint8_t command[10] = { READ_CAPACITY };
    static const uint8_t command16[16] = { READ_CAPACITY_16, 0x10, [13] = 32 };
    const uint8_t *answer = phys_to_virt(s->buffer);
    int tries = 0;
    while (run_command(s, command, 10, 8) != 8) {
        if (++tries == 5 || s->controller->problem)
            return 0;
        read_sense(s);                  // et l'erreur passagère est oubliée
        thread_sleep_ms(100);
    }
    uint64_t last = read_big32(answer);
    uint32_t size = read_big32(answer + 4);
    if (last == 0xFFFFFFFF) {           // trop grand pour 32 bits
        if (run_command(s, command16, 16, 32) < 12)
            return 0;
        last = (uint64_t)read_big32(answer) << 32 | read_big32(answer + 4);
        size = read_big32(answer + 8);
    }
    if (last >> 48 || size < 512 || size > 4096 || size & (size - 1))
        return 0;
    s->disk->block_count = last + 1;
    s->disk->block_size = size;
    return 1;
}

// Le fabricant (8 caractères) et le modèle (16), complétés par des espaces
static void read_model(struct usb_storage *s)
{
    static const uint8_t command[6] = { INQUIRY, 0, 0, 0, 36, 0 };
    const uint8_t *answer = phys_to_virt(s->buffer);
    char *out = s->disk->label;
    if (run_command(s, command, 6, 36) < 32)
        return;
    int n = 0;
    for (int i = 8; i < 32; i++) {
        char c = answer[i] >= ' ' && answer[i] < 127 ? (char)answer[i] : ' ';
        if (c != ' ' || (n && out[n - 1] != ' '))       // une seule espace de suite
            out[n++] = c;
    }
    while (n && out[n - 1] == ' ')
        n--;
    out[n] = 0;
}

int usb_storage_start(struct usb_device *d, int interface)
{
    struct usb_storage *s = kmalloc(sizeof(*s));
    struct block_device *disk = block_new();
    uint64_t memory = pmm_alloc(BUFFER_PAGES);
    if (!s || !disk || !memory) {
        kfree(s);
        kfree(disk);
        if (memory)
            pmm_free(memory, BUFFER_PAGES);
        return fail(d, "out of memory", 0);
    }
    memset(s, 0, sizeof(*s));
    s->device = d;
    s->controller = d->controller;
    s->interface = interface;
    s->memory = memory;
    s->buffer = (memory + CHUNK - 1) / CHUNK * CHUNK;
    s->disk = disk;
    disk->data = s;
    disk->read = storage_read;
    disk->release = storage_release;
    block_set_write(disk, storage_write, storage_flush);

    read_model(s);
    const char *problem = !wait_ready(s) ? "no medium, or not ready"
                        : !read_capacity(s) ? "does not give its size"
                        : block_add(disk, "usb") ? "cannot be added to /dev" : 0;
    if (problem) {
        int code = s->sense << 8 | s->sense_code;
        node_put(&disk->node);          // rend aussi s, par storage_release
        return fail(d, problem, code);
    }
    d->storage = s;
    return 1;
}

void usb_storage_stop(struct usb_device *d)
{
    if (!d->storage)
        return;
    struct block_device *disk = d->storage->disk;
    d->storage->device = 0;             // les prochaines lectures échoueront
    d->storage = 0;
    block_remove(disk);
}

const char *usb_storage_name(const struct usb_storage *s)
{
    return s->disk->name;
}
