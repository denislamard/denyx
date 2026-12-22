// wget : https, avec BearSSL (user/lib/ssl/bearssl)
//
// TLS chiffre une connexion TCP. Au début, la « poignée de main » :
//   1. le serveur envoie son certificat : sa clé publique, signée par une autorité
//      (Let's Encrypt, DigiCert...), elle-même signée par une autorité « racine » ;
//   2. on vérifie que la chaîne remonte à une racine en qui on a confiance, celles
//      de /etc/ssl/certs/ca-certificates.crt, que le certificat est encore valable
//      à la date du jour, et qu'il est bien pour ce nom (www.example.com) ;
//   3. les deux côtés se mettent d'accord sur une clé secrète, que personne d'autre
//      ne peut calculer, même en voyant tout passer.
// Ensuite, tout ce qui passe est chiffré avec cette clé. BearSSL fait tout cela : il
// lui faut seulement les racines, de quoi lire et écrire sur la connexion, et du
// hasard pour ses propres clés.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <bearssl.h>
#include "wget.h"

#define ROOTS "/etc/ssl/certs/ca-certificates.crt"

// ── Les autorités racines ──
// Le fichier contient des certificats en PEM : du base64 entre
// « -----BEGIN CERTIFICATE----- » et « -----END CERTIFICATE----- ». BearSSL en
// garde seulement ce qu'il faut pour vérifier : le nom de l'autorité et sa clé.
struct bytes {                          // un tableau qui grandit
    unsigned char *data;
    size_t length, size;
};

static void add_bytes(void *context, const void *data, size_t length)
{
    struct bytes *b = context;
    if (b->length + length > b->size) {
        size_t size = (b->length + length) * 2;
        unsigned char *bigger = realloc(b->data, size);
        if (!bigger) {
            fprintf(stderr, "wget: out of memory\n");
            exit(1);
        }
        b->data = bigger;
        b->size = size;
    }
    memcpy(b->data + b->length, data, length);
    b->length += length;
}

static unsigned char *copy(const void *data, size_t length)
{
    unsigned char *p = malloc(length ? length : 1);
    if (!p) {
        fprintf(stderr, "wget: out of memory\n");
        exit(1);
    }
    memcpy(p, data, length);
    return p;
}

static br_x509_trust_anchor *anchors;
static size_t anchor_count;

// Un certificat (en DER, le binaire du PEM) devient une autorité de confiance
static void add_anchor(const struct bytes *der)
{
    struct bytes name = { 0 };
    br_x509_decoder_context decoder;
    br_x509_decoder_init(&decoder, add_bytes, &name);
    br_x509_decoder_push(&decoder, der->data, der->length);
    const br_x509_pkey *key = br_x509_decoder_get_pkey(&decoder);
    if (!key) {                         // un format qu'on ne connaît pas : on l'ignore
        free(name.data);
        return;
    }
    br_x509_trust_anchor *bigger = realloc(anchors, (anchor_count + 1) * sizeof(*anchors));
    if (!bigger) {
        fprintf(stderr, "wget: out of memory\n");
        exit(1);
    }
    anchors = bigger;
    br_x509_trust_anchor *a = &anchors[anchor_count++];
    memset(a, 0, sizeof(*a));
    a->dn.data = name.data;
    a->dn.len = name.length;
    a->flags = br_x509_decoder_isCA(&decoder) ? BR_X509_TA_CA : 0;
    a->pkey.key_type = key->key_type;
    // La clé est dans decoder, qui va disparaître : on la recopie
    if (key->key_type == BR_KEYTYPE_RSA) {
        a->pkey.key.rsa.n = copy(key->key.rsa.n, key->key.rsa.nlen);
        a->pkey.key.rsa.nlen = key->key.rsa.nlen;
        a->pkey.key.rsa.e = copy(key->key.rsa.e, key->key.rsa.elen);
        a->pkey.key.rsa.elen = key->key.rsa.elen;
    } else {
        a->pkey.key.ec.curve = key->key.ec.curve;
        a->pkey.key.ec.q = copy(key->key.ec.q, key->key.ec.qlen);
        a->pkey.key.ec.qlen = key->key.ec.qlen;
    }
}

static int load_anchors(void)
{
    int fd = open(ROOTS, O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "wget: %s: %s\n", ROOTS, strerror(errno));
        return -1;
    }
    br_pem_decoder_context pem;
    struct bytes der = { 0 };
    int inside = 0;                     // entre BEGIN et END ?
    br_pem_decoder_init(&pem);
    unsigned char buffer[4096];
    ssize_t got;
    while ((got = read(fd, buffer, sizeof(buffer))) > 0) {
        const unsigned char *p = buffer;
        size_t left = (size_t)got;
        while (left > 0) {
            size_t used = br_pem_decoder_push(&pem, p, left);
            p += used;
            left -= used;
            switch (br_pem_decoder_event(&pem)) {
            case BR_PEM_BEGIN_OBJ:      // les octets décodés iront dans der
                inside = !strcmp(br_pem_decoder_name(&pem), "CERTIFICATE");
                der.length = 0;
                br_pem_decoder_setdest(&pem, inside ? add_bytes : 0, inside ? &der : 0);
                break;
            case BR_PEM_END_OBJ:
                if (inside)
                    add_anchor(&der);
                inside = 0;
                break;
            case BR_PEM_ERROR:
                fprintf(stderr, "wget: %s: damaged file\n", ROOTS);
                close(fd);
                return -1;
            }
        }
    }
    close(fd);
    free(der.data);
    if (!anchor_count) {
        fprintf(stderr, "wget: %s: no certificate\n", ROOTS);
        return -1;
    }
    return 0;
}

