// ssh : la session (RFC 4254)
//
// Une fois entré, on ouvre un « canal » : un tuyau dans la connexion, où passent ce
// qu'on tape et ce que le programme distant affiche. On y demande un terminal (pour un
// usage au clavier), puis un shell ou une commande.
//
// Chaque côté annonce une « fenêtre » : le nombre d'octets qu'il accepte encore de
// recevoir. Elle diminue à chaque envoi, et celui qui reçoit la rouvre quand il a
// traité les données. Un programme bavard ne peut donc pas noyer un lecteur lent.
//
// Il faut surveiller deux choses à la fois, le clavier et le réseau : c'est poll qui
// attend, et dit lequel est prêt.
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <denyx/system.h>
#include <denyx/text.h>
#include "ssh.h"

#define WINDOW (2u << 20)           // ce qu'on accepte de recevoir d'avance : 2 Mo
#define PACKET 32768                // et le plus gros morceau à la fois
#define CHUNK 16384                 // ce qu'on envoie au plus par message
#define LINE 1024                   // une ligne tapée sans terminal distant

static uint32_t remote_channel;     // le numéro du canal chez le serveur ; chez nous, 0
static uint32_t remote_window, remote_packet;
static uint32_t local_window;
static int reply;                   // réponse à notre dernière demande : 1 oui, 2 non
static int opened, closed, close_sent, end_sent;
static int exit_code = EXIT_FAILED; // sans nouvelle du serveur : un échec
static char exit_signal[32];
static int terminal;                // un terminal a été obtenu
static int application_keys;        // le programme distant veut l'autre jeu de flèches
static struct buffer message;

// ── Ce qui arrive ──
// Le programme distant peut demander que les flèches envoient ESC O A au lieu de
// ESC [ A (vim, less le font) : ESC [ ? 1 h l'allume, ESC [ ? 1 l l'éteint. On suit ces
// deux séquences dans ce qui passe, sans rien y changer.
static void watch_key_mode(const uint8_t *data, size_t length)
{
    static int state;               // 0 texte, 1 ESC, 2 ESC [, 3 ESC [ ?
    static unsigned number;
    static int wanted;              // le mode 1 est dans la liste
    for (size_t i = 0; i < length; i++) {
        uint8_t c = data[i];
        if (c == 27)
            state = 1;
        else if (state == 1)
            state = c == '[' ? 2 : 0;
        else if (state == 2) {
            state = c == '?' ? 3 : 0;
            number = 0;
            wanted = 0;
        } else if (state == 3) {
            if (c >= '0' && c <= '9')
                number = number < 100000 ? number * 10 + (c - '0') : number;
            else {
                wanted |= number == 1;
                number = 0;
                if (c != ';') {
                    if (wanted && (c == 'h' || c == 'l'))
                        application_keys = c == 'h';
                    state = 0;
                }
            }
        }
    }
}

static void leave_terminal(void)
{
    if (!terminal)
        return;
    // Si la connexion tombe au milieu de vim, l'écran doit revenir comme avant : ses
    // réglages défaits (ESC [ ! p : la zone qui défile, les couleurs, le curseur...), et
    // le premier écran
    static const char reset[] = "\033[!p\033[?1049l";
    if (isatty(1))                      // pas dans un fichier, avec « ssh -t ... > fichier »
        write_all(1, reset, sizeof(reset) - 1);
    terminal = 0;
}

// Pour un terminal, « \n » veut dire « une ligne plus bas, même colonne » : c'est le
// serveur qui ajoute « \r » quand il veut aussi revenir au début. Pour la console de
// denyx, « \n » fait les deux. On le remplace donc par ESC D, qui ne fait que descendre.
// Sans cela, tout ce que les programmes en plein écran dessinent en descendant d'une
// ligne serait décalé.
static int write_terminal(int fd, const uint8_t *data, size_t length)
{
    static uint8_t translated[2 * CHUNK];
    while (length) {
        size_t n = 0, used = 0;
        for (; used < length && n + 2 <= sizeof(translated); used++) {
            if (data[used] == '\n') {
                translated[n++] = 27;
                translated[n++] = 'D';
            } else
                translated[n++] = data[used];
        }
        if (write_all(fd, translated, n) < 0)
            return -1;
        data += used;
        length -= used;
    }
    return 0;
}

// kill, ou la console qu'on ferme : rendre l'écran avant de partir
static void on_stop(int signal)
{
    (void)signal;
    leave_terminal();
    _exit(EXIT_FAILED);
}

