// screenshot : enregistre ce que montre l'écran dans une image PNG
//   screenshot             dans screenshot-20261223-103605.png, ici (la date et l'heure)
//   screenshot FILE        dans ce fichier
//   screenshot -           sur la sortie, pour un tube : screenshot - | nc 192.168.1.20 9000
//   -d SECONDS             attendre d'abord, le temps de lancer ce qu'on veut montrer
//   -c NUMBER              la console de ce numéro au lieu de la nôtre (root seulement)
//   -q                     ne rien afficher
//
// L'image est celle de notre console, même si une autre est affichée à ce moment-là.
// Le noyau ne relit pas l'écran : il redessine en mémoire le texte et les images de la
// console, tels qu'il les connaît (SYS_CONSOLE_CAPTURE). Le résultat est le même, au
// pixel près. Il reste à l'écrire en PNG, ce que fait png.c.
//
// Une commande qui occupe tout l'écran, comme top : « screenshot -d 5 -q & », puis top.
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <denyx/system.h>
#include <denyx/text.h>

#include "png.h"

static int usage(void)
{
    fprintf(stderr, "usage: screenshot [-d SECONDS] [-c CONSOLE] [-q] [FILE]\n"
                    "       FILE is a PNG image; - writes it to the output\n");
    return 2;
}

static int fail(const char *reason)
{
    fprintf(stderr, "screenshot: %s\n", reason);
    return 1;
}

// Les pixels de la console, et la taille de l'écran. 0 en cas d'échec, avec errno.
static uint8_t *capture(int console, int *width, int *height)
{
    // La taille d'abord, pour savoir combien de mémoire demander
    if (console_capture(console, 0, 0, width, height) < 0)
        return 0;
    size_t size = (size_t)*width * (size_t)*height * 4;
    uint8_t *pixels = malloc(size);
    if (pixels && console_capture(console, pixels, size, width, height) < 0) {
        free(pixels);
        return 0;
    }
    return pixels;
}

int main(int argc, char **argv)
{
    long delay = 0, console = 0;
    int option, quiet = 0, width, height;
    while ((option = getopt(argc, argv, "d:c:q")) != -1) {
        if (option == 'd' && parse_number(optarg, &delay) && delay >= 0 && delay <= 3600)
            continue;
        if (option == 'c' && parse_number(optarg, &console) && console >= 1 && console <= 6)
            continue;
        if (option != 'q')
            return usage();
        quiet = 1;
    }
    if (argc - optind > 1)
        return usage();
    const char *path = optind < argc ? argv[optind] : 0;
    int to_output = path && !strcmp(path, "-");
    if (to_output && isatty(1))
        return fail("the image would be written as text on the screen: use a pipe or a file");

    if (delay && sleep_ms(delay * 1000) < 0)
        return 1;                       // Ctrl+C
    time_t now = time(0);
    uint8_t *pixels = capture((int)console, &width, &height);
    if (!pixels)
        return errno == ENODEV ? fail("there is no screen")
             : errno == EPERM ? fail("only root can capture another console")
             : complain("screenshot", "capture", errno);

    // Sans nom, la date et l'heure en font un : deux captures ne s'écrasent pas
    char name[64];
    if (!path) {
        strftime(name, sizeof(name), "screenshot-%Y%m%d-%H%M%S.png", localtime(&now));
        path = name;
    }
    FILE *file = to_output ? stdout : fopen(path, "wb");
    if (!file)
        return complain("screenshot", path, errno);
    int failed = png_write(file, pixels, width, height) < 0, error = errno;
    if (!to_output && fclose(file) == EOF && !failed) {
        failed = 1;
        error = errno;
    }
    free(pixels);
    if (failed) {
        if (!to_output)
            unlink(path);               // pas de moitié d'image
        return complain("screenshot", to_output ? "output" : path, error);
    }

    struct stat s;
    if (!quiet && !to_output && stat(path, &s) == 0) {
        char size[16];
        size_text(size, sizeof(size), (uint64_t)s.st_size);
        printf("screenshot: %s (%d×%d, %s)\n", path, width, height, size);
    }
    return 0;
}
