// file : dit ce qu'est un fichier d'après son contenu, pas d'après son nom
//   -b    sans le nom devant          -    lit l'entrée (wget -O - ... | file -)
//
// Presque tous les formats commencent par quelques octets convenus, leur « nombre
// magique » : 7f 'E' 'L' 'F' pour un programme, 89 'P' 'N' 'G' pour une image... On lit
// donc le début du fichier, puis on cherche dans cet ordre :
//   1. ce que le système de fichiers sait déjà : un dossier, un périphérique, un tube ;
//   2. un nombre magique sûr (la table `magics`) ;
//   3. du texte : ASCII, UTF-8... et lequel (un script, du C, un certificat) ;
//   4. un nombre magique moins sûr, qu'un texte pourrait imiter (« BM », « MZ ») ;
//   5. sinon : « data », des octets dont on ne sait rien.
// Les mots affichés sont ceux de la commande file de Linux.
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <sys/stat.h>
#include <denyx/text.h>

static uint8_t bytes[65536 + 1];    // le début du fichier, et un 0 pour finir un texte
static size_t length;               // combien d'octets on en a lus
static int whole;                   // 1 si le fichier y tient tout entier

static char description[512];

// Ajoute à la description, comme printf
__attribute__((format(printf, 1, 2))) static void add(const char *format, ...)
{
    size_t used = strlen(description);
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(description + used, sizeof(description) - used, format, arguments);
    va_end(arguments);
}

// Un nombre de `size` octets. Deux façons de le ranger existent : l'octet de poids
// faible d'abord (« little-endian », LSB : les PC), ou celui de poids fort (« big-endian »,
// MSB : le réseau, les PNG, les JPEG).
static uint64_t number(const uint8_t *at, int size, int big_endian)
{
    uint64_t value = 0;
    for (int i = 0; i < size; i++)
        value |= (uint64_t)at[i] << 8 * (big_endian ? size - 1 - i : i);
    return value;
}

// Les mêmes, à cet endroit du début du fichier : le (little-endian) et be (big-endian)
static unsigned le(size_t at, int size)
{
    return (unsigned)number(bytes + at, size, 0);
}

static unsigned be(size_t at, int size)
{
    return (unsigned)number(bytes + at, size, 1);
}

// Lit `size` octets à l'endroit `offset` du fichier, dans un bloc à rendre avec free.
// Souvent ils sont déjà dans bytes. Sinon il faut se déplacer dans le fichier, ce qu'un
// tube ne permet pas : on renvoie alors 0, et la description sera moins complète.
static uint8_t *load(int fd, uint64_t offset, uint64_t size)
{
    if (!size || size > 8 << 20 || offset > INT64_MAX - size)
        return 0;
    uint8_t *block = malloc(size);
    if (!block)
        return 0;
    if (offset + size <= length) {
        memcpy(block, bytes + offset, size);
        return block;
    }
    size_t done = 0;
    ssize_t n = lseek(fd, (off_t)offset, SEEK_SET) < 0 ? -1 : 1;
    while (n > 0 && done < size)
        if ((n = read(fd, block + done, size - done)) > 0)
            done += (size_t)n;
    if (done == size)
        return block;
    free(block);
    return 0;
}

// ---------------------------------------------------------------------------------
// ELF : les programmes de denyx et de Linux, leurs .o et leurs bibliothèques
//
// Le fichier commence par un en-tête, qui dit où trouver deux tables :
//   - les « en-têtes de programme » : ce que le noyau doit charger en mémoire ;
//   - les « en-têtes de section » : le détail pour l'éditeur de liens et le débogueur.
// Tout existe en deux tailles, 32 et 64 bits : `wide` choisit les bons emplacements.
// ---------------------------------------------------------------------------------

enum {
    ET_REL = 1, ET_EXEC = 2, ET_DYN = 3, ET_CORE = 4,       // le type du fichier
    PT_DYNAMIC = 2, PT_INTERP = 3,                          // des en-têtes de programme
    SHT_SYMTAB = 2,                                         // une section : les symboles
    DT_FLAGS_1 = 0x6ffffffb, DF_1_PIE = 0x08000000,
};