static void output(int fd, const uint8_t *data, size_t length)
{
    static int console[3] = { -1, -1, -1 };     // cette sortie est-elle la console ?
    if (console[fd] < 0)
        console[fd] = isatty(fd);
    if (terminal)
        watch_key_mode(data, length);
    // Dans un fichier ou un tube, les octets restent tels que le serveur les envoie
    int translate = terminal && console[fd];
    if ((translate ? write_terminal(fd, data, length) : write_all(fd, data, length)) < 0) {
        // Personne ne lit plus (« ssh serveur commande | head ») : finir sans bruit
        leave_terminal();
        exit(EXIT_FAILED);
    }
}

static void send_simple(int type)       // un message qui ne porte que le numéro du canal
{
    buffer_start(&message, type);
    put_number(&message, remote_channel);
    packet_send(&message);
}

// Après des données reçues : rouvrir la fenêtre quand elle est à moitié consommée
static void received(size_t length)
{
    if (length > local_window)
        fatal("the server sent more than it was allowed to");
    local_window -= (uint32_t)length;
    if (local_window < WINDOW / 2) {
        buffer_start(&message, MSG_CHANNEL_WINDOW_ADJUST);
        put_number(&message, remote_channel);
        put_number(&message, WINDOW - local_window);
        packet_send(&message);
        local_window = WINDOW;
    }
}

static void handle(int type, struct reader *r)
{
    size_t length;
    const uint8_t *data;
    char name[64];
    switch (type) {
    case MSG_CHANNEL_OPEN_CONFIRMATION:
        get_number(r);
        remote_channel = get_number(r);
        remote_window = get_number(r);
        remote_packet = get_number(r);
        if (r->failed || remote_packet < 64)
            fatal("the server's answer cannot be read");
        opened = 1;
        break;
    case MSG_CHANNEL_OPEN_FAILURE: {
        char reason[200];
        get_number(r);
        get_number(r);
        get_text(r, reason, sizeof(reason));
        for (char *c = reason; *c; c++)
            if ((unsigned char)*c < ' ' || *c == 127)
                *c = ' ';
        fatal("the server refuses to open a session%s%s", reason[0] ? ": " : "", reason);
    }
    case MSG_CHANNEL_SUCCESS:
        reply = 1;
        break;
    case MSG_CHANNEL_FAILURE:
        reply = 2;
        break;
    case MSG_CHANNEL_DATA:              // ce que le programme écrit sur sa sortie
        get_number(r);
        data = get_string(r, &length);
        if (r->failed)
            fatal("the server sent a damaged message");
        output(1, data, length);
        received(length);
        break;
    case MSG_CHANNEL_EXTENDED_DATA: {   // code 1 : sur sa sortie d'erreur
        get_number(r);
        uint32_t code = get_number(r);
        data = get_string(r, &length);
        if (r->failed)
            fatal("the server sent a damaged message");
        if (code == 1)
            output(2, data, length);
        received(length);
        break;
    }
    case MSG_CHANNEL_WINDOW_ADJUST: {
        get_number(r);
        uint32_t more = get_number(r);
        remote_window = more > UINT32_MAX - remote_window ? UINT32_MAX : remote_window + more;
        break;
    }
    case MSG_CHANNEL_REQUEST: {
        get_number(r);
        get_text(r, name, sizeof(name));
        int wants_reply = get_byte(r);
        if (!strcmp(name, "exit-status"))       // le code de retour de la commande
            exit_code = (int)(get_number(r) & 0xFF);
        else if (!strcmp(name, "exit-signal"))  // ou le signal qui l'a tuée
            get_text(r, exit_signal, sizeof(exit_signal));
        else if (wants_reply)
            send_simple(MSG_CHANNEL_FAILURE);
        break;
    }
    case MSG_CHANNEL_EOF:               // il n'écrira plus rien ; la fermeture suit
        break;
    case MSG_CHANNEL_CLOSE:
        if (!close_sent) {
            send_simple(MSG_CHANNEL_CLOSE);
            close_sent = 1;
        }
        closed = 1;
        break;
    case MSG_GLOBAL_REQUEST: {          // des demandes qui ne nous concernent pas : « non »
        get_text(r, name, sizeof(name));
        if (get_byte(r)) {
            buffer_start(&message, MSG_REQUEST_FAILURE);
            packet_send(&message);
        }
        break;
    }
    case MSG_CHANNEL_OPEN: {            // le serveur veut ouvrir un canal vers nous : non
        get_text(r, name, sizeof(name));
        uint32_t theirs = get_number(r);
        buffer_start(&message, MSG_CHANNEL_OPEN_FAILURE);
        put_number(&message, theirs);
        put_number(&message, 1);        // « interdit »
        put_text(&message, "");
        put_text(&message, "");
        packet_send(&message);
        break;
    }
    default:
        debug("message %d ignored", type);
    }
}

