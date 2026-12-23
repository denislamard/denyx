// ssh : prouver qui on est (RFC 4252)
//
// La connexion est chiffrée et le serveur est le bon : on peut lui confier un mot de
// passe. Le serveur dit quelles preuves il accepte :
//   password               le mot de passe, envoyé tel quel dans la connexion chiffrée
//   keyboard-interactive   le serveur pose lui-même ses questions (RFC 4256) : le mot de
//                          passe le plus souvent, parfois un code en plus
//   publickey              une clé au lieu d'un mot de passe : pas encore possible ici
// On commence par la méthode « none », qui échoue presque toujours : la réponse
// contient la liste des méthodes permises.
#include <stdio.h>
#include <string.h>
#include "ssh.h"

#define TRIES 3                     // par méthode, comme OpenSSH

static char methods[256];           // ce que le serveur accepte encore
static int partial;                 // la dernière preuve était bonne, mais il en faut une autre

// Le prochain message qui nous concerne. Une « bannière » est un texte que le serveur
// veut montrer avant l'entrée : on l'affiche et on continue.
static int next_message(struct reader *r)
{
    for (;;) {
        int type = packet_receive(r);
        if (type != MSG_USERAUTH_BANNER)
            return type;
        size_t length;
        const uint8_t *text = get_string(r, &length);
        show_text(2, text, length);
    }
}

// 1 : accepté. 0 : refusé, et `methods` dit ce qui reste possible.
static int accepted(int type, struct reader *r)
{
    if (type == MSG_USERAUTH_SUCCESS)
        return 1;
    if (type != MSG_USERAUTH_FAILURE)
        fatal("unexpected answer (%d) while logging in", type);
    get_text(r, methods, sizeof(methods));
    partial = get_byte(r);
    return 0;
}

static int offered(const char *method)
{
    size_t length = strlen(method);
    for (const char *p = methods; *p;) {
        size_t n = strcspn(p, ",");
        if (n == length && !strncmp(p, method, n))
            return 1;
        p += n + (p[n] == ',');
    }
    return 0;
}

static void start_request(struct buffer *m, const char *user, const char *method)
{
    buffer_start(m, MSG_USERAUTH_REQUEST);
    put_text(m, user);
    put_text(m, "ssh-connection");      // ce qu'on veut faire une fois entré
    put_text(m, method);
}

// Une question venue du serveur : pas plus de confiance que dans le reste
static void copy_question(char *to, size_t size, const uint8_t *text, size_t length)
{
    size_t n = 0;
    for (size_t i = 0; i < length && n + 1 < size; i++)
        if (text[i] != '\r')
            to[n++] = text[i] == '\n' || text[i] == '\t' || (text[i] >= ' ' && text[i] != 127)
                    ? (char)text[i] : '?';
    to[n] = 0;
}

static int try_password(const char *user, const char *host)
{
    struct buffer m = { 0 };
    struct reader r;
    char question[400], password[256];
    snprintf(question, sizeof(question), "%s@%s's password: ", user, host);
    if (ask(question, password, sizeof(password), 0) < 0)
        fatal("no password given");
    start_request(&m, user, "password");
    put_byte(&m, 0);                    // 0 : ce n'est pas un changement de mot de passe
    put_text(&m, password);
    wipe(password, sizeof(password));
    packet_send(&m);
    buffer_free(&m);                    // efface la copie du mot de passe
    int type = next_message(&r);
    if (type == MSG_USERAUTH_INFO_REQUEST)      // ici ce numéro veut dire « il a expiré »
        fatal("the server wants a new password: change it on the server first");
    return accepted(type, &r);
}

static int try_questions(const char *user)
{
    struct buffer m = { 0 };
    struct reader r;
    start_request(&m, user, "keyboard-interactive");
    put_text(&m, "");                   // langue
    put_text(&m, "");                   // sous-méthodes : au choix du serveur
    packet_send(&m);
    for (;;) {
        int type = next_message(&r);
        if (type != MSG_USERAUTH_INFO_REQUEST) {
            buffer_free(&m);
            return accepted(type, &r);
        }
        // Un titre, une consigne, puis des questions, chacune disant si la réponse peut
        // s'afficher pendant la frappe
        size_t length;
        const uint8_t *text = get_string(&r, &length);
        if (length) {
            show_text(2, text, length);
            show_text(2, "\n", 1);
        }
        text = get_string(&r, &length);
        if (length) {
            show_text(2, text, length);
            show_text(2, "\n", 1);
        }
        get_string(&r, &length);        // langue
        uint32_t count = get_number(&r);
        if (r.failed || count > 32)
            fatal("the server's questions cannot be read");
        buffer_start(&m, MSG_USERAUTH_INFO_RESPONSE);
        put_number(&m, count);
        for (uint32_t i = 0; i < count; i++) {
            char question[400], answer[256];
            text = get_string(&r, &length);
            int echo = get_byte(&r);
            if (r.failed)
                fatal("the server's questions cannot be read");
            copy_question(question, sizeof(question), text, length);
            if (ask(question, answer, sizeof(answer), echo) < 0)
                fatal("no answer given");
            put_text(&m, answer);
            wipe(answer, sizeof(answer));
        }
        packet_send(&m);
        buffer_free(&m);
    }
}

void authenticate(const char *user, const char *host)
{
    struct buffer m = { 0 };
    struct reader r;
    buffer_start(&m, MSG_SERVICE_REQUEST);
    put_text(&m, "ssh-userauth");
    packet_send(&m);
    if (packet_receive(&r) != MSG_SERVICE_ACCEPT)
        fatal("%s does not let users log in", host);

    start_request(&m, user, "none");
    packet_send(&m);
    buffer_free(&m);
    if (accepted(next_message(&r), &r))
        return;
    debug("the server accepts: %s", methods);

    int questions = 0, passwords = 0;
    for (;;) {
        int ok;
        if (offered("keyboard-interactive") && questions < TRIES) {
            questions++;
            ok = try_questions(user);
        } else if (offered("password") && passwords < TRIES) {
            passwords++;
            ok = try_password(user, host);
        } else
            break;
        if (ok)
            return;
        if (partial)                    // une étape de passée : on repart pour la suivante
            questions = passwords = 0;
        else
            fprintf(stderr, "Permission denied, please try again.\n");
    }
    if (offered("publickey") && !offered("password") && !offered("keyboard-interactive"))
        fatal("%s only accepts keys, not passwords: ssh cannot log in with a key yet", host);
    fatal("permission denied (the server accepts: %s)", methods[0] ? methods : "nothing");
}