static const char *machine_name(unsigned machine)
{
    static char other[24];
    switch (machine) {
    case 3:   return "Intel 80386";
    case 8:   return "MIPS";
    case 20:  return "PowerPC";
    case 40:  return "ARM";
    case 62:  return "x86-64";
    case 183: return "ARM aarch64";
    case 243: return "RISC-V";
    }
    snprintf(other, sizeof(other), "machine %u", machine);
    return other;
}

static int describe_elf(int fd)
{
    int wide = bytes[4] == 2, big = bytes[5] == 2;
    if (length < (wide ? 64 : 52) || bytes[4] < 1 || bytes[4] > 2 || bytes[5] < 1 || bytes[5] > 2) {
        add("ELF, unknown class");
        return 1;
    }
    unsigned type = (unsigned)number(bytes + 16, 2, big);
    unsigned machine = (unsigned)number(bytes + 18, 2, big);
    uint64_t program_offset = number(bytes + (wide ? 32 : 28), wide ? 8 : 4, big);
    uint64_t section_offset = number(bytes + (wide ? 40 : 32), wide ? 8 : 4, big);
    unsigned program_size = (unsigned)number(bytes + (wide ? 54 : 42), 2, big);
    unsigned program_count = (unsigned)number(bytes + (wide ? 56 : 44), 2, big);
    unsigned section_size = (unsigned)number(bytes + (wide ? 58 : 46), 2, big);
    unsigned section_count = (unsigned)number(bytes + (wide ? 60 : 48), 2, big);
    unsigned names_index = (unsigned)number(bytes + (wide ? 62 : 50), 2, big);

    // Les en-têtes de programme. PT_INTERP nomme le programme qui chargera les
    // bibliothèques partagées (ld-linux sous Linux) : denyx ne sait pas le faire, il lui
    // faut un programme « statically linked ». PT_DYNAMIC est la liste de ce qu'il faut à
    // ce chargeur, et dit aussi si le fichier est un programme qui accepte n'importe quelle
    // adresse (« pie ») ou une bibliothèque partagée : les deux ont le type ET_DYN.
    int dynamic = 0, pie = 0;
    char interpreter[128] = "";
    uint8_t *programs = 0;
    if (program_count && program_size >= (wide ? 56u : 32u))
        programs = load(fd, program_offset, (uint64_t)program_count * program_size);
    int tables = programs || !program_count;    // 0 : la table est hors de portée
    for (unsigned i = 0; programs && i < program_count; i++) {
        const uint8_t *p = programs + (size_t)i * program_size;
        unsigned kind = (unsigned)number(p, 4, big);
        uint64_t offset = number(p + (wide ? 8 : 4), wide ? 8 : 4, big);
        uint64_t size = number(p + (wide ? 32 : 16), wide ? 8 : 4, big);
        uint8_t *content = kind == PT_INTERP || kind == PT_DYNAMIC ? load(fd, offset, size) : 0;
        if (kind == PT_INTERP && content)
            snprintf(interpreter, sizeof(interpreter), "%.*s", (int)(size < 120 ? size : 120),
                     content);
        if (kind == PT_DYNAMIC) {
            dynamic = 1;
            size_t entry = wide ? 16 : 8;       // un numéro et une valeur
            for (size_t at = 0; content && at + entry <= size; at += entry)
                if (number(content + at, (int)entry / 2, big) == DT_FLAGS_1)
                    pie = (number(content + at + entry / 2, (int)entry / 2, big) & DF_1_PIE) != 0;
        }
        free(content);
    }
    free(programs);

    add("ELF %s %s %s, %s", wide ? "64-bit" : "32-bit", big ? "MSB" : "LSB",
        type == ET_REL ? "relocatable" : type == ET_EXEC ? "executable"
        : type == ET_DYN ? (pie ? "pie executable" : "shared object")
        : type == ET_CORE ? "core file" : "unknown type", machine_name(machine));
    if ((type == ET_EXEC || type == ET_DYN) && tables) {
        if (interpreter[0])
            add(", dynamically linked, interpreter %s", interpreter);
        else if (dynamic)
            add(pie ? ", static-pie linked" : ", dynamically linked");
        else
            add(", statically linked");
    }

    // Les sections. La table des symboles donne le nom de chaque fonction : utile pour
    // déboguer, inutile pour lancer le programme. « ld -s » l'enlève (« stripped »).
    // Le nom d'une section est un endroit dans la section numéro names_index.
    if (type == ET_CORE)
        return 1;
    if (!section_count) {
        add(", no section header");
        return 1;
    }
    uint8_t *sections = section_size >= (wide ? 64u : 40u)
                      ? load(fd, section_offset, (uint64_t)section_count * section_size) : 0;
    if (!sections)
        return 1;
    uint8_t *names = 0;
    uint64_t names_size = 0;
    if (names_index < section_count) {
        const uint8_t *s = sections + (size_t)names_index * section_size;
        names_size = number(s + (wide ? 32 : 20), wide ? 8 : 4, big);
        names = load(fd, number(s + (wide ? 24 : 16), wide ? 8 : 4, big), names_size);
    }
    int symbols = 0, debug = 0;
    for (unsigned i = 0; i < section_count; i++) {
        const uint8_t *s = sections + (size_t)i * section_size;
        uint64_t name = number(s, 4, big);
        symbols |= number(s + 4, 4, big) == SHT_SYMTAB;
        if (names && name < names_size && names_size - name >= 12)
            debug |= !memcmp(names + name, ".debug_info", 12);
    }
    free(names);
    free(sections);
    add("%s, %s", debug ? ", with debug_info" : "", symbols ? "not stripped" : "stripped");
    return 1;
}

