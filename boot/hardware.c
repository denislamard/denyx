// boot/hardware.c : l'écran et les tables ACPI
#include "loader.h"

static const EFI_GUID guid_gop =
    { 0x9042A9DE, 0x23DC, 0x4A38, { 0x96, 0xFB, 0x7A, 0xDE, 0xD0, 0x80, 0x51, 0x6A } };
static const EFI_GUID guid_acpi2 =
    { 0x8868E871, 0xE4F1, 0x11D3, { 0xBC, 0x22, 0x00, 0x80, 0xC7, 0x3C, 0x88, 0x81 } };
static const EFI_GUID guid_acpi1 =
    { 0xEB9D2D30, 0x2D88, 0x11D3, { 0x9A, 0x16, 0x00, 0x90, 0x27, 0x3F, 0xC1, 0x4D } };

// GOP donne l'adresse du « framebuffer » : une zone de mémoire où chaque
// groupe de 4 octets est un pixel. Écrire dedans, c'est dessiner, et cela
// marche encore après le départ du firmware. On garde la résolution déjà
// choisie par le firmware, en général celle de l'écran.
void find_screen(struct boot_info *bi)
{
    EFI_GOP *gop;
    if (EFI_ERROR(bs->LocateProtocol(&guid_gop, NULL, (void **)&gop))
            || !gop->Mode || !gop->Mode->Info) {
        print(u"screen:   none\r\n");
        return;
    }
    EFI_GOP_MODE_INFO *m = gop->Mode->Info;
    if (m->PixelFormat == PixelBlueGreenRedReserved)
        bi->format = PIXEL_BGRX;
    else if (m->PixelFormat == PixelRedGreenBlueReserved)
        bi->format = PIXEL_RGBX;
    else {                      // pas de framebuffer simple à 4 octets connus
        print(u"screen:   unsupported pixel format\r\n");
        return;
    }
    bi->screen = gop->Mode->FrameBufferBase;
    bi->width = m->HorizontalResolution;
    bi->height = m->VerticalResolution;
    bi->pitch = m->PixelsPerScanLine * 4;   // peut dépasser width * 4
    print(u"screen:   ");
    print_dec(bi->width);
    print(u"x");
    print_dec(bi->height);
    print(u" at ");
    print_hex(bi->screen);
    print(u"\r\n");
}

static int same_guid(const EFI_GUID *x, const EFI_GUID *y)
{
    const uint64_t *a = (const void *)x, *b = (const void *)y;
    return a[0] == b[0] && a[1] == b[1];
}

// Le RSDP est la racine des tables ACPI, qui décrivent le matériel (nombre de
// processeurs, interruptions, extinction...). On préfère la version 2.
void find_acpi(struct boot_info *bi)
{
    for (UINTN i = 0; i < st->NumberOfTableEntries; i++) {
        EFI_CONFIGURATION_TABLE *t = &st->ConfigurationTable[i];
        if (same_guid(&t->VendorGuid, &guid_acpi2)) {
            bi->rsdp = (uint64_t)t->VendorTable;
            break;
        }
        if (same_guid(&t->VendorGuid, &guid_acpi1))
            bi->rsdp = (uint64_t)t->VendorTable;
    }
    print(u"ACPI:     RSDP at ");
    print_hex(bi->rsdp);
    print(u"\r\n");
}
