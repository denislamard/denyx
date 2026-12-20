// boot/efi.h : les définitions UEFI dont le chargeur a besoin, et rien d'autre
//
// Le firmware nous donne des TABLES de pointeurs de fonctions. C'est la
// position dans la table qui désigne la fonction : l'ordre des champs est
// donc imposé par la spécification UEFI. Un service pas utilisé reste un
// « void * », juste pour garder les décalages justes.
#ifndef EFI_H
#define EFI_H

#include <stddef.h>
#include <stdint.h>

typedef uint64_t UINTN;         // entier de la taille d'un registre
typedef uint64_t EFI_STATUS;    // 0 = succès, bit 63 à 1 = erreur
typedef void    *EFI_HANDLE;    // « ticket » opaque donné par le firmware
typedef void    *EFI_EVENT;
typedef uint16_t CHAR16;        // UEFI écrit ses textes en 16 bits : u"..."

#define EFI_SUCCESS          0
#define EFI_ERR(n)           (1ull << 63 | (n))
#define EFI_LOAD_ERROR       EFI_ERR(1)
#define EFI_UNSUPPORTED      EFI_ERR(3)
#define EFI_BUFFER_TOO_SMALL EFI_ERR(5)
#define EFI_ERROR(s)         (((s) >> 63) != 0)

// Un GUID : numéro de 128 bits qui nomme un protocole ou une table
typedef struct {
    uint32_t a;
    uint16_t b, c;
    uint8_t  d[8];
} EFI_GUID;

// En-tête commun à toutes les tables
typedef struct {
    uint64_t Signature;
    uint32_t Revision, HeaderSize, CRC32, Reserved;
} EFI_TABLE_HEADER;

// ── Console texte du firmware ──
typedef struct EFI_TEXT_OUTPUT {
    void *Reset;
    EFI_STATUS (*OutputString)(struct EFI_TEXT_OUTPUT *This, const CHAR16 *Text);
    void *TestString, *QueryMode, *SetMode, *SetAttribute;
    EFI_STATUS (*ClearScreen)(struct EFI_TEXT_OUTPUT *This);
    void *SetCursorPosition, *EnableCursor, *Mode;
} EFI_TEXT_OUTPUT;

typedef struct {
    uint16_t ScanCode;
    CHAR16 UnicodeChar;
} EFI_INPUT_KEY;

typedef struct EFI_TEXT_INPUT {
    EFI_STATUS (*Reset)(struct EFI_TEXT_INPUT *This, uint8_t Extended);
    EFI_STATUS (*ReadKeyStroke)(struct EFI_TEXT_INPUT *This, EFI_INPUT_KEY *Key);
    EFI_EVENT WaitForKey;
} EFI_TEXT_INPUT;

// ── Mémoire ──
enum {
    EfiReservedMemoryType, EfiLoaderCode, EfiLoaderData, EfiBootServicesCode,
    EfiBootServicesData, EfiRuntimeServicesCode, EfiRuntimeServicesData,
    EfiConventionalMemory, EfiUnusableMemory, EfiACPIReclaimMemory,
    EfiACPIMemoryNVS,
};

typedef struct {
    uint32_t Type;
    uint64_t PhysicalStart;
    uint64_t VirtualStart;
    uint64_t NumberOfPages;     // pages de 4 Ko
    uint64_t Attribute;
} EFI_MEMORY_DESCRIPTOR;

enum { AllocateAnyPages };

// ── Services de démarrage : disponibles jusqu'à ExitBootServices ──
typedef struct {
    EFI_TABLE_HEADER Hdr;
    void *RaiseTPL, *RestoreTPL;
    EFI_STATUS (*AllocatePages)(int Type, int MemoryType, UINTN Pages, uint64_t *Memory);
    void *FreePages;
    EFI_STATUS (*GetMemoryMap)(UINTN *MapSize, void *Map, UINTN *MapKey,
                               UINTN *DescriptorSize, uint32_t *DescriptorVersion);
    EFI_STATUS (*AllocatePool)(int MemoryType, UINTN Size, void **Buffer);
    EFI_STATUS (*FreePool)(void *Buffer);
    void *CreateEvent, *SetTimer;
    EFI_STATUS (*WaitForEvent)(UINTN Count, EFI_EVENT *Events, UINTN *Index);
    void *SignalEvent, *CloseEvent, *CheckEvent;
    void *InstallProtocolInterface, *ReinstallProtocolInterface, *UninstallProtocolInterface;
    EFI_STATUS (*HandleProtocol)(EFI_HANDLE Handle, const EFI_GUID *Protocol, void **Interface);
    void *Reserved, *RegisterProtocolNotify, *LocateHandle, *LocateDevicePath;
    void *InstallConfigurationTable;
    void *LoadImage, *StartImage;
    EFI_STATUS (*Exit)(EFI_HANDLE Image, EFI_STATUS Status, UINTN DataSize, CHAR16 *Data);
    void *UnloadImage;
    EFI_STATUS (*ExitBootServices)(EFI_HANDLE Image, UINTN MapKey);
    void *GetNextMonotonicCount, *Stall;
    EFI_STATUS (*SetWatchdogTimer)(UINTN Seconds, uint64_t Code, UINTN DataSize, const CHAR16 *Data);
    void *ConnectController, *DisconnectController;
    void *OpenProtocol, *CloseProtocol, *OpenProtocolInformation;
    void *ProtocolsPerHandle, *LocateHandleBuffer;
    EFI_STATUS (*LocateProtocol)(const EFI_GUID *Protocol, void *Registration, void **Interface);
    // (la table continue : on ajoutera la suite au besoin)
} EFI_BOOT_SERVICES;

