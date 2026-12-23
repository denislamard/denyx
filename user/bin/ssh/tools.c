// ssh : composer et lire les messages, parler à la personne, tirer au hasard
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <bearssl.h>
#include <denyx/system.h>
#include <denyx/text.h>
#include "ssh.h"

int verbose;
void (*on_exit_restore)(void);

void debug(const char *format, ...)
{
    if (!verbose)
        return;
    va_list arguments;
    va_start(arguments, format);
    fprintf(stderr, "ssh: ");
    vfprintf(stderr, format, arguments);
    fprintf(stderr, "\n");
    va_end(arguments);
}

void fatal(const char *format, ...)
{
    if (on_exit_restore)
        on_exit_restore();
    fflush(stdout);
    va_list arguments;
    va_start(arguments, format);
    fprintf(stderr, "ssh: ");
    vfprintf(stderr, format, arguments);
    fprintf(stderr, "\n");
    va_end(arguments);
    exit(EXIT_FAILED);
}

// ── Composer ──
// Efface un secret. Par un pointeur « volatile » : sinon le compilateur, voyant que la
// mémoire ne sert plus ensuite, se permettrait de ne rien effacer du tout.
void wipe(void *secret, size_t length)
{
    volatile uint8_t *p = secret;
    while (length--)
        *p++ = 0;
}

static void reserve(struct buffer *b, size_t more)
{
    if (b->length + more <= b->size)
        return;
    size_t size = (b->length + more) * 2 + 64;
    // Pas realloc : il laisserait l'ancienne copie, avec un mot de passe peut-être, dans
    // de la mémoire libre
    uint8_t *bigger = malloc(size);
    if (!bigger)
        fatal("out of memory");
    if (b->data) {
        memcpy(bigger, b->data, b->length);
        wipe(b->data, b->size);
        free(b->data);
    }
    b->data = bigger;
    b->size = size;
}

void buffer_free(struct buffer *b)
{
    if (b->data) {
        wipe(b->data, b->size);
        free(b->data);
    }
    *b = (struct buffer){ 0 };
}

void buffer_start(struct buffer *b, int type)
{
    b->length = 0;
    if (type >= 0)
        put_byte(b, type);
}

void put_bytes(struct buffer *b, const void *data, size_t length)
{
    reserve(b, length);
    if (length)
        memcpy(b->data + b->length, data, length);
    b->length += length;
}

void put_byte(struct buffer *b, int value)
{
    uint8_t byte = (uint8_t)value;
    put_bytes(b, &byte, 1);
}

void put_number(struct buffer *b, uint32_t value)
{
    uint8_t bytes[4] = { (uint8_t)(value >> 24), (uint8_t)(value >> 16), (uint8_t)(value >> 8),
                         (uint8_t)value };
    put_bytes(b, bytes, 4);
}

void put_string(struct buffer *b, const void *data, size_t length)
{
    put_number(b, (uint32_t)length);
    put_bytes(b, data, length);
}

void put_text(struct buffer *b, const char *text)
{
    put_string(b, text, strlen(text));
}

void put_big_number(struct buffer *b, const uint8_t *bytes, size_t length)
{
    while (length && !*bytes)
        bytes++, length--;
    int extra = length && bytes[0] & 0x80;
    put_number(b, (uint32_t)length + (uint32_t)extra);
    if (extra)
        put_byte(b, 0);
    put_bytes(b, bytes, length);
}

// ── Lire ──
static const uint8_t *take(struct reader *r, size_t length)
{
    if (r->failed || length > r->length - r->position) {
        r->failed = 1;
        return 0;
    }
    const uint8_t *p = r->data + r->position;
    r->position += length;
    return p;
}

int get_byte(struct reader *r)
{
    const uint8_t *p = take(r, 1);
    return p ? p[0] : 0;
}

uint32_t get_number(struct reader *r)
{
    const uint8_t *p = take(r, 4);
    return p ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3] : 0;
}

const uint8_t *get_string(struct reader *r, size_t *length)
{
    const uint8_t *p = take(r, get_number(r));
    *length = 0;
    if (!p)
        return (const uint8_t *)"";
    *length = (size_t)(r->data + r->position - p);
    return p;
}

void get_text(struct reader *r, char *text, size_t size)
{
    size_t length;
    const uint8_t *p = get_string(r, &length);
    if (length > size - 1)
        length = size - 1;
    for (size_t i = 0; i < length; i++)
        text[i] = p[i] ? (char)p[i] : '?';
    text[length] = 0;
}

// ── Afficher ce qui vient du serveur ──
// Un serveur malveillant pourrait glisser dans un message de quoi effacer l'écran ou
// imiter une question de ssh. On ne garde que le texte : les lignes, les tabulations,
// et tout ce qui se voit.
void show_text(int fd, const void *text, size_t length)
{
    const uint8_t *in = text;
    char out[256];
    size_t n = 0;
    for (size_t i = 0; i < length; i++) {
        uint8_t c = in[i];
        if (c == '\r')
            continue;
        out[n++] = c == '\n' || c == '\t' || (c >= ' ' && c != 127) ? (char)c : '?';
        if (n == sizeof(out) || i + 1 == length) {
            write_all(fd, out, n);
            n = 0;
        }
    }
}

// ── Le base64 ──
// Trois octets font quatre caractères, pris parmi 64 qui passent partout. À la fin,
// des « = » complètent le dernier groupe.
static const char letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

