// wget : télécharger une page web ou un fichier, en HTTP ou en HTTPS
//   wget URL               dans un fichier du dossier courant, nommé d'après l'URL
//   wget -O FILE URL       dans ce fichier ; « -O - » : sur la sortie
//
// HTTP est du texte sur une connexion TCP (port 80). On envoie :
//   GET /chemin HTTP/1.0
//   Host: example.com
//   (une ligne vide)
// et le serveur répond par des lignes d'en-tête (« HTTP/1.0 200 OK »...), une ligne
// vide, puis le contenu, jusqu'à ce qu'il ferme la connexion.
//
// HTTPS, c'est exactement la même chose, sur le port 443, dans une connexion chiffrée
// par TLS (tls.c). Une page déplacée (« 301 Moved », très courant de http vers https,
// ou vers www.) donne sa nouvelle adresse dans « Location: » : on la suit.
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>
#include <denyx/network.h>
#include <denyx/system.h>
#include <denyx/text.h>
#include "wget.h"

#define WAIT_MS 30000
#define MOST_MOVES 5                    // après, on abandonne : une boucle, sans doute

static int usage(void)
{
    fprintf(stderr, "usage: wget [-O FILE] http[s]://HOST[:PORT]/PATH\n");
    return 2;
}

// ── La connexion, chiffrée ou non ──
int connection_open(struct connection *c, const char *host, long port, int secure)
{
    struct in_addr address;
    c->fd = -1;
    c->secure = secure;
    c->host = host;
    if (resolve(host, &address) < 0) {
        complain("wget", host, errno);
        return -1;
    }
    fprintf(stderr, "connecting to %s (%s) port %ld...\n", host, inet_ntoa(address), port);
    c->fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in to = make_address(address.s_addr, (int)port);
    if (c->fd < 0 || connect(c->fd, (struct sockaddr *)&to, sizeof(to)) < 0) {
        complain("wget", host, errno);
        return -1;
    }
    set_timeout(c->fd, WAIT_MS);
    return secure ? tls_start(c) : 0;
}

ssize_t connection_read(struct connection *c, void *buffer, size_t size)
{
    if (c->secure)
        return tls_read(buffer, size);
    ssize_t n = read(c->fd, buffer, size);
    if (n < 0)
        complain("wget", c->host, errno);
    return n;
}

int connection_write(struct connection *c, const void *data, size_t size)
{
    if (c->secure)
        return tls_write(data, size);
    if (write_all(c->fd, data, size) < 0) {
        complain("wget", c->host, errno);
        return -1;
    }
    return 0;
}

void connection_close(struct connection *c)
{
    if (c->secure)
        tls_close();
    if (c->fd >= 0)
        close(c->fd);
    c->fd = -1;
}

// ── L'adresse ──
struct url {
    int secure;
    char host[256];
    long port;
    char path[1024];
};

// « https://example.com:8443/a/b » ; sans « http:// », c'est du http
static int parse_url(const char *text, struct url *u)
{
    u->secure = !strncmp(text, "https://", 8);
    u->port = u->secure ? 443 : 80;
    if (u->secure)
        text += 8;
    else if (!strncmp(text, "http://", 7))
        text += 7;
    size_t length = strcspn(text, "/:?#");
    if (!length || length >= sizeof(u->host))
        return -1;
    memcpy(u->host, text, length);
    u->host[length] = 0;
    text += length;
    if (*text == ':') {
        char *end;
        u->port = strtol(text + 1, &end, 10);
        if (end == text + 1 || u->port < 1 || u->port > 65535)
            return -1;
        text = end;
    }
    snprintf(u->path, sizeof(u->path), "%s%s", *text == '/' ? "" : "/", text);
    return 0;
}

// Une nouvelle adresse donnée par « Location: » : complète, ou seulement un chemin
static int move_to(struct url *u, const char *location)
{
    if (strstr(location, "://"))
        return parse_url(location, u);
    if (location[0] != '/')
        return -1;                      // relative à la page : rare, pas prévu ici
    snprintf(u->path, sizeof(u->path), "%s", location);
    return 0;
}

// La valeur d'une ligne d'en-tête (« Location: ... »), ou 0
static const char *header_value(char *header, const char *name, char *value, size_t size)
{
    size_t n = strlen(name);
    for (char *line = strstr(header, "\r\n"); line; line = strstr(line, "\r\n")) {
        line += 2;
        if (!strncasecmp(line, name, n) && line[n] == ':') {
            const char *v = line + n + 1;
            while (*v == ' ')
                v++;
            size_t length = strcspn(v, "\r\n");
            if (length >= size)
                length = size - 1;
            memcpy(value, v, length);
            value[length] = 0;
            return value;
        }
    }
    return 0;
}

// ── Le contenu en morceaux ──
// Avec « Transfer-Encoding: chunked », le contenu arrive en morceaux, chacun précédé
// de sa taille en hexadécimal sur une ligne : « 1f4\r\n », 500 octets, « \r\n ».
// Un morceau de taille 0 marque la fin. On retire ces tailles au passage.
struct chunks {
    int on;                             // le serveur a-t-il choisi ce format ?
    int state;                          // SIZE, DATA, AFTER (le \r\n après), DONE
    long left;                          // octets du morceau encore à venir
};

enum { SIZE, DATA, AFTER, DONE };

