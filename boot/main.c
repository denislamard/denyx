// boot/main.c : le chargeur UEFI de denyx (BOOTX64.EFI)
//
// À l'allumage, le firmware UEFI cherche sur la partition EFI (en FAT) le
// fichier \EFI\BOOT\BOOTX64.EFI, le charge en mémoire et appelle efi_main.
// À ce moment le processeur est DÉJÀ en 64 bits.
//
// Notre travail : utiliser les services du firmware pour tout préparer, puis
// le congédier et donner la machine au noyau.
#include "loader.h"
#include "version.h"

#define KERNEL_PATH u"\\DENYX\\KERNEL.ELF"
#define STACK_PAGES 16                     // 64 Ko
#define SIZE_4G     (4ull << 30)

EFI_HANDLE image;
EFI_SYSTEM_TABLE *st;
EFI_BOOT_SERVICES *bs;

// handle : identifie notre programme auprès du firmware
// systab : la table système, par laquelle on accède à tous les services
EFI_STATUS efi_main(EFI_HANDLE handle, EFI_SYSTEM_TABLE *systab)
{
    image = handle;
    st = systab;
    bs = st->BootServices;

    // Le firmware redémarre la machine si un chargeur ne rend pas la main au
    // bout de 5 minutes. 0 = désactiver ce chien de garde.
    bs->SetWatchdogTimer(0, 0, 0, NULL);

    st->ConOut->ClearScreen(st->ConOut);
    print(u"denyx " DENYX_VERSION u": UEFI loader\r\nfirmware: ");
    print(st->FirmwareVendor);
    print(u"\r\n");

    struct boot_info *bi = (struct boot_info *)alloc_pages(1);
    bi->magic = BOOTINFO_MAGIC;

    // 1. Ce que le noyau doit savoir de la machine
    find_screen(bi);
    find_acpi(bi);

    // 2. Les tables de pages : toute la RAM, et au moins les 4 premiers Go,
    //    où se trouvent aussi les registres du matériel (APIC...). L'écran
    //    peut être bien plus haut : on l'ajoute à part.
    uint64_t end = end_of_ram();
    init_paging();
    map_identity(0, end > SIZE_4G ? end : SIZE_4G);
    if (bi->format != PIXEL_NONE)
        map_identity(bi->screen, bi->screen + (uint64_t)bi->pitch * bi->height);

    // 3. Le noyau : lu sur la partition EFI, puis placé en mémoire
    uint64_t size;
    uint8_t *elf = read_file(KERNEL_PATH, &size);
    uint64_t entry = load_kernel(elf, size, bi);
    bs->FreePool(elf);
    print(u"kernel:   ");
    print_size(size);
    print(u" read, loaded at ");
    print_hex(bi->kernel_phys);
    print(u", entry ");
    print_hex(entry);
    print(u"\r\n");

    // 4. Une pile pour le noyau. Elle descend : on donne son sommet.
    uint64_t stack = alloc_pages(STACK_PAGES) + STACK_PAGES * PAGE_SIZE;

    // 5. Adieu firmware, bonjour noyau
    print(u"Leaving the firmware, jumping to the kernel.\r\n");
    exit_firmware(bi);
    jump_to_kernel(entry, bi, stack);
}