// Attend la réponse à une demande, en traitant ce qui arrive entre-temps
static int wait_reply(void)
{
    struct reader r;
    reply = 0;
    while (!reply && !closed)
        handle(packet_receive(&r), &r);
    return reply == 1;
}

static void request(const char *name)
{
    buffer_start(&message, MSG_CHANNEL_REQUEST);
    put_number(&message, remote_channel);
    put_text(&message, name);
    put_byte(&message, 1);              // on veut une réponse
}

// ── Ce qu'on envoie ──
static void send_data(const void *data, size_t length)
{
    buffer_start(&message, MSG_CHANNEL_DATA);
    put_number(&message, remote_channel);
    put_string(&message, data, length);
    packet_send(&message);
    remote_window -= (uint32_t)length;
}

static void send_end(void)              // on n'enverra plus rien : la fin de son entrée
{
    if (!end_sent && !close_sent)
        send_simple(MSG_CHANNEL_EOF);
    end_sent = 1;
}

// Une touche, telle qu'un terminal l'envoie. Renvoie le nombre d'octets.
static size_t key_bytes(int key, char *bytes)
{
    const char *sequence = 0;
    switch (key) {
    case '\n':        sequence = "\r"; break;           // Entrée envoie « retour chariot »
    case '\b':        sequence = "\177"; break;         // et Retour arrière, « DEL »
    case KEY_UP:      sequence = application_keys ? "\033OA" : "\033[A"; break;
    case KEY_DOWN:    sequence = application_keys ? "\033OB" : "\033[B"; break;
    case KEY_RIGHT:   sequence = application_keys ? "\033OC" : "\033[C"; break;
    case KEY_LEFT:    sequence = application_keys ? "\033OD" : "\033[D"; break;
    case KEY_HOME:    sequence = application_keys ? "\033OH" : "\033[H"; break;
    case KEY_END:     sequence = application_keys ? "\033OF" : "\033[F"; break;
    case KEY_DELETE:  sequence = "\033[3~"; break;
    case KEY_PAGE_UP: sequence = "\033[5~"; break;
    case KEY_PAGE_DOWN: sequence = "\033[6~"; break;
    }
    if (sequence) {
        size_t n = strlen(sequence);
        memcpy(bytes, sequence, n);
        return n;
    }
    if (key < 0 || key >= KEY_UP)       // KEY_RESUMED, ou une erreur
        return 0;
    return put_character((uint32_t)key, bytes);         // en UTF-8
}

// Une touche du clavier. Tout part chez le serveur, Ctrl+C compris : c'est le programme
// distant qu'il doit arrêter, pas ssh. Seule exception, comme avec OpenSSH : « ~. » en
// début de ligne coupe la connexion, pour sortir d'une session qui ne répond plus.
// Renvoie 0 pour couper.
static int send_key(void)
{
    static int line_start = 1, tilde;
    char bytes[8];
    int key = read_key();
    if (tilde) {
        tilde = 0;
        if (key == '.')
            return 0;
        if (key != '~')
            send_data("~", 1);
    } else if (key == '~' && line_start) {
        tilde = 1;
        return 1;
    }
    size_t n = key_bytes(key, bytes);
    if (n)
        send_data(bytes, n);
    line_start = key == '\n';
    return 1;
}

// L'entrée quand ce n'est pas le clavier d'un terminal : un tube, un fichier, ou des
// lignes tapées. 0 à la fin.
static int send_input(void)
{
    static char buffer[CHUNK];
    size_t most = sizeof(buffer);
    if (most > remote_window)
        most = remote_window;
    if (most > remote_packet - 64)
        most = remote_packet - 64;
    ssize_t n = read(0, buffer, most);
    if (n < 0 && errno == EINTR)
        return 1;
    if (n <= 0)
        return 0;
    send_data(buffer, (size_t)n);
    return 1;
}