// ---------------------------------------------------------------------------------
// Les autres formats qu'on sait décrire un peu. Chaque fonction renvoie 0 si, tout
// compte fait, ce n'est pas ce format.
// ---------------------------------------------------------------------------------

// PE : les programmes de Windows, et ceux du firmware UEFI comme le chargeur de denyx
// (BOOTX64.EFI). Un vieil en-tête MS-DOS, « MZ », dit à l'octet 0x3c où est le vrai.
static int describe_pe(int fd)
{
    (void)fd;
    if (length < 0x40)
        return 0;
    size_t at = le(0x3c, 4);
    if (at + 24 + 70 > length || memcmp(bytes + at, "PE\0\0", 4)) {
        add("MS-DOS executable");
        return 1;
    }
    unsigned machine = le(at + 4, 2), flags = le(at + 22, 2);
    unsigned format = le(at + 24, 2), subsystem = le(at + 24 + 68, 2);
    add("%s executable (%s%s), %s", format == 0x20b ? "PE32+" : "PE32",
        flags & 0x2000 ? "DLL, " : "",
        subsystem == 10 ? "EFI application" : subsystem == 11 ? "EFI boot service driver"
        : subsystem == 12 ? "EFI runtime driver" : subsystem == 3 ? "console" : "GUI",
        machine == 0x8664 ? "x86-64" : machine == 0x14c ? "Intel 80386"
        : machine == 0xaa64 ? "ARM aarch64" : "other machine");
    return 1;
}

static int describe_png(int fd)
{
    static const char *const colors[] = { "grayscale", 0, "RGB", "colormap", "gray+alpha", 0,
                                          "RGBA" };
    (void)fd;
    if (length < 29)
        return 1;
    unsigned color = bytes[25];
    add(", %u x %u, %u-bit", be(16, 4), be(20, 4), bytes[24]);
    if (color < 7 && colors[color])
        add("%s%s", color == 3 ? " " : "/color ", colors[color]);
    add(", %sinterlaced", bytes[28] ? "" : "non-");
    return 1;
}