// Tables « de configuration » : le firmware y annonce ACPI, SMBIOS...
typedef struct {
    EFI_GUID VendorGuid;
    void *VendorTable;
} EFI_CONFIGURATION_TABLE;

// La table système : le point d'entrée vers tout le reste
typedef struct {
    EFI_TABLE_HEADER Hdr;
    const CHAR16 *FirmwareVendor;
    uint32_t FirmwareRevision;
    EFI_HANDLE ConsoleInHandle;
    EFI_TEXT_INPUT *ConIn;
    EFI_HANDLE ConsoleOutHandle;
    EFI_TEXT_OUTPUT *ConOut;
    EFI_HANDLE StandardErrorHandle;
    EFI_TEXT_OUTPUT *StdErr;
    void *RuntimeServices;
    EFI_BOOT_SERVICES *BootServices;
    UINTN NumberOfTableEntries;
    EFI_CONFIGURATION_TABLE *ConfigurationTable;
} EFI_SYSTEM_TABLE;

// ── Protocole « image chargée » : d'où vient notre propre programme ──
typedef struct {
    uint32_t Revision;
    EFI_HANDLE ParentHandle;
    EFI_SYSTEM_TABLE *SystemTable;
    EFI_HANDLE DeviceHandle;    // la partition d'où vient BOOTX64.EFI
} EFI_LOADED_IMAGE;

// ── Fichiers de la partition EFI ──
#define EFI_FILE_MODE_READ 1

typedef struct EFI_FILE {
    uint64_t Revision;
    EFI_STATUS (*Open)(struct EFI_FILE *This, struct EFI_FILE **New,
                       const CHAR16 *Name, uint64_t Mode, uint64_t Attributes);
    EFI_STATUS (*Close)(struct EFI_FILE *This);
    void *Delete;
    EFI_STATUS (*Read)(struct EFI_FILE *This, UINTN *Size, void *Buffer);
    void *Write;
    EFI_STATUS (*GetPosition)(struct EFI_FILE *This, uint64_t *Position);
    EFI_STATUS (*SetPosition)(struct EFI_FILE *This, uint64_t Position);
} EFI_FILE;

typedef struct EFI_FILE_SYSTEM {
    uint64_t Revision;
    EFI_STATUS (*OpenVolume)(struct EFI_FILE_SYSTEM *This, EFI_FILE **Root);
} EFI_FILE_SYSTEM;

// ── Écran graphique (GOP, Graphics Output Protocol) ──
enum { PixelRedGreenBlueReserved, PixelBlueGreenRedReserved, PixelBitMask, PixelBltOnly };

typedef struct {
    uint32_t Version;
    uint32_t HorizontalResolution, VerticalResolution;
    uint32_t PixelFormat;
    uint32_t RedMask, GreenMask, BlueMask, ReservedMask;
    uint32_t PixelsPerScanLine;
} EFI_GOP_MODE_INFO;

typedef struct {
    uint32_t MaxMode, Mode;
    EFI_GOP_MODE_INFO *Info;
    UINTN SizeOfInfo;
    uint64_t FrameBufferBase;
    UINTN FrameBufferSize;
} EFI_GOP_MODE;

typedef struct {
    void *QueryMode, *SetMode, *Blt;
    EFI_GOP_MODE *Mode;
} EFI_GOP;

// Si un décalage est faux, la compilation s'arrête ici plutôt que de planter
// au démarrage (valeurs tirées de la spécification, en 64 bits).
#define CHECK_OFFSET(type, field, n) \
    _Static_assert(offsetof(type, field) == (n), #type "." #field " is misplaced")
CHECK_OFFSET(EFI_SYSTEM_TABLE, ConIn, 48);
CHECK_OFFSET(EFI_SYSTEM_TABLE, ConOut, 64);
CHECK_OFFSET(EFI_SYSTEM_TABLE, BootServices, 96);
CHECK_OFFSET(EFI_SYSTEM_TABLE, ConfigurationTable, 112);
CHECK_OFFSET(EFI_BOOT_SERVICES, AllocatePages, 40);
CHECK_OFFSET(EFI_BOOT_SERVICES, GetMemoryMap, 56);
CHECK_OFFSET(EFI_BOOT_SERVICES, AllocatePool, 64);
CHECK_OFFSET(EFI_BOOT_SERVICES, WaitForEvent, 96);
CHECK_OFFSET(EFI_BOOT_SERVICES, HandleProtocol, 152);
CHECK_OFFSET(EFI_BOOT_SERVICES, Exit, 216);
CHECK_OFFSET(EFI_BOOT_SERVICES, ExitBootServices, 232);
CHECK_OFFSET(EFI_BOOT_SERVICES, SetWatchdogTimer, 256);
CHECK_OFFSET(EFI_BOOT_SERVICES, LocateProtocol, 320);
CHECK_OFFSET(EFI_LOADED_IMAGE, DeviceHandle, 24);
CHECK_OFFSET(EFI_FILE, Read, 32);
CHECK_OFFSET(EFI_FILE, SetPosition, 56);
CHECK_OFFSET(EFI_GOP_MODE, FrameBufferBase, 24);
CHECK_OFFSET(EFI_MEMORY_DESCRIPTOR, NumberOfPages, 24);

#endif
