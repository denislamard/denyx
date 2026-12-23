// ssh : les serveurs déjà rencontrés (~/.ssh/known_hosts)
//
// La signature du serveur prouve qu'il possède une clé secrète, mais pas que c'est le
// bon serveur : quelqu'un placé sur le chemin pourrait répondre à sa place avec sa
// propre clé. La parade de SSH est simple. La première fois, on montre l'empreinte de
// la clé et on demande s'il faut lui faire confiance ; la clé est alors notée dans un
// fichier. Toutes les fois suivantes, la clé doit être la même : si elle a changé, on
// refuse de continuer.
//
// Le fichier est celui d'OpenSSH, une ligne par clé :
//     nom[,autre nom]  type-de-clé  clé-en-base64  [commentaire]
// Le nom s'écrit [nom]:port quand le port n'est pas 22. Un fichier recopié d'un PC sous
// Linux marche donc ici, même avec ses noms hachés (|1|sel|empreinte), qui cachent à
// un curieux la liste des serveurs où l'on va.
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <bearssl.h>
#include "ssh.h"

#define LINE_SIZE 8192              // une clé RSA de 4096 bits fait environ 750 caractères
#define BLOB_MAX 2048

// Dans l'ordre de préférence. key : le type de clé que chacun demande au serveur.
static const struct {
    const char *algorithm, *key, *label;
} algorithms[] = {
    { "ssh-ed25519", "ssh-ed25519", "ED25519" },
    { "ecdsa-sha2-nistp256", "ecdsa-sha2-nistp256", "ECDSA" },
    { "ecdsa-sha2-nistp384", "ecdsa-sha2-nistp384", "ECDSA" },
    { "ecdsa-sha2-nistp521", "ecdsa-sha2-nistp521", "ECDSA" },
    { "rsa-sha2-512", "ssh-rsa", "RSA" },
    { "rsa-sha2-256", "ssh-rsa", "RSA" },
};
#define ALGORITHM_COUNT (sizeof(algorithms) / sizeof(algorithms[0]))

static int file_path(char *path, size_t size, int create)
{
    const char *home = getenv("HOME");
    if (!home || !*home) {
        const struct passwd *me = getpwuid(getuid());
        home = me ? me->pw_dir : 0;
    }
    if (!home || !*home)
        return -1;
    snprintf(path, size, "%s/.ssh", home);
    if (create)
        mkdir(path, 0700);              // il existe déjà le plus souvent
    snprintf(path, size, "%s/.ssh/known_hosts", home);
    return 0;
}

// * pour n'importe quoi, ? pour un caractère : les seuls jokers de ce fichier
static int matches(const char *pattern, const char *name)
{
    for (; *pattern; pattern++, name++) {
        if (*pattern == '*') {
            for (; *name; name++)
                if (matches(pattern + 1, name))
                    return 1;
            return matches(pattern + 1, name);
        }
        if (!*name || (*pattern != '?' && *pattern != *name))
            return 0;
    }
    return !*name;
}

// Un nom haché : |1|sel|empreinte, où l'empreinte est le HMAC-SHA1 du nom avec le sel
// pour clé. On ne peut pas retrouver le nom, seulement vérifier que c'est lui.
static int hashed_matches(const char *field, const char *label)
{
    uint8_t salt[32], expected[32], found[20];
    const char *salt_text = field + 3, *bar = strchr(salt_text, '|');
    if (strncmp(field, "|1|", 3) || !bar)
        return 0;
    long salt_length = base64_decode(salt, sizeof(salt), salt_text, (size_t)(bar - salt_text));
    long length = base64_decode(expected, sizeof(expected), bar + 1, strlen(bar + 1));
    if (salt_length < 0 || length != sizeof(found))
        return 0;
    br_hmac_key_context key;
    br_hmac_context hmac;
    br_hmac_key_init(&key, &br_sha1_vtable, salt, (size_t)salt_length);
    br_hmac_init(&hmac, &key, 0);
    br_hmac_update(&hmac, label, strlen(label));
    br_hmac_out(&hmac, found);
    return !memcmp(found, expected, sizeof(found));
}

// Le premier champ d'une ligne : des noms séparés par des virgules. « !nom » exclut.
static int host_matches(char *field, const char *label)
{
    if (field[0] == '|')
        return hashed_matches(field, label);
    int found = 0;
    char *rest;
    for (char *p = strtok_r(field, ",", &rest); p; p = strtok_r(0, ",", &rest)) {
        if (*p == '!') {
            if (matches(p + 1, label))
                return 0;
        } else if (matches(p, label))
            found = 1;
    }
    return found;
}

enum { HOST_NEW, HOST_SAME, HOST_CHANGED };
struct search {
    int result;
    int line;                       // celle de la clé différente
    char types[256];                // les types de clés connus pour ce serveur
};