static int describe_gif(int fd)
{
    (void)fd;
    if (length < 10 || (bytes[4] != '7' && bytes[4] != '9') || bytes[5] != 'a')
        return 0;
    add("GIF image data, version 8%ca, %u x %u", bytes[4], le(6, 2), le(8, 2));
    return 1;
}

// Un JPEG est une suite de morceaux : ff, un numéro, puis la taille du morceau. La taille de
// l'image est dans celui dont le numéro va de c0 à cf (sauf c4, c8 et cc).
static int describe_jpeg(int fd)
{
    (void)fd;
    for (size_t at = 2; at + 9 <= length && bytes[at] == 0xff; ) {
        unsigned mark = bytes[at + 1];
        if (mark == 0xff)                       // du remplissage
            at++;
        else if (mark == 0x01 || (mark >= 0xd0 && mark <= 0xd7))
            at += 2;                            // les morceaux sans taille
        else if (mark >= 0xc0 && mark <= 0xcf && mark != 0xc4 && mark != 0xc8 && mark != 0xcc) {
            add(", %u x %u", be(at + 7, 2), be(at + 5, 2));
            break;
        } else if (mark == 0xd9 || mark == 0xda)
            break;                              // la fin, ou les points de l'image
        else
            at += 2 + be(at + 2, 2);
    }
    return 1;
}

static int describe_bmp(int fd)
{
    (void)fd;
    unsigned header = length >= 30 ? le(14, 4) : 0;
    if ((header != 40 && header != 52 && header != 56 && header != 108 && header != 124)
        || le(6, 4))
        return 0;
    add("PC bitmap, %u x %u x %u", le(18, 4), le(22, 4), le(28, 2));
    return 1;
}

static int describe_riff(int fd)
{
    (void)fd;
    if (length < 12)
        return 1;
    const uint8_t *kind = bytes + 8;
    add("%s", !memcmp(kind, "WAVE", 4) ? ", WAVE audio" : !memcmp(kind, "WEBP", 4) ? ", Web/P image"
            : !memcmp(kind, "AVI ", 4) ? ", AVI video" : "");
    return 1;
}

static int describe_pdf(int fd)
{
    (void)fd;
    add(", version %.3s", bytes + 5);
    return 1;
}

static int describe_bzip2(int fd)
{
    (void)fd;
    return length > 4 && bytes[3] >= '1' && bytes[3] <= '9';
}

// Le premier secteur d'un disque finit par 55 aa. Le suivant peut commencer une table de
// partitions GPT, comme sur la clé de denyx.
static int describe_disk(int fd)
{
    (void)fd;
    if (length >= 520 && !memcmp(bytes + 512, "EFI PART", 8))
        add(", GPT partition table");
    return 1;
}

