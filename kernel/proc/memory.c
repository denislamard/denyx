// kernel/proc/memory.c : la mémoire d'un programme, vue du noyau
#include "lib/memory.h"
#include "mm/vmm.h"
#include "proc/process.h"

int user_check(uint64_t address, uint64_t size, int writing)
{
    if (address > USER_END || size > USER_END - address)
        return ERROR_BAD_ADDRESS;
    struct address_space *m = &process_current()->memory;
    uint64_t end = address + size;
    int error = 0;
    for (uint64_t page = address / PAGE_SIZE * PAGE_SIZE; page < end && !error; page += PAGE_SIZE)
        error = memory_touch(m, page, writing ? MEMORY_WRITE : MEMORY_READ);
    return error;
}

// Copie page par page : elles ne se suivent pas en mémoire physique
static int copy(uint64_t space, uint64_t address, uint8_t *data, uint64_t size, int writing)
{
    while (size > 0) {
        int rights;
        uint64_t phys = vmm_find(space, address, &rights), skip = address % PAGE_SIZE;
        uint64_t n = PAGE_SIZE - skip < size ? PAGE_SIZE - skip : size;
        if (!phys)
            return ERROR_BAD_ADDRESS;
        uint8_t *there = (uint8_t *)phys_to_virt(phys) + skip;
        memcpy(writing ? there : data, writing ? data : there, n);
        address += n;
        data += n;
        size -= n;
    }
    return 0;
}

int space_write(uint64_t space, uint64_t address, const void *from, uint64_t size)
{
    return copy(space, address, (uint8_t *)from, size, 1);
}

int user_read(void *to, uint64_t address, uint64_t size)
{
    int error = user_check(address, size, 0);
    return error ? error : copy(process_current()->memory.tables, address, to, size, 0);
}

int user_write(uint64_t address, const void *from, uint64_t size)
{
    int error = user_check(address, size, 1);
    return error ? error : space_write(process_current()->memory.tables, address, from, size);
}

int64_t user_read_text(char *to, uint64_t address, uint64_t size)
{
    for (uint64_t done = 0; done < size;) {
        // Jusqu'au bout de la page : la suivante n'existe peut-être pas, et le
        // texte finit peut-être avant
        uint64_t n = PAGE_SIZE - (address + done) % PAGE_SIZE;
        if (n > size - done)
            n = size - done;
        int error = user_read(to + done, address + done, n);
        if (error)
            return error;
        for (; n > 0; n--, done++)
            if (!to[done])
                return (int64_t)done;
    }
    return ERROR_NAME_TOO_LONG;
}
