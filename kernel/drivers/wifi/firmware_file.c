// kernel/drivers/wifi/firmware_file.c : charger en mémoire un fichier de /lib/firmware
#include "drivers/wifi/firmware_file.h"
#include "fs/errors.h"
#include "fs/vfs.h"
#include "mm/pmm.h"
#include "mm/vmm.h"

#define MAX_FILE_SIZE   (16ull << 20)       // les vrais font moins de 3 Mo

const char *firmware_file_load(struct firmware_file *file, const char *path)
{
    struct node *n;
    file->data = 0;
    file->size = file->pages = 0;
    int error = vfs_find(path, &n);
    if (error)
        return error_text(error);
    const char *problem = 0;
    if (n->type != NODE_FILE || !n->operations->read)
        problem = "not a file";
    else if (n->size == 0 || n->size > MAX_FILE_SIZE)
        problem = "unexpected file size";
    if (!problem) {
        file->size = n->size;
        file->pages = (file->size + PAGE_SIZE - 1) / PAGE_SIZE;
        uint64_t memory = pmm_alloc(file->pages);
        if (!memory)
            problem = "out of memory";
        else
            file->data = phys_to_virt(memory);
    }
    for (uint64_t done = 0; !problem && done < file->size;) {
        int64_t got = n->operations->read(n, file->data + done, done, file->size - done);
        if (got < 0)
            problem = error_text((int)got);
        else if (got == 0)
            problem = "file shorter than announced";
        else
            done += (uint64_t)got;
    }
    node_put(n);
    if (problem)
        firmware_file_unload(file);
    return problem;
}

void firmware_file_unload(struct firmware_file *file)
{
    if (file->data)
        pmm_free(virt_to_phys(file->data), file->pages);
    file->data = 0;
}