// Écrit ce qu'il y a de contenu dans ces octets. Renvoie combien, ou -1.
static long unchunk(struct chunks *k, const char *p, size_t n, int out)
{
    long written = 0;
    while (n > 0 && k->state != DONE) {
        if (k->state == DATA) {
            size_t part = (size_t)k->left < n ? (size_t)k->left : n;
            if (write_all(out, p, part) < 0)
                return -1;
            written += (long)part;
            k->left -= (long)part;
            p += part;
            n -= part;
            if (!k->left)
                k->state = AFTER;
            continue;
        }
        char c = *p++;
        n--;
        if (k->state == SIZE) {
            if (isxdigit((unsigned char)c))
                k->left = k->left * 16 + (isdigit((unsigned char)c) ? c - '0' : (c | 32) - 'a' + 10);
            else if (c == '\n')
                k->state = k->left ? DATA : DONE;
            // le reste (« \r », ou « ;extension ») est ignoré
        } else if (c == '\n') {        // AFTER : fin de la ligne vide après un morceau
            k->state = SIZE;
            k->left = 0;
        }
    }
    return written;
}

// ── Une demande, et sa réponse ──
static char buffer[16384];

// Lit l'en-tête de la réponse. Renvoie le code (200, 301...), ou -1. buffer garde
// l'en-tête, puis le début du contenu ; *start dit où il commence, *filled jusqu'où.
static int read_header(struct connection *c, size_t *start, size_t *filled)
{
    *filled = 0;
    char *end = 0;
    while (!end) {
        ssize_t got = *filled < sizeof(buffer) - 1
                    ? connection_read(c, buffer + *filled, sizeof(buffer) - 1 - *filled) : 0;
        if (got <= 0) {
            if (got == 0)
                fprintf(stderr, "wget: %s: no answer\n", c->host);
            return -1;
        }
        *filled += (size_t)got;
        buffer[*filled] = 0;
        end = strstr(buffer, "\r\n\r\n");
    }
    *start = (size_t)(end + 4 - buffer);
    end[2] = 0;                         // l'en-tête seul, avec la fin de sa dernière ligne
    size_t first = strcspn(buffer, "\r");
    fprintf(stderr, "answer: %.*s\n", (int)first, buffer);
    const char *code = strchr(buffer, ' ');
    return code && isdigit((unsigned char)code[1]) ? atoi(code + 1) : -1;
}

int main(int argc, char **argv)
{
    const char *output = 0;
    int option;
    while ((option = getopt(argc, argv, "O:")) != -1) {
        if (option != 'O')
            return usage();
        output = optarg;
    }
    if (optind != argc - 1)
        return usage();
    struct url url;
    if (parse_url(argv[optind], &url) < 0)
        return usage();

    struct connection c;
    size_t start, filled;
    int code;
    for (int moves = 0;; moves++) {
        if (connection_open(&c, url.host, url.port, url.secure) < 0)
            return 1;
        char request[1400];
        int n = snprintf(request, sizeof(request),
                         "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: denyx-wget\r\n"
                         "Connection: close\r\n\r\n", url.path, url.host);
        if (n >= (int)sizeof(request))
            return usage();
        if (connection_write(&c, request, (size_t)n) < 0)
            return 1;
        code = read_header(&c, &start, &filled);
        char location[1024];
        if (code >= 300 && code < 400 && header_value(buffer, "Location", location, sizeof(location))) {
            connection_close(&c);
            if (moves == MOST_MOVES || move_to(&url, location) < 0) {
                fprintf(stderr, "wget: %s: too many moves, or a strange one\n", location);
                return 1;
            }
            fprintf(stderr, "moved to %s\n", location);
            continue;
        }
        break;
    }
    if (code != 200) {
        if (code > 0)
            fprintf(stderr, "wget: %s: the server did not send the page\n", url.host);
        return 1;
    }

    // La taille, si le serveur la donne : pour savoir si tout est arrivé
    char value[32];
    long expected = header_value(buffer, "Content-Length", value, sizeof(value)) ? atol(value) : -1;
    if (!output) {
        output = base_name(url.path);
        if (!*output || !strcmp(output, "/"))
            output = "index.html";
    }
    int out = 1;
    if (strcmp(output, "-")) {
        out = open(output, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (out < 0)
            return complain("wget", output, errno);
    }
    struct chunks chunks = { 0 };
    chunks.on = header_value(buffer, "Transfer-Encoding", value, sizeof(value))
             && strstr(value, "chunked");
    long total = 0;
    ssize_t result = 0, got = (ssize_t)(filled - start);
    const char *data = buffer + start;
    // Ce qui est déjà là après l'en-tête, puis le reste au fur et à mesure
    do {
        if (chunks.on) {
            long n = unchunk(&chunks, data, (size_t)got, out);
            result = n < 0 ? -1 : 0;
            total += n < 0 ? 0 : n;
        } else {
            result = write_all(out, data, (size_t)got);
            total += got;
        }
        data = buffer;
    } while (result >= 0 && (!chunks.on || chunks.state != DONE)
             && (got = connection_read(&c, buffer, sizeof(buffer))) > 0);
    if (chunks.on && chunks.state != DONE && got >= 0) {
        fprintf(stderr, "wget: %s: incomplete, the last part is missing\n", url.host);
        got = -1;
    }
    int error = result < 0 ? errno : 0;
    connection_close(&c);
    if (out != 1)
        close(out);
    if (error)
        return complain("wget", output, error);
    if (got < 0)
        return 1;                       // déjà dit par connection_read
    if (expected >= 0 && total != expected) {
        fprintf(stderr, "wget: %s: incomplete, %ld bytes of %ld\n", url.host, total, expected);
        return 1;
    }
    if (out != 1)
        fprintf(stderr, "saved %s (%ld bytes)\n", output, total);
    return 0;
}
