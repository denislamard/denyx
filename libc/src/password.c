// libc/src/password.c : les mots de passe
//
// Un mot de passe n'est écrit nulle part. /etc/shadow garde seulement son empreinte, avec
// le format de Linux : $5$sel$empreinte
//   5      SHA-256, recommencé 5000 fois : c'est lent exprès, pour qui les essaierait tous
//   sel    quelques lettres au hasard : deux mots de passe égaux n'ont pas la même
// « openssl passwd -5 » donne le même résultat.
#include "libc.h"
#include <fcntl.h>
#include <denyx/users.h>

#define ROUNDS    5000
#define SALT_SIZE 16
static const char letters[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";

static void add_repeated(struct sha256 *s, const uint8_t digest[32], size_t size)
{
    for (; size > 32; size -= 32)
        sha256_add(s, digest, 32);
    sha256_add(s, digest, size);
}

// La recette exacte est celle de « SHA-crypt », commune à tous les Unix
static void compute(const char *password, const char *salt, size_t salt_size, uint8_t a[32])
{
    struct sha256 s;
    uint8_t b[32], p[32], q[32];
    size_t size = strlen(password);

    sha256_start(&s);
    sha256_add(&s, password, size);
    sha256_add(&s, salt, salt_size);
    sha256_add(&s, password, size);
    sha256_end(&s, b);

    sha256_start(&s);
    sha256_add(&s, password, size);
    sha256_add(&s, salt, salt_size);
    add_repeated(&s, b, size);
    for (size_t n = size; n; n >>= 1)
        if (n & 1)
            sha256_add(&s, b, 32);
        else
            sha256_add(&s, password, size);
    sha256_end(&s, a);

    sha256_start(&s);
    for (size_t i = 0; i < size; i++)
        sha256_add(&s, password, size);
    sha256_end(&s, p);
    sha256_start(&s);
    for (int i = 0; i < 16 + a[0]; i++)
        sha256_add(&s, salt, salt_size);
    sha256_end(&s, q);

    for (int i = 0; i < ROUNDS; i++) {
        sha256_start(&s);
        if (i & 1)
            add_repeated(&s, p, size);
        else
            sha256_add(&s, a, 32);
        if (i % 3)
            sha256_add(&s, q, salt_size);
        if (i % 7)
            add_repeated(&s, p, size);
        if (i & 1)
            sha256_add(&s, a, 32);
        else
            add_repeated(&s, p, size);
        sha256_end(&s, a);
    }
}

static void hash_with(const char *password, const char *salt, size_t salt_size,
                      char text[PASSWORD_HASH_SIZE])
{
    uint8_t d[32];
    compute(password, salt, salt_size, d);
    memcpy(text, "$5$", 3);
    memcpy(text + 3, salt, salt_size);
    char *out = text + 3 + salt_size;
    *out++ = '$';
    // Trois octets donnent quatre lettres, dans un ordre que la recette impose
    for (int i = 0, x = 0, y = 10, z = 20; i <= 10; i++) {
        uint32_t bits = i < 10 ? (uint32_t)d[x] << 16 | (uint32_t)d[y] << 8 | d[z]
                               : (uint32_t)d[31] << 8 | d[30];
        for (int k = 0; k < (i < 10 ? 4 : 3); k++, bits >>= 6)
            *out++ = letters[bits & 63];
        int next = z + 1;
        z = y + 1;
        y = x + 1;
        x = next;
    }
    *out = 0;
}

int hash_password(const char *password, char text[PASSWORD_HASH_SIZE])
{
    char salt[SALT_SIZE];
    int fd = open("/dev/random", O_RDONLY);
    ssize_t n = fd < 0 ? -1 : read(fd, salt, SALT_SIZE);
    if (fd >= 0)
        close(fd);
    if (n != SALT_SIZE)
        return n < 0 ? -1 : (int)libc_fail(EIO);
    for (int i = 0; i < SALT_SIZE; i++)
        salt[i] = letters[salt[i] & 63];
    hash_with(password, salt, SALT_SIZE, text);
    return 0;
}

int check_password(const char *name, const char *password)
{
    char hash[PASSWORD_HASH_SIZE], mine[PASSWORD_HASH_SIZE];
    int known = find_field("/etc/shadow", name, 1, hash, sizeof(hash)) == 0
                && strncmp(hash, "$5$", 3) == 0;
    const char *salt = known ? hash + 3 : "nobody";
    const char *end = strchr(salt, '$');
    size_t size = end ? (size_t)(end - salt) : strlen(salt);
    // Un nom inconnu prend le même temps : la durée ne doit pas dire s'il existe
    hash_with(password, salt, size < SALT_SIZE ? size : SALT_SIZE, mine);
    return known && strcmp(hash, mine) == 0;
}

// Les touches ne s'affichent pas, pas même leur nombre. Sans clavier (un tube), lit une
// ligne.
int read_secret(const char *question, char *answer, size_t size)
{
    int columns, rows, keyboard = console_size(0, &columns, &rows) == 0;
    size_t length = 0;
    printf("%s", question);
    fflush(stdout);                     // la question avant la réponse, même dans un tube
    for (;;) {
        char c[4];
        int key;
        long n = 1;
        if (keyboard)
            key = read_key();
        else {
            n = read(0, c, 1);
            key = n == 1 ? (unsigned char)c[0] : n < 0 ? -1 : 4;
        }
        if (key == '\n' || (key == 4 && !keyboard && length))
            break;
        if (key == 3 || key == 4 || key < 0) {     // Ctrl+C, Ctrl+D
            printf("\n");
            memset(answer, 0, size);
            return (int)libc_fail(EINTR);
        }
        if (key == '\b') {
            while (length && (answer[--length] & 0xC0) == 0x80)
                ;
        } else if (key >= ' ' && key < 0x10000) {
            size_t count = 1;
            if (keyboard)
                count = put_character((uint32_t)key, c);
            if (length + count < size) {
                memcpy(answer + length, c, count);
                length += count;
            }
        }
    }
    answer[length] = 0;
    if (keyboard)
        printf("\n");
    return 0;
}
