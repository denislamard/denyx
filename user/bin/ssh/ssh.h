// ssh : ce que les fichiers du client se partagent
//
// SSH ouvre une session sur un autre ordinateur, à travers une connexion chiffrée.
// Le protocole a trois étages, chacun dans son fichier :
//   transport.c    chiffrer : se mettre d'accord sur des clés, vérifier que le serveur
//                  est bien celui qu'on croit, puis envoyer et recevoir des paquets
//                  (RFC 4253)
//   auth.c         prouver qui on est, par un mot de passe (RFC 4252)
//   session.c      la session elle-même : lancer le shell ou une commande, faire
//                  passer ce qu'on tape et ce qu'elle affiche (RFC 4254)
// Autour :
//   hostkey.c      vérifier la signature du serveur (Ed25519, ECDSA, RSA)
//   known.c        le fichier ~/.ssh/known_hosts, les serveurs déjà rencontrés
//   ed25519.c, poly1305.c   deux calculs que BearSSL n'a pas sous la forme voulue
//   tools.c        composer et lire les messages, poser une question, s'arrêter
// Tous les autres calculs viennent de BearSSL (user/lib/ssl).
#ifndef SSH_H
#define SSH_H

#include <stddef.h>
#include <stdint.h>
#include <bearssl.h>

// ── Les messages ──
// Chaque paquet commence par un octet qui dit ce qu'il est (RFC 4250)
enum {
    MSG_DISCONNECT = 1, MSG_IGNORE = 2, MSG_UNIMPLEMENTED = 3, MSG_DEBUG = 4,
    MSG_SERVICE_REQUEST = 5, MSG_SERVICE_ACCEPT = 6, MSG_EXT_INFO = 7,
    MSG_KEXINIT = 20, MSG_NEWKEYS = 21,
    MSG_KEX_ECDH_INIT = 30, MSG_KEX_ECDH_REPLY = 31,
    MSG_USERAUTH_REQUEST = 50, MSG_USERAUTH_FAILURE = 51, MSG_USERAUTH_SUCCESS = 52,
    MSG_USERAUTH_BANNER = 53,
    MSG_USERAUTH_INFO_REQUEST = 60,     // ou « changez de mot de passe », selon la méthode
    MSG_USERAUTH_INFO_RESPONSE = 61,
    MSG_GLOBAL_REQUEST = 80, MSG_REQUEST_SUCCESS = 81, MSG_REQUEST_FAILURE = 82,
    MSG_CHANNEL_OPEN = 90, MSG_CHANNEL_OPEN_CONFIRMATION = 91, MSG_CHANNEL_OPEN_FAILURE = 92,
    MSG_CHANNEL_WINDOW_ADJUST = 93, MSG_CHANNEL_DATA = 94, MSG_CHANNEL_EXTENDED_DATA = 95,
    MSG_CHANNEL_EOF = 96, MSG_CHANNEL_CLOSE = 97, MSG_CHANNEL_REQUEST = 98,
    MSG_CHANNEL_SUCCESS = 99, MSG_CHANNEL_FAILURE = 100,
};

// Pourquoi on raccroche (MSG_DISCONNECT)
enum { DISCONNECT_PROTOCOL_ERROR = 2, DISCONNECT_KEY_EXCHANGE_FAILED = 3,
       DISCONNECT_HOST_KEY_NOT_VERIFIABLE = 9, DISCONNECT_BY_APPLICATION = 11,
       DISCONNECT_NO_MORE_AUTH_METHODS = 14 };

#define PACKET_MAX 262144           // le plus gros paquet accepté, comme OpenSSH
#define EXIT_FAILED 255             // le code de retour de ssh quand lui-même échoue

// ── tools.c : composer un message ──
// Dans un message, un nombre fait 4 octets, poids fort d'abord, et un texte (« string »)
// est précédé de sa longueur. Un tampon grandit tout seul.
struct buffer {
    uint8_t *data;
    size_t length, size;
};
void buffer_start(struct buffer *b, int type);  // le vide, puis y met le type du message
void buffer_free(struct buffer *b);             // efface son contenu avant de le rendre
void put_byte(struct buffer *b, int value);
void put_number(struct buffer *b, uint32_t value);
void put_bytes(struct buffer *b, const void *data, size_t length);     // tels quels
void put_string(struct buffer *b, const void *data, size_t length);    // avec leur longueur
void put_text(struct buffer *b, const char *text);
// Un grand nombre positif (« mpint »), donné poids fort d'abord : sans zéros devant, mais
// avec un seul si son premier bit vaut 1, pour qu'il ne passe pas pour négatif
void put_big_number(struct buffer *b, const uint8_t *bytes, size_t length);

