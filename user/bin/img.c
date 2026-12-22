// img : affiche des images dans le terminal : img photo.png dessin.jpg
//
// Formats : PNG, JPEG, BMP et GIF (sa première image). Une image plus grande que l'écran
// est réduite pour y tenir. Elle est dessinée en vrais pixels, dans un cadre qui porte
// son nom, et défile ensuite avec le texte.
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <denyx/system.h>
#include <denyx/text.h>

// Le décodage est celui de stb_image : tout son code est compilé ici, avec ce fichier.
// Les réglages sont expliqués dans user/lib/stb/LISEZMOI.md.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#define STBI_NO_STDIO
#define STBI_NO_THREAD_LOCALS
#define STBI_FAILURE_USERMSG
#include <stb_image.h>

#define GRAY   "\033[0;90m"
#define BOLD   "\033[0;1m"
#define NORMAL "\033[0m"

static int columns, rows;               // l'écran, en cases
static int cell_width, cell_height;     // une case, en pixels

// Un pixel : rouge, vert, bleu, et l'opacité (0 = transparent, 255 = opaque)
#define BYTES 4

static int fail(const char *path, const char *reason)
{
    fprintf(stderr, "img: %s: %s\n", path, reason);
    return 1;
}

// Tout le fichier en mémoire. 0 en cas d'échec, avec errno.
static uint8_t *read_file(const char *path, size_t *size)
{
    struct stat s;
    uint8_t *bytes = 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return 0;
    if (fstat(fd, &s) < 0)
        ;
    else if (S_ISDIR(s.st_mode))
        errno = EISDIR;
    else if (s.st_size >= INT32_MAX)            // stb_image compte sur 32 bits
        errno = ENOMEM;
    else if ((bytes = malloc((size_t)s.st_size + 1))) {
        ssize_t n = 1;
        for (*size = 0; n > 0 && *size < (size_t)s.st_size; *size += n > 0 ? (size_t)n : 0)
            n = read(fd, bytes + *size, (size_t)s.st_size - *size);
        if (n < 0) {
            free(bytes);
            bytes = 0;
        }
    }
    int error = errno;
    close(fd);
    errno = error;
    return bytes;
}

// Une image en partie transparente est posée sur du noir, le fond de la console :
// chaque couleur est assombrie selon l'opacité du pixel
static void put_on_black(uint8_t *pixels, long count)
{
    for (uint8_t *p = pixels; p < pixels + count * BYTES; p += BYTES)
        for (int c = 0; c < 3 && p[3] < 255; c++)
            p[c] = (uint8_t)(p[c] * p[3] / 255);
}

// Réduit une rangée de `from` pixels à `to` pixels. Un pixel d'arrivée recouvre
// from / to pixels de départ, par exemple 2,5 : il prend leur moyenne, où un pixel
// recouvert à moitié compte pour moitié. C'est ce qui garde l'image nette, là où
// prendre un pixel sur deux ferait des escaliers.
// `step` : les octets d'un pixel au suivant, pour suivre une ligne ou une colonne.
static void shrink(const uint8_t *in, int from, long step_in, uint8_t *out, int to, long step_out)
{
    double ratio = (double)from / to;
    for (int i = 0; i < to; i++, out += step_out) {
        double start = i * ratio, end = start + ratio, sum[3] = { 0, 0, 0 };
        for (int s = (int)start; s < from && s < end; s++) {
            double part = (s + 1 < end ? s + 1 : end) - (s > start ? s : start);
            for (int c = 0; c < 3; c++)
                sum[c] += part * in[s * step_in + c];
        }
        for (int c = 0; c < 3; c++)
            out[c] = (uint8_t)(sum[c] / ratio + 0.5);
    }
}

// Réduit l'image pour qu'elle tienne dans max_width × max_height, sans la déformer.
// Les lignes d'abord, les colonnes ensuite. Renvoie les nouveaux pixels, ou les mêmes
// si elle tenait déjà ; 0 s'il manque de la mémoire. Rend l'ancienne image.
static uint8_t *fit(uint8_t *pixels, int *width, int *height, int max_width, int max_height)
{
    int w = *width, h = *height;
    if (w <= max_width && h <= max_height)
        return pixels;
    // Laquelle des deux limites est atteinte la première ?
    if ((long)w * max_height > (long)h * max_width) {
        *width = max_width;
        *height = (int)((long)h * max_width / w);
    } else {
        *height = max_height;
        *width = (int)((long)w * max_height / h);
    }
    if (*width < 1)
        *width = 1;
    if (*height < 1)
        *height = 1;

    uint8_t *narrow = malloc((size_t)*width * (size_t)h * BYTES);
    for (int y = 0; narrow && y < h; y++)
        shrink(pixels + (long)y * w * BYTES, w, BYTES, narrow + (long)y * *width * BYTES,
               *width, BYTES);
    free(pixels);
    uint8_t *small = narrow ? malloc((size_t)*width * (size_t)*height * BYTES) : 0;
    for (int x = 0; small && x < *width; x++)
        shrink(narrow + x * BYTES, h, (long)*width * BYTES, small + x * BYTES, *height,
               (long)*width * BYTES);
    free(narrow);
    return small;
}