// ── La connexion ──
// BearSSL ne sait rien des sockets : il appelle ces deux fonctions pour lire et
// écrire les octets chiffrés. -1 : la connexion est perdue.
static int low_read(void *context, unsigned char *data, size_t length)
{
    ssize_t n = read(*(int *)context, data, length);
    return n > 0 ? (int)n : -1;
}

static int low_write(void *context, const unsigned char *data, size_t length)
{
    ssize_t n = write(*(int *)context, data, length);
    return n > 0 ? (int)n : -1;
}

static br_ssl_client_context client;
static br_x509_minimal_context checker;     // vérifie les certificats
static br_sslio_context io;
static unsigned char io_buffer[BR_SSL_BUFSIZE_BIDI];   // un message chiffré entier
static const char *server;

static const char *error_text(int error)
{
    switch (error) {
    case BR_ERR_X509_NOT_TRUSTED:     return "certificate not signed by a known authority";
    case BR_ERR_X509_EXPIRED:         return "certificate expired, or not valid yet (is the date right?)";
    case BR_ERR_X509_BAD_SERVER_NAME: return "certificate made for another name";
    case BR_ERR_BAD_VERSION:          return "the server wants another version of TLS";
    case BR_ERR_NO_RANDOM:            return "no random numbers";
    case BR_ERR_IO:                   return "connection lost";
    default:                          return 0;
    }
}

static void complain_tls(void)
{
    int error = br_ssl_engine_last_error(&client.eng);
    const char *text = error_text(error);
    if (text)
        fprintf(stderr, "wget: %s: TLS: %s\n", server, text);
    else
        fprintf(stderr, "wget: %s: TLS error %d\n", server, error);
}

int tls_start(struct connection *c)
{
    if (!anchor_count && load_anchors() < 0)
        return -1;
    server = c->host;
    // « full » : tous les algorithmes que BearSSL connaît, pour s'entendre avec
    // n'importe quel serveur
    br_ssl_client_init_full(&client, &checker, anchors, anchor_count);
    br_ssl_engine_set_buffer(&client.eng, io_buffer, sizeof(io_buffer), 1);
    // Du hasard en plus de celui du processeur (RDRAND), qui peut manquer
    unsigned char seed[32];
    int random = open("/dev/random", O_RDONLY);
    if (random < 0 || read(random, seed, sizeof(seed)) != sizeof(seed)) {
        fprintf(stderr, "wget: /dev/random: %s\n", strerror(errno));
        return -1;
    }
    close(random);
    br_ssl_engine_inject_entropy(&client.eng, seed, sizeof(seed));
    // Le nom sert deux fois : le serveur choisit son certificat d'après lui (SNI),
    // et le certificat reçu doit être fait pour ce nom
    if (!br_ssl_client_reset(&client, c->host, 0)) {
        complain_tls();
        return -1;
    }
    br_sslio_init(&io, &client.eng, low_read, &c->fd, low_write, &c->fd);
    // La poignée de main se fait au premier échange : on la provoque tout de suite,
    // pour dire clairement si c'est elle qui échoue
    if (br_sslio_flush(&io) < 0) {
        complain_tls();
        return -1;
    }
    const br_ssl_session_parameters *s = &client.eng.session;
    unsigned version = s->version;
    fprintf(stderr, "secure connection: TLS 1.%u\n", version >= BR_TLS10 ? version - BR_TLS10 : 0);
    return 0;
}

// 0 : la fin. Beaucoup de serveurs ferment sans prévenir à la manière de TLS : on
// l'accepte comme une fin, main.c vérifie la taille annoncée quand il y en a une.
ssize_t tls_read(void *buffer, size_t size)
{
    int n = br_sslio_read(&io, buffer, size);
    if (n > 0)
        return n;
    int error = br_ssl_engine_last_error(&client.eng);
    if (error == BR_ERR_OK || error == BR_ERR_IO)
        return 0;
    complain_tls();
    return -1;
}

int tls_write(const void *data, size_t size)
{
    if (br_sslio_write_all(&io, data, size) < 0 || br_sslio_flush(&io) < 0) {
        complain_tls();
        return -1;
    }
    return 0;
}

void tls_close(void)
{
    br_sslio_close(&io);                // prévient le serveur, si la connexion vit encore
}