size_t base64_encode(char *text, const uint8_t *bytes, size_t length)
{
    size_t n = 0;
    for (size_t i = 0; i < length; i += 3) {
        size_t left = length - i;
        uint32_t v = (uint32_t)bytes[i] << 16 | (left > 1 ? (uint32_t)bytes[i + 1] << 8 : 0)
                   | (left > 2 ? bytes[i + 2] : 0);
        text[n++] = letters[v >> 18];
        text[n++] = letters[v >> 12 & 63];
        text[n++] = left > 1 ? letters[v >> 6 & 63] : '=';
        text[n++] = left > 2 ? letters[v & 63] : '=';
    }
    return n;
}

long base64_decode(uint8_t *bytes, size_t size, const char *text, size_t length)
{
    uint32_t v = 0;
    int bits = 0;
    size_t n = 0;
    while (length && text[length - 1] == '=')
        length--;
    for (size_t i = 0; i < length; i++) {
        const char *where = text[i] ? strchr(letters, text[i]) : 0;
        if (!where)
            return -1;
        v = v << 6 | (uint32_t)(where - letters);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (n == size)
                return -1;
            bytes[n++] = (uint8_t)(v >> bits);
        }
    }
    return (long)n;
}

int same_bytes(const void *a, const void *b, size_t length)
{
    const uint8_t *x = a, *y = b;
    uint8_t difference = 0;
    for (size_t i = 0; i < length; i++)
        difference |= x[i] ^ y[i];
    return difference == 0;
}

// ── Le hasard ──
// Les clés de la connexion sont tirées au hasard : si quelqu'un pouvait les deviner, le
// chiffrement ne protégerait rien. On mélange deux sources qui ne se connaissent pas :
//   /dev/random   le générateur du noyau (kernel/lib/random.c)
//   RDRAND        celui du processeur, demandé directement par BearSSL
// Il suffit qu'une des deux soit bonne. Le mélange est fait par HMAC-DRBG, un
// générateur normalisé (NIST SP 800-90A) : on ne peut ni deviner la suite à partir de
// ce qu'il a déjà donné, ni remonter en arrière.
static br_hmac_drbg_context generator;

void random_start(void)
{
    uint8_t seed[48];
    int fd = open("/dev/random", O_RDONLY);
    if (fd < 0 || read(fd, seed, sizeof(seed)) != (ssize_t)sizeof(seed))
        fatal("/dev/random: %s", strerror(errno));      // sans hasard, on ne part pas
    close(fd);
    br_hmac_drbg_init(&generator, &br_sha256_vtable, seed, sizeof(seed));
    wipe(seed, sizeof(seed));
    br_prng_seeder processor = br_prng_seeder_system(0);
    if (processor && processor(&generator.vtable))
        debug("random numbers: kernel and processor");
    else
        debug("random numbers: kernel only");
}

void random_bytes(void *bytes, size_t length)
{
    br_hmac_drbg_generate(&generator, bytes, length);
}

const br_prng_class **random_generator(void)
{
    return &generator.vtable;
}

// ── Poser une question ──
// Un programme répond à la place de la personne s'il est nommé dans SSH_ASKPASS, comme
// avec OpenSSH : il reçoit la question en argument et écrit la réponse. C'est ce qui
// permet à un script, ou à un test, de se passer de clavier.
static int ask_program(const char *program, const char *question, char *answer, size_t size)
{
    int ends[2];
    if (pipe(ends) < 0)
        return -1;
    fflush(stdout);
    pid_t child = fork();
    if (child < 0) {
        close(ends[0]);
        close(ends[1]);
        return -1;
    }
    if (child == 0) {
        close(ends[0]);
        dup2(ends[1], 1);
        close(ends[1]);
        execlp(program, program, question, (char *)0);
        _exit(127);
    }
    close(ends[1]);
    size_t length = 0;
    ssize_t n;
    while (length < size - 1 && (n = read(ends[0], answer + length, size - 1 - length)) > 0)
        length += (size_t)n;
    close(ends[0]);
    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR)
        ;
    answer[length] = 0;
    answer[strcspn(answer, "\r\n")] = 0;
    if (!WIFEXITED(status) || WEXITSTATUS(status)) {
        wipe(answer, size);
        return -1;
    }
    return 0;
}

int ask(const char *question, char *answer, size_t size, int echo)
{
    const char *program = getenv("SSH_ASKPASS"), *required = getenv("SSH_ASKPASS_REQUIRE");
    if (program && *program && (!isatty(0) || (required && !strcmp(required, "force"))))
        return ask_program(program, question, answer, size);

    // La console, même si l'entrée et la sortie sont ailleurs : dans
    // « ssh serveur ls > liste », la question ne doit pas partir dans le fichier.
    // read_key lit toujours le clavier de notre console.
    int console = open("/dev/console", O_WRONLY);
    if (console < 0)
        return -1;
    fflush(stdout);
    write_all(console, question, strlen(question));
    size_t length = 0;
    int result = -1;
    for (;;) {
        int key = read_key();
        if (key == '\n') {
            result = 0;
            break;
        }
        if (key < 0 || key == 3 || key == 4)    // une erreur, Ctrl+C ou Ctrl+D : on renonce
            break;
        if (key == '\b') {
            int erased = 0;
            while (length && (erased++, (answer[--length] & 0xC0) == 0x80))
                ;                               // un caractère entier, pas un octet
            if (erased && echo)
                write_all(console, "\b \b", 3);
        } else if (key >= ' ' && key < KEY_UP && key != 127) {
            char bytes[4];
            size_t count = put_character((uint32_t)key, bytes);
            if (length + count < size) {
                memcpy(answer + length, bytes, count);
                length += count;
                if (echo)
                    write_all(console, bytes, count);
            }
        }
    }
    answer[length] = 0;
    write_all(console, "\n", 1);
    close(console);
    if (result < 0)
        wipe(answer, size);
    return result;
}