static int cells(const char *text)      // la place d'un texte à l'écran
{
    int n = 0;
    while (*text) {
        next_character(&text);
        n++;
    }
    return n;
}

static void repeat(const char *text, int times)
{
    while (times-- > 0)
        fputs(text, stdout);
}

// Le cadre, vide, puis l'image dedans. Écrire le cadre d'abord fait défiler l'écran s'il
// le faut : il ne reste qu'à remonter le curseur jusqu'à la place de l'image.
//   ┌─ photo.png ─ 4000×3000 (25%) ───┐
//   │                                 │
//   └─────────────────────────────────┘
static int draw(const char *path, const uint8_t *pixels, int width, int height, const char *note)
{
    int image_columns = (width + cell_width - 1) / cell_width;
    int image_rows = (height + cell_height - 1) / cell_height;
    const char *name = base_name(path), *end = name;

    // Le titre : le nom et la note, ou le nom seul, coupé s'il le faut
    int most = columns - 2, name_cells = cells(name), note_cells = cells(note);
    if (name_cells + note_cells + 7 > most)
        note = 0;
    if (name_cells + 4 > most)
        name_cells = most - 4;
    for (int i = 0; i < name_cells; i++)
        next_character(&end);
    int title_cells = name_cells + (note ? note_cells + 7 : 4);
    int inside = image_columns > title_cells ? image_columns : title_cells;

    printf(GRAY "┌─ " BOLD "%.*s" GRAY " ─", (int)(end - name), name);
    if (note)
        printf(" %s ─", note);
    repeat("─", inside - title_cells);
    printf("┐" NORMAL "\n");
    for (int i = 0; i < image_rows; i++)
        printf(GRAY "│" NORMAL "%*s" GRAY "│" NORMAL "\n", inside, "");
    printf(GRAY "└");
    repeat("─", inside);
    printf("┘" NORMAL "\n");

    // Remonter dans le cadre, au milieu s'il est plus large que l'image
    printf("\033[%dA\033[%dG", image_rows + 1, 2 + (inside - image_columns) / 2);
    int failed = console_image(1, pixels, width, height) < 0, error = errno;
    printf("\033[%dB\r", image_rows + 1);
    fflush(stdout);
    return failed ? complain("img", path, error) : 0;
}

static int show(const char *path)
{
    size_t size = 0;
    uint8_t *file = read_file(path, &size);
    if (!file)
        return complain("img", path, errno);
    int width, height, channels;
    uint8_t *pixels = stbi_load_from_memory(file, (int)size, &width, &height, &channels, BYTES);
    free(file);
    if (!pixels)                        // stb_image dit pourquoi, sauf s'il n'a rien reconnu
        return fail(path, strstr(stbi_failure_reason(), "known type")
                          ? "not a PNG, JPEG, BMP or GIF image" : stbi_failure_reason());
    put_on_black(pixels, (long)width * height);

    // La place : tout l'écran, moins le cadre et la ligne où l'invite reviendra
    char note[64];
    int full_width = width, full_height = height;
    pixels = fit(pixels, &width, &height, (columns - 2) * cell_width, (rows - 3) * cell_height);
    if (!pixels)
        return complain("img", path, ENOMEM);
    int length = snprintf(note, sizeof(note), "%d×%d", full_width, full_height);
    if (width != full_width)
        snprintf(note + length, sizeof(note) - (size_t)length, " (%d%%)",
                 (int)(100.0 * width / full_width + 0.5));
    int failed = draw(path, pixels, width, height, note);
    free(pixels);
    return failed;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: img FILE...   (PNG, JPEG, BMP or GIF)\n");
        return 2;
    }
    if (console_size(1, &columns, &rows) < 0 || console_cell_size(1, &cell_width, &cell_height) < 0
        || columns < 8 || rows < 4) {
        fprintf(stderr, "img: the output must be the screen of the console\n");
        return 1;
    }
    int failed = 0;
    for (int i = 1; i < argc; i++)
        failed |= show(argv[i]);
    return failed;
}