// L'entrée est notre console, mais sans terminal distant (« ssh serveur cat », tapé
// tel quel). Personne là-bas ne montrera ce qu'on tape ni ne corrigera la ligne : on
// s'en charge, touche par touche, et la ligne part à Entrée. Un simple read attendrait
// la fin de la ligne, et rien de ce qui arrive ne s'afficherait pendant ce temps.
// Ctrl+C arrête ssh, comme n'importe quel programme. 0 à la fin : Ctrl+D sur une ligne
// vide.
static int send_typed_line(void)
{
    static char line[LINE];
    static size_t length;
    static int console = -1;
    if (console < 0)
        console = open("/dev/console", O_WRONLY);
    int key = read_key();
    if (key == 4) {                     // Ctrl+D : ce qui est tapé part tel quel
        if (!length)
            return 0;
        send_data(line, length);
        length = 0;
    } else if (key == '\n') {
        line[length++] = '\n';
        write_all(console, "\n", 1);
        send_data(line, length);
        length = 0;
    } else if (key == '\b') {
        int erased = 0;
        while (length && (erased++, (line[--length] & 0xC0) == 0x80))
            ;                           // un caractère entier, pas un octet
        if (erased)
            write_all(console, "\b \b", 3);
    } else if (key >= ' ' && key < KEY_UP && key != 127 && length + 5 <= sizeof(line)) {
        size_t n = put_character((uint32_t)key, line + length);
        write_all(console, line + length, n);
        length += n;
    }
    return 1;
}

int session_run(int fd, const char *command, int want_terminal)
{
    struct reader r;
    buffer_start(&message, MSG_CHANNEL_OPEN);
    put_text(&message, "session");
    put_number(&message, 0);            // notre numéro pour ce canal
    put_number(&message, WINDOW);
    put_number(&message, PACKET);
    packet_send(&message);
    local_window = WINDOW;
    while (!opened)
        handle(packet_receive(&r), &r);

    if (want_terminal) {
        // Le serveur doit connaître la taille de l'écran, et ce que notre console
        // comprend : elle suit les séquences de « xterm », le plus répandu des terminaux
        int columns = 80, rows = 24;
        if (console_size(1, &columns, &rows) < 0)
            console_size(0, &columns, &rows);
        const char *kind = getenv("TERM");
        request("pty-req");
        put_text(&message, kind && *kind ? kind : "xterm");
        put_number(&message, (uint32_t)columns);
        put_number(&message, (uint32_t)rows);
        put_number(&message, 0);        // la taille en pixels : sans intérêt
        put_number(&message, 0);
        put_string(&message, "", 1);    // réglages du terminal : aucun (un octet nul)
        packet_send(&message);
        if (wait_reply())
            terminal = 1;
        else
            fprintf(stderr, "ssh: the server refuses to give a terminal\n");
    }
    request(command ? "exec" : "shell");
    if (command)
        put_text(&message, command);
    packet_send(&message);
    if (!wait_reply() && !closed)
        fatal("the server refuses to run %s", command ? "this command" : "a shell");

    int keyboard = terminal && isatty(0);
    int typed = !terminal && isatty(0);
    // Une ligne tapée part d'un coup : il faut que le serveur ait la place de la recevoir
    uint32_t room = typed ? LINE : 1;
    if (terminal) {
        on_exit_restore = leave_terminal;
        // Ctrl+C et Ctrl+Z ne sont pas pour nous : ignorés ici, le noyau nous les donne
        // comme des touches ordinaires
        signal(SIGINT, SIG_IGN);
        signal(SIGTSTP, SIG_IGN);
        signal(SIGTERM, on_stop);
        signal(SIGHUP, on_stop);
    }
    int input_open = 1;
    while (!closed) {
        // L'entrée n'est surveillée que si le serveur peut encore en recevoir
        struct pollfd list[2] = {
            { input_open && remote_window >= room ? 0 : -1, POLLIN, 0 },
            { fd, POLLIN, 0 },
        };
        // Un message déjà reçu n'attend pas ; sinon, dormir jusqu'à ce qu'il se passe
        // quelque chose
        int buffered = transport_buffered();
        if (poll(list, 2, buffered ? 0 : -1) < 0 && errno != EINTR)
            fatal("poll: %s", strerror(errno));
        if (buffered || list[1].revents)
            handle(packet_receive(&r), &r);
        if (!closed && list[0].fd == 0 && list[0].revents) {
            if (keyboard ? !send_key() : typed ? !send_typed_line() : !send_input()) {
                input_open = 0;
                if (keyboard) {         // « ~. » : on était au milieu d'une ligne
                    write_all(1, "\n", 1);
                    break;
                }
                send_end();
            }
        }
    }
    leave_terminal();
    buffer_free(&message);
    if (exit_signal[0]) {
        for (char *c = exit_signal; *c; c++)
            if ((unsigned char)*c < ' ' || *c == 127)
                *c = '?';
        fprintf(stderr, "ssh: the remote program was killed by signal %s\n", exit_signal);
    }
    return exit_code;
}