// offset, bytes, size : les octets attendus, et où. name : ce qu'on affiche. more, s'il y
// en a une : la fonction qui complète la description, ou qui refuse (elle renvoie 0).
// late : à n'essayer qu'après le texte, car un texte peut commencer par ces octets-là.
// Pour connaître un format de plus, il suffit d'une ligne.
static const struct magic {
    size_t offset;
    const char *bytes;
    size_t size;
    const char *name;
    int (*more)(int fd);
    int late;
} magics[] = {
    // Les programmes
    { 0,    "\x7f" "ELF", 4, "", describe_elf, 0 },
    // Les archives et les fichiers compressés
    { 0,    "!<arch>\n", 8, "current ar archive", 0, 0 },         // libc.a : des .o ensemble
    { 257,  "ustar", 5, "POSIX tar archive", 0, 0 },
    { 0,    "\x1f\x8b", 2, "gzip compressed data", 0, 0 },
    { 0,    "\xfd" "7zXZ\0", 6, "XZ compressed data", 0, 0 },
    { 0,    "\x28\xb5\x2f\xfd", 4, "Zstandard compressed data", 0, 0 },
    { 0,    "PK\3\4", 4, "Zip archive data", 0, 0 },
    { 0,    "PK\5\6", 4, "Zip archive data (empty)", 0, 0 },
    { 0,    "7z\xbc\xaf\x27\x1c", 6, "7-zip archive data", 0, 0 },
    // Les images
    { 0,    "\x89PNG\r\n\x1a\n", 8, "PNG image data", describe_png, 0 },
    { 0,    "\xff\xd8\xff", 3, "JPEG image data", describe_jpeg, 0 },
    { 0,    "GIF8", 4, "", describe_gif, 0 },
    { 0,    "II*\0", 4, "TIFF image data, little-endian", 0, 0 },
    { 0,    "MM\0*", 4, "TIFF image data, big-endian", 0, 0 },
    { 0,    "\0\0\1\0", 4, "MS Windows icon resource", 0, 0 },
    { 0,    "\x72\xb5\x4a\x86", 4, "Linux/i386 PC Screen Font v2 data", 0, 0 },
    // Le son, la vidéo, les documents
    { 0,    "RIFF", 4, "RIFF (little-endian) data", describe_riff, 0 },
    { 4,    "ftyp", 4, "ISO Media (MP4, MOV, HEIC...)", 0, 0 },
    { 0,    "\x1a\x45\xdf\xa3", 4, "Matroska or WebM data", 0, 0 },
    { 0,    "%PDF-", 5, "PDF document", describe_pdf, 0 },
    { 0,    "SQLite format 3", 16, "SQLite 3.x database", 0, 0 },
    { 0,    "\xff\xfe", 2, "Unicode text, UTF-16, little-endian", 0, 0 },
    { 0,    "\xfe\xff", 2, "Unicode text, UTF-16, big-endian", 0, 0 },
    // Après le texte
    { 0,    "MZ", 2, "", describe_pe, 1 },
    { 0,    "BM", 2, "", describe_bmp, 1 },
    { 0,    "BZh", 3, "bzip2 compressed data", describe_bzip2, 1 },
    { 0,    "ID3", 3, "Audio file with ID3 (MP3)", 0, 1 },
    { 0,    "OggS", 4, "Ogg data", 0, 1 },
    { 0,    "fLaC", 4, "FLAC audio", 0, 1 },
    { 1080, "\x53\xef", 2, "Linux ext2, ext3 or ext4 filesystem data", 0, 1 },
    { 510,  "\x55\xaa", 2, "DOS/MBR boot sector", describe_disk, 1 },
};

static int find_magic(int fd, int late)
{
    for (size_t i = 0; i < sizeof(magics) / sizeof(magics[0]); i++) {
        const struct magic *m = &magics[i];
        if (m->late != late || m->offset + m->size > length
            || memcmp(bytes + m->offset, m->bytes, m->size))
            continue;
        size_t before = strlen(description);
        add("%s", m->name);
        if (!m->more || m->more(fd))
            return 1;
        description[before] = 0;        // refusé : on cherche plus loin
    }
    return 0;
}

// ---------------------------------------------------------------------------------
// Le texte
// ---------------------------------------------------------------------------------

// Combien d'octets prend le caractère UTF-8 qui commence ici ; 0 si ce n'en est pas un.
// Le premier octet annonce la longueur (110xxxxx : 2, 1110xxxx : 3, 11110xxx : 4), les
// suivants sont tous de la forme 10xxxxxx. Un caractère coupé par la fin de ce qu'on a
// lu est accepté quand le fichier continue.
static size_t utf8_size(const uint8_t *s, size_t left)
{
    size_t size = s[0] >= 0xf5 ? 0 : s[0] >= 0xf0 ? 4 : s[0] >= 0xe0 ? 3 : s[0] >= 0xc2 ? 2 : 0;
    if (!size)
        return 0;
    for (size_t i = 1; i < size; i++) {
        if (i == left)
            return whole ? 0 : left;
        if ((s[i] & 0xc0) != 0x80)
            return 0;
    }
    // Interdits : une forme plus longue que nécessaire, les numéros réservés à l'UTF-16
    // (d800 à dfff), et ce qui dépasse 10ffff, le dernier caractère possible
    if ((s[0] == 0xe0 && s[1] < 0xa0) || (s[0] == 0xed && s[1] >= 0xa0)
        || (s[0] == 0xf0 && s[1] < 0x90) || (s[0] == 0xf4 && s[1] >= 0x90))
        return 0;
    return size;
}