// ── tools.c : lire un message ──
// Ce qui vient du serveur n'est jamais cru sur parole : lire au-delà de la fin ne fait
// que lever `failed`, et rend des zéros. On vérifie `failed` une fois, à la fin.
struct reader {
    const uint8_t *data;
    size_t length, position;
    int failed;
};
int get_byte(struct reader *r);
uint32_t get_number(struct reader *r);
const uint8_t *get_string(struct reader *r, size_t *length);
// Un texte, copié et fini par 0, coupé s'il est trop long. Les octets nuls y deviennent
// des « ? » : il se compare sans piège avec strcmp.
void get_text(struct reader *r, char *text, size_t size);

// ── tools.c : le reste ──
extern int verbose;                             // -v : raconter ce qui se passe
__attribute__((format(printf, 1, 2))) void debug(const char *format, ...);
// Affiche « ssh: ... », remet la console en état, et quitte avec le code 255
__attribute__((format(printf, 1, 2), noreturn)) void fatal(const char *format, ...);
extern void (*on_exit_restore)(void);           // appelée par fatal, si elle existe
// Affiche un texte venu du serveur sans lui laisser la main sur l'écran : les
// séquences d'échappement et autres caractères de commande sont remplacés
void show_text(int fd, const void *text, size_t length);
size_t base64_encode(char *text, const uint8_t *bytes, size_t length);  // sans le 0 final
// Renvoie le nombre d'octets, ou -1 si ce n'est pas du base64
long base64_decode(uint8_t *bytes, size_t size, const char *text, size_t length);
// Compare sans s'arrêter à la première différence : le temps pris ne dit rien de
// l'endroit où deux sceaux diffèrent
int same_bytes(const void *a, const void *b, size_t length);
void wipe(void *secret, size_t length);          // efface pour de bon
void random_start(void);                        // à appeler une fois, avant tout le reste
void random_bytes(void *bytes, size_t length);
const br_prng_class **random_generator(void);   // le même, pour les fonctions de BearSSL
// Pose une question à la personne devant l'écran, même si l'entrée et la sortie sont
// des tubes. echo 0 : ce qu'elle tape ne s'affiche pas. Renvoie 0, ou -1 si elle
// renonce (Ctrl+C) ou s'il n'y a personne à qui demander.
int ask(const char *question, char *answer, size_t size, int echo);

// ── ed25519.c, poly1305.c ──
int ed25519_verify(const uint8_t key[32], const uint8_t signature[64],
                   const void *message, size_t length);         // 1 si elle est bonne
void poly1305(uint8_t tag[16], const void *message, size_t length, const uint8_t key[32]);

// ── hostkey.c : la clé du serveur ──
// Une clé publique voyage dans un « blob » : son type en texte, puis ses nombres.
// 1 si `signature` est bien celle de `data` par cette clé, avec l'algorithme convenu
int hostkey_verify(const char *algorithm, const uint8_t *blob, size_t blob_length,
                   const uint8_t *signature, size_t signature_length,
                   const void *data, size_t length);
// Le type d'une clé (« ssh-ed25519 »...), ou 0 si le blob est abîmé
const char *hostkey_type(const uint8_t *blob, size_t length, char *type, size_t size);
// Son empreinte, comme l'affiche OpenSSH : « SHA256: » et 43 caractères
#define FINGERPRINT_SIZE 64
void hostkey_fingerprint(const uint8_t *blob, size_t length, char text[FINGERPRINT_SIZE]);

// ── known.c : les serveurs déjà rencontrés ──
// Les algorithmes de signature à proposer au serveur, ceux des clés déjà connues pour
// lui en premier : on retombe ainsi sur la clé qu'on sait vérifier
void known_hosts_order(const char *host, int port, char *list, size_t size);
// Revient si la clé est celle qu'on connaît, ou si la personne accepte un serveur
// nouveau. Sinon s'arrête : une clé qui a changé est peut-être une attaque.
void known_hosts_check(const char *host, int port, const uint8_t *blob, size_t length);

// ── transport.c ──
// Se présente, échange les clés et vérifie le serveur. S'arrête en cas d'échec.
void transport_start(int fd, const char *host, int port);
void packet_send(const struct buffer *message);
// Le prochain message destiné aux étages du dessus : renvoie son type, et `r` est prêt
// à lire la suite. Le contenu reste valable jusqu'à la lecture suivante.
int packet_receive(struct reader *r);
int transport_buffered(void);       // un message est déjà là, en tout ou partie
void transport_stop(const char *reason);        // dit au revoir au serveur

// ── auth.c ──
void authenticate(const char *user, const char *host);

// ── session.c ──
// command : 0 pour un shell. terminal : 1 pour demander un terminal au serveur.
// Renvoie le code de retour de la commande.
int session_run(int fd, const char *command, int terminal);

#endif
