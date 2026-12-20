// boot/file.c : lire un fichier de la partition EFI
//
// Le firmware sait lire la FAT à notre place. Il faut remonter la chaîne :
//   notre image -> la partition d'où elle vient -> son système de fichiers
//   -> le dossier racine -> le fichier
#include "loader.h"

static const EFI_GUID guid_image =
    { 0x5B1B31A1, 0x9562, 0x11D2, { 0x8E, 0x3F, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B } };
static const EFI_GUID guid_fs =
    { 0x964E5B22, 0x6459, 0x11D2, { 0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B } };

void *read_file(const CHAR16 *path, uint64_t *size)
{
    EFI_LOADED_IMAGE *self;
    EFI_FILE_SYSTEM *fs;
    EFI_FILE *root, *f;
    EFI_STATUS s;

    if (EFI_ERROR(s = bs->HandleProtocol(image, &guid_image, (void **)&self)))
        fail(u"loaded image not found", s);
    if (EFI_ERROR(s = bs->HandleProtocol(self->DeviceHandle, &guid_fs, (void **)&fs)))
        fail(u"file system not found", s);
    if (EFI_ERROR(s = fs->OpenVolume(fs, &root)))
        fail(u"cannot read the EFI partition", s);
    if (EFI_ERROR(s = root->Open(root, &f, path, EFI_FILE_MODE_READ, 0))) {
        print(u"\r\nrequested file: ");
        print(path);
        fail(u"file not found on the EFI partition", s);
    }

    // La taille : aller tout au bout (position « -1 ») et demander où on est
    if (EFI_ERROR(s = f->SetPosition(f, ~0ull)) || EFI_ERROR(s = f->GetPosition(f, size))
            || EFI_ERROR(s = f->SetPosition(f, 0)))
        fail(u"cannot get the file size", s);

    uint8_t *buffer;
    if (EFI_ERROR(s = bs->AllocatePool(EfiLoaderData, *size, (void **)&buffer)))
        fail(u"no memory for the file", s);

    // Read peut rendre moins que demandé : on insiste jusqu'au bout
    for (uint64_t done = 0; done < *size; ) {
        UINTN n = *size - done;
        if (EFI_ERROR(s = f->Read(f, &n, buffer + done)) || n == 0)
            fail(u"cannot read the file", s);
        done += n;
    }
    f->Close(f);
    root->Close(root);
    return buffer;
}