// Le programme nommé par la première ligne d'un script : « #!/bin/sh »
static void describe_script(const char *text)
{
    char program[64] = "";
    const char *name = program;
    for (int pass = 0; pass < 2; pass++) {
        text += strspn(text, " \t");
        size_t size = strcspn(text, " \t\r\n");
        snprintf(program, sizeof(program), "%.*s", (int)(size < 60 ? size : 60), text);
        text += size;
        name = base_name(program);
        if (strcmp(name, "env"))            // « #!/usr/bin/env python3 » : le mot suivant
            break;
    }
    if (!strcmp(name, "sh") || !strcmp(name, "dash") || !strcmp(name, "ash")
        || !strcmp(name, "ksh"))
        add("POSIX shell script");
    else if (!strcmp(name, "bash"))
        add("Bourne-Again shell script");
    else if (!strncmp(name, "python", 6))
        add("Python script");
    else if (!strncmp(name, "lua", 3))
        add("Lua script");
    else if (!strcmp(name, "perl"))
        add("Perl script");
    else
        add("a %s script", program[0] ? program : "?");
}

// Du C : une ligne qui commence par #include, #define... ou par la fonction main
static int looks_like_c(const char *text)
{
    static const char *const starts[] = { "#include", "#define", "#ifndef", "#ifdef", "#pragma",
                                          "int main(" };
    for (const char *line = text; line; line = strchr(line, '\n'), line += line != 0)
        for (size_t i = 0; i < sizeof(starts) / sizeof(starts[0]); i++) {
            size_t size = strlen(starts[i]);
            if (strncmp(line, starts[i], size))
                continue;
            // « #include <stdio.h> » oui, « #included » non
            if (line[0] != '#' || (line[size] && strchr(" \t<\"", line[size])))
                return 1;
        }
    return 0;
}

// Un texte n'a pas d'octet de commande, sauf la tabulation, la fin de ligne et quelques
// autres. Il reste à savoir comment sont écrites ses lettres accentuées : en UTF-8, ou à
// l'ancienne, sur un octet (ISO-8859). Sans aucune, c'est de l'ASCII.
static int describe_text(void)
{
    int bom = length >= 3 && !memcmp(bytes, "\xef\xbb\xbf", 3);    // une marque de Windows
    const uint8_t *s = bytes + 3 * bom;
    size_t size = length - 3 * (size_t)bom;
    int high = 0, latin = 1, utf8 = 1, escapes = 0;
    size_t lines = 0, windows_lines = 0;
    for (size_t i = 0; i < size; i++) {
        uint8_t c = s[i];
        if (c == '\n') {
            lines++;
            windows_lines += i && s[i - 1] == '\r';     // la fin de ligne de Windows : \r\n
        } else if (c == 0x1b)
            escapes = 1;                                // les couleurs, par exemple
        else if (c == 0x7f || (c < ' ' && c != '\t' && c != '\r' && c != '\f' && c != '\b'))
            return 0;
        else if (c >= 0x80) {
            high = 1;
            latin &= c >= 0xa0;
        }
    }
    for (size_t i = 0; high && utf8 && i < size; ) {
        size_t n = s[i] < 0x80 ? 1 : utf8_size(s + i, size - i);
        utf8 = n != 0;
        i += n;
    }
    if (high && !utf8 && !latin)
        return 0;

    // Quel texte ? bytes finit par un 0 et n'en contient pas d'autre : strstr y est sûr.
    const char *text = (const char *)s;
    const char *start = text + strspn(text, " \t\r\n");
    int script = !strncmp(text, "#!", 2);
    size_t before = strlen(description);
    if (script)
        describe_script(text + 2);
    else if (!strncmp(start, "<?xml", 5) || !strncmp(start, "<svg", 4))
        add(strstr(start, "<svg") ? "SVG Scalable Vector Graphics image" : "XML document");
    else if (!strncasecmp(start, "<!doctype html", 14) || !strncasecmp(start, "<html", 5))
        add("HTML document");
    else if (!strncmp(text, "-----BEGIN ", 11))
        add(!strncmp(text + 11, "CERTIFICATE", 11) ? "PEM certificate" : "PEM data");
    else if (looks_like_c(text))
        add("C source");
    add("%s%s%s text%s", description[before] ? ", " : "",
        bom || (high && utf8) ? "UTF-8" : high ? "ISO-8859" : "ASCII", bom ? " (with BOM)" : "",
        script ? " executable" : "");
    if (!lines)
        add(", with no line terminators");
    else if (windows_lines)
        add(", with CRLF%s line terminators", windows_lines == lines ? "" : ", LF");
    if (escapes)
        add(", with escape sequences");
    return 1;
}