// Cherche ce serveur dans le fichier. blob : 0 pour ne relever que les types.
static void search_file(const char *label, const char *type, const uint8_t *blob, size_t length,
                        struct search *found)
{
    char path[512];
    memset(found, 0, sizeof(*found));
    if (file_path(path, sizeof(path), 0) < 0)
        return;
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char *line = malloc(LINE_SIZE);
    uint8_t *known = malloc(BLOB_MAX);
    if (!line || !known)
        fatal("out of memory");
    for (int number = 1; fgets(line, LINE_SIZE, f); number++) {
        if (!strchr(line, '\n')) {      // trop longue pour être une clé : la sauter
            int c;
            while ((c = fgetc(f)) != EOF && c != '\n')
                ;
            continue;
        }
        char *rest, *hosts = strtok_r(line, " \t\r\n", &rest);
        // « # » : un commentaire. « @ » : une clé révoquée ou d'autorité, que nous ne
        // gérons pas
        if (!hosts || hosts[0] == '#' || hosts[0] == '@')
            continue;
        const char *key_type = strtok_r(0, " \t\r\n", &rest);
        const char *text = strtok_r(0, " \t\r\n", &rest);
        if (!key_type || !text || !host_matches(hosts, label))
            continue;
        if (!strstr(found->types, key_type)
            && strlen(found->types) + strlen(key_type) + 2 < sizeof(found->types)) {
            strcat(found->types, found->types[0] ? "," : "");
            strcat(found->types, key_type);
        }
        if (!blob || strcmp(key_type, type))
            continue;
        long known_length = base64_decode(known, BLOB_MAX, text, strlen(text));
        if (known_length == (long)length && !memcmp(known, blob, length)) {
            found->result = HOST_SAME;
            break;
        }
        if (found->result == HOST_NEW) {
            found->result = HOST_CHANGED;
            found->line = number;
        }
    }
    free(line);
    free(known);
    fclose(f);
}

static void host_label(char *label, size_t size, const char *host, int port)
{
    if (port == 22)
        snprintf(label, size, "%s", host);
    else
        snprintf(label, size, "[%s]:%d", host, port);
}

void known_hosts_order(const char *host, int port, char *list, size_t size)
{
    char label[300];
    struct search found;
    host_label(label, sizeof(label), host, port);
    search_file(label, 0, 0, 0, &found);
    list[0] = 0;
    // D'abord ceux dont on connaît déjà la clé, puis les autres
    for (int known = 1; known >= 0; known--)
        for (size_t i = 0; i < ALGORITHM_COUNT; i++)
            if ((strstr(found.types, algorithms[i].key) != 0) == known
                && strlen(list) + strlen(algorithms[i].algorithm) + 2 < size) {
                strcat(list, list[0] ? "," : "");
                strcat(list, algorithms[i].algorithm);
            }
}

static void add_to_file(const char *label, const char *type, const uint8_t *blob, size_t length)
{
    char path[512];
    char *line = malloc(strlen(label) + strlen(type) + length * 4 / 3 + 16);
    if (!line)
        fatal("out of memory");
    size_t n = (size_t)sprintf(line, "%s %s ", label, type);
    n += base64_encode(line + n, blob, length);
    line[n++] = '\n';
    int fd = file_path(path, sizeof(path), 1) < 0 ? -1
           : open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (fd < 0 || write(fd, line, n) != (ssize_t)n)
        fprintf(stderr, "ssh: cannot remember this host: %s: %s\n", path, strerror(errno));
    else
        fprintf(stderr, "ssh: host '%s' added to the list of known hosts\n", label);
    if (fd >= 0)
        close(fd);
    free(line);
}

void known_hosts_check(const char *host, int port, const uint8_t *blob, size_t length)
{
    char label[300], type[64], fingerprint[FINGERPRINT_SIZE], path[512] = "~/.ssh/known_hosts";
    const char *name = "unknown";
    struct search found;
    if (!hostkey_type(blob, length, type, sizeof(type)) || length > BLOB_MAX)
        fatal("the server sent a key that cannot be read");
    for (size_t i = 0; i < ALGORITHM_COUNT; i++)
        if (!strcmp(algorithms[i].key, type))
            name = algorithms[i].label;
    host_label(label, sizeof(label), host, port);
    hostkey_fingerprint(blob, length, fingerprint);
    search_file(label, type, blob, length, &found);
    file_path(path, sizeof(path), 0);

    if (found.result == HOST_SAME) {
        debug("host '%s' is known, and its %s key has not changed", label, name);
        return;
    }
    if (found.result == HOST_CHANGED) {
        fprintf(stderr,
                "ssh: WARNING: THE KEY OF HOST '%s' HAS CHANGED!\n"
                "Someone may be listening on this connection (a man-in-the-middle attack).\n"
                "It is also possible that the server was reinstalled.\n"
                "The %s key it sent has the fingerprint %s\n"
                "If the change is expected, remove line %d of %s\n",
                label, name, fingerprint, found.line, path);
        fatal("host key verification failed");
    }
    // Un serveur nouveau : à la personne de décider
    char question[1024], answer[16];
    snprintf(question, sizeof(question),
             "Host '%s' is not known yet: nothing proves it is the right one.\n"
             "%s%s%s"
             "Its %s key has the fingerprint %s\n"
             "Continue connecting (yes/no)? ",
             label, found.types[0] ? "(It is known with another kind of key: " : "", found.types,
             found.types[0] ? ")\n" : "", name, fingerprint);
    for (;;) {
        if (ask(question, answer, sizeof(answer), 1) < 0)
            fatal("host key verification failed");
        if (!strcmp(answer, "yes"))
            break;
        if (!strcmp(answer, "no"))
            fatal("host key verification failed");
        snprintf(question, sizeof(question), "Please type 'yes' or 'no': ");
    }
    add_to_file(label, type, blob, length);
}