// ---------------------------------------------------------------------------------

// Le nom affiché devant la description, et sa largeur en caractères (pas en octets :
// « été » en prend 5 en UTF-8)
static const char *shown(const char *path)
{
    return strcmp(path, "-") ? path : "input";
}

static int width_of(const char *s)
{
    int width = 0;
    while (*s) {
        next_character(&s);
        width++;
    }
    return width;
}

// Remplit description. Renvoie 0, ou 1 après avoir affiché une erreur.
static int describe(const char *path)
{
    int input = !strcmp(path, "-");
    struct stat info = { 0 };
    description[0] = 0;
    if (!input && stat(path, &info) < 0)
        return complain("file", path, errno);
    // Lire un périphérique pourrait ne jamais finir : la console attend qu'on tape
    const char *known = S_ISDIR(info.st_mode) ? "directory" : S_ISCHR(info.st_mode) ? "device"
                      : S_ISFIFO(info.st_mode) ? "pipe" : S_ISSOCK(info.st_mode) ? "socket" : 0;
    if (known) {
        add("%s", known);
        return 0;
    }
    int fd = input ? 0 : open(path, O_RDONLY);
    if (fd < 0)
        return complain("file", path, errno);
    ssize_t n = 1;
    length = 0;
    while (n > 0 && length < sizeof(bytes) - 1)
        if ((n = read(fd, bytes + length, sizeof(bytes) - 1 - length)) > 0)
            length += (size_t)n;
    whole = n == 0;
    bytes[length] = 0;
    if (n < 0) {
        int error = errno;
        if (!input)
            close(fd);
        return complain("file", shown(path), error);
    }
    // st_size n'est pas fiable partout : les fichiers de /proc annoncent 0
    if (!length)
        add("empty");
    else {
        add("%s%s%s", info.st_mode & S_ISUID ? "setuid " : "",
            info.st_mode & S_ISGID ? "setgid " : "", info.st_mode & S_ISVTX ? "sticky " : "");
        if (!find_magic(fd, 0) && !describe_text() && !find_magic(fd, 1))
            add("data");
    }
    if (!input)
        close(fd);
    return 0;
}

int main(int argc, char **argv)
{
    int option, brief = 0, wrong = 0, result = 0;
    while ((option = getopt(argc, argv, "b")) != -1) {
        wrong |= option == '?';
        brief = 1;
    }
    if (wrong || optind >= argc) {
        fprintf(stderr, "usage: file [-b] FILE...\n"
                        "       -b: without the name   -: reads the input\n");
        return 2;
    }
    // Les descriptions s'alignent après le nom le plus long
    int widest = 0;
    for (int i = optind; i < argc; i++)
        widest = width_of(shown(argv[i])) > widest ? width_of(shown(argv[i])) : widest;
    for (int i = optind; i < argc; i++) {
        if (describe(argv[i])) {
            result = 1;
            continue;
        }
        if (!brief)
            printf("%s:%*s", shown(argv[i]), widest - width_of(shown(argv[i])) + 1, "");
        printf("%s\n", description);
    }
    return result;
}
