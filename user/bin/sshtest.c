// sshtest : éprouve poll() et le client ssh (make test-ssh)
//
// Trois parties :
//   1. les deux calculs écrits pour ssh (Ed25519, Poly1305), avec les exemples de
//      leurs RFC, dont la réponse est connue ;
//   2. poll(), sur des tubes, une socket et la console ;
//   3. /bin/ssh lui-même, lancé comme le ferait le shell, contre le serveur de test
//      qemu/ssh_server.py. QEMU le fait répondre à l'adresse 10.0.2.100, sur plusieurs
//      ports : chacun a ses réglages (voir test-ssh dans qemu/makefile).
//
// ssh pose ses questions (« yes/no », le mot de passe) à un programme quand
// SSH_ASKPASS en nomme un. Ce programme, c'est encore sshtest : lancé avec une question
// en argument, il écrit la réponse et note la question dans un fichier.
//
// Le compte du serveur de test (test / not-a-secret) n'existe que dans ce serveur, qui
// ne lance aucun vrai programme : ce mot de passe n'ouvre rien.
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <denyx/network.h>
#include <denyx/system.h>

// Les deux calculs, pris tels quels dans le dossier de ssh
#include "ssh/ed25519.c"
#include "ssh/poly1305.c"

#define CHECK(ok) do { if (!(ok)) fail(__LINE__, #ok); } while (0)
#define SERVER "10.0.2.100"
#define HOME "/tmp/sshtest"
#define QUESTIONS HOME "/questions"
#define KNOWN HOME "/.ssh/known_hosts"

static void fail(int line, const char *what)
{
    printf("ssh test FAILED, line %d: %s\n", line, what);
    exit(1);
}

// ── 1. Les exemples des RFC ──
// « 0a1b... » en octets ; renvoie leur nombre
static size_t unhex(const char *text, uint8_t *bytes)
{
    size_t n = 0;
    for (; text[0] && text[1]; text += 2) {
        unsigned value = 0;
        CHECK(sscanf(text, "%2x", &value) == 1);
        bytes[n++] = (uint8_t)value;
    }
    return n;
}

static void check_poly1305(const char *key_text, const char *message_text, size_t repeat,
                           const char *tag_text)
{
    static uint8_t message[4096];
    uint8_t key[32], wanted[16], tag[16], one[64];
    CHECK(unhex(key_text, key) == 32 && unhex(tag_text, wanted) == 16);
    size_t size = unhex(message_text, one), length = 0;
    for (size_t i = 0; i < repeat; i++, length += size)
        memcpy(message + length, one, size);
    poly1305(tag, message, length, key);
    CHECK(!memcmp(tag, wanted, 16));
}

// L'ordre du groupe d'Ed25519, petit bout en premier
static const uint8_t order[32] = {
    0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10,
};

static void check_ed25519(const char *key_text, const char *message_text, const char *signature_text)
{
    uint8_t key[32], message[64], signature[64], other[64];
    CHECK(unhex(key_text, key) == 32 && unhex(signature_text, signature) == 64);
    size_t length = unhex(message_text, message);
    CHECK(ed25519_verify(key, signature, message, length) == 1);

    // Un seul bit changé, n'importe où : la signature ne vaut plus rien
    for (int bit = 0; bit < 512; bit += 37) {
        memcpy(other, signature, 64);
        other[bit / 8] ^= (uint8_t)(1 << (bit % 8));
        CHECK(ed25519_verify(key, other, message, length) == 0);
    }
    for (int bit = 0; bit < 256; bit += 29) {
        memcpy(other, key, 32);
        other[bit / 8] ^= (uint8_t)(1 << (bit % 8));
        CHECK(ed25519_verify(other, signature, message, length) == 0);
    }
    message[0] ^= 1;
    CHECK(ed25519_verify(key, signature, message, length ? length : 1) == 0);
    message[0] ^= 1;

    // La seconde moitié plus l'ordre du groupe : la même signature écrite autrement.
    // L'accepter permettrait de fabriquer une seconde signature valable sans la clé.
    memcpy(other, signature, 64);
    unsigned carry = 0;
    for (int i = 0; i < 32; i++) {
        carry += other[32 + i] + order[i];
        other[32 + i] = (uint8_t)carry;
        carry >>= 8;
    }
    CHECK(!carry && ed25519_verify(key, other, message, length) == 0);
}

static void test_vectors(void)
{
    // RFC 8439, 2.5.2
    check_poly1305("85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b",
                   "43727970746f6772617068696320466f72756d2052657365617263682047726f7570", 1,
                   "a8061dc1305136c6c22b8baf0c0127a9");
    // Les cas qui font courir les retenues le plus loin, calculés par la bibliothèque
    // « cryptography » de Python
    check_poly1305("ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
                   "ff", 16, "fbffff17faffff17faffff17faffff17");
    check_poly1305("ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
                   "ff", 17, "7cfe7ff768f81f2763f8bf565df85f86");
    check_poly1305("ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
                   "ff", 255, "c80cb43844f387946e5aa6085bdf67da");
    check_poly1305("ffffffffffffffffffffffffffffffff00000000000000000000000000000000",
                   "ff", 4096, "2927279b4c1d3e6b93286238199e131a");
    check_poly1305("85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b",
                   "", 0, "0103808afb0db2fd4abff6af4149f51b");

    // RFC 8032, 7.1 : TEST 1, TEST 2, TEST 3 et TEST SHA(abc)
    check_ed25519("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
                  "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
                  "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b");
    check_ed25519("3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
                  "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
                  "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00");
    check_ed25519("fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
                  "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac"
                  "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a");
    check_ed25519("ec172b93ad5e563bf4932c70e1245034c35467ef2efd4d64ebf819683467e2bf",
                  "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
                  "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f",
                  "dc2a4459e7369633a52b1bf277839a00201009a3efbf3ecb69bea2186c26b589"
                  "09351fc9ac90b3ecfdfbc7c66431e0303dca179c138ac17ad9bef1177331a704");
    printf("ssh test: Ed25519 and Poly1305 give the answers of their RFC\n");
}

// ── 2. poll ──
static int wait_child(pid_t pid)
{
    int status = -1;
    CHECK(waitpid(pid, &status, 0) == pid);
    return status;
}

static volatile sig_atomic_t alarms;

static void on_alarm(int signal)
{
    (void)signal;
    alarms++;
}

static void test_poll(void)
{
    int ends[2];
    char c;
    CHECK(pipe(ends) == 0);
    struct pollfd both[2] = { { ends[0], POLLIN, 0 }, { ends[1], POLLOUT, 0 } };

    // Un tube vide : rien à lire, de la place pour écrire
    CHECK(poll(both, 2, 0) == 1 && !both[0].revents && both[1].revents == POLLOUT);
    CHECK(poll(both, 1, 0) == 0);

    // Attendre 150 ms pour rien : ni trop court, ni beaucoup trop long
    long start = clock_us();
    CHECK(poll(both, 1, 150) == 0);
    long spent = clock_us() - start;
    CHECK(spent >= 150000 && spent < 400000);

    // Un octet écrit se voit ; une fois lu, plus rien
    CHECK(write(ends[1], "x", 1) == 1);
    CHECK(poll(both, 2, -1) == 2 && both[0].revents == POLLIN && both[1].revents == POLLOUT);
    CHECK(read(ends[0], &c, 1) == 1 && c == 'x' && poll(both, 1, 0) == 0);

    // Un tube plein n'est plus prêt pour écrire. Octet par octet : écrire plus que la
    // place restante ferait attendre, et personne ne lit.
    long filled = 0;
    while (poll(&both[1], 1, 0) == 1) {
        CHECK(both[1].revents == POLLOUT && write(ends[1], "z", 1) == 1);
        CHECK(++filled <= 1 << 20);
    }
    CHECK(filled >= 512 && poll(both, 2, 0) == 1 && both[0].revents == POLLIN && !both[1].revents);
    static char block[4096];
    while (filled > 0) {
        ssize_t n = read(ends[0], block, sizeof(block));
        CHECK(n > 0);
        filled -= n;
    }
    CHECK(poll(both, 2, 0) == 1 && !both[0].revents && both[1].revents == POLLOUT);

    // Un enfant écrit dans 200 ms : poll dort jusque-là, sans limite de temps
    pid_t child = fork();
    CHECK(child >= 0);
    if (child == 0) {
        sleep_ms(200);
        _exit(write(ends[1], "y", 1) == 1 ? 0 : 1);
    }
    start = clock_us();
    CHECK(poll(both, 1, -1) == 1 && both[0].revents == POLLIN);
    CHECK(clock_us() - start >= 150000 && wait_child(child) == 0);
    CHECK(read(ends[0], &c, 1) == 1 && c == 'y');

    // Un enfant écrit d'un coup bien plus que le tube ne contient : il s'endort dès que
    // le tube est plein, et poll doit quand même apprendre qu'il y a de quoi lire
    CHECK((child = fork()) >= 0);
    if (child == 0) {
        static char much[50000];
        sleep_ms(100);
        _exit(write_all(ends[1], much, sizeof(much)) < 0);
    }
    start = clock_us();
    for (long left = 50000; left > 0;) {
        CHECK(poll(both, 1, 5000) == 1 && both[0].revents == POLLIN);
        CHECK(clock_us() - start < 2000000);    // prévenu tout de suite, pas à la limite de temps
        ssize_t n = read(ends[0], block, sizeof(block));
        CHECK(n > 0);
        left -= n;
    }
    CHECK(wait_child(child) == 0 && poll(both, 1, 0) == 0);

    // L'autre bout fermé : la fin se lit tout de suite, et c'est dit
    close(ends[1]);
    CHECK(poll(both, 1, -1) == 1 && (both[0].revents & POLLHUP));
    CHECK(read(ends[0], &c, 1) == 0);

    // Un numéro qui n'est pas un fichier ouvert, une entrée ignorée, un fichier ordinaire
    int file = open("/etc/passwd", O_RDONLY);
    CHECK(file >= 0);
    struct pollfd odd[3] = { { 99, POLLIN, 0 }, { -1, POLLIN, 7 }, { file, POLLIN | POLLOUT, 0 } };
    CHECK(poll(odd, 3, 0) == 2 && odd[0].revents == POLLNVAL && odd[1].revents == 0);
    CHECK(odd[2].revents == (POLLIN | POLLOUT));
    close(file);
    close(ends[0]);
    CHECK(poll(0, 0, 20) == 0);                 // aucune entrée : une simple attente

    // Un signal réveille poll
    CHECK(pipe(ends) == 0);
    child = fork();
    CHECK(child >= 0);
    if (child == 0) {
        struct pollfd one = { ends[0], POLLIN, 0 };
        signal(SIGALRM, on_alarm);
        alarm_ms(100);
        int result = poll(&one, 1, -1);         // rien n'arrivera jamais dans ce tube
        _exit(result == -1 && errno == EINTR && alarms == 1 ? 0 : 1);
    }
    CHECK(wait_child(child) == 0);
    close(ends[0]);
    close(ends[1]);

    // La console, quand personne ne tape : rien à lire
    struct pollfd keyboard = { 0, POLLIN, 0 };
    if (isatty(0))
        CHECK(poll(&keyboard, 1, 0) == 0);
    printf("ssh test: poll works on pipes, files and the console\n");
}

// Une socket : le serveur SSH parle le premier, donc il y a bientôt de quoi lire
static void test_poll_socket(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct in_addr address;
    CHECK(fd >= 0 && inet_aton(SERVER, &address));
    struct sockaddr_in to = make_address(address.s_addr, 22);
    CHECK(connect(fd, (struct sockaddr *)&to, sizeof(to)) == 0);
    struct pollfd one = { fd, POLLIN | POLLOUT, 0 };
    CHECK(poll(&one, 1, 5000) == 1 && (one.revents & POLLOUT));
    one.events = POLLIN;
    CHECK(poll(&one, 1, 10000) == 1 && one.revents == POLLIN);
    char hello[8] = "";
    CHECK(read(fd, hello, 8) == 8 && !memcmp(hello, "SSH-2.0-", 8));
    // On raccroche : le serveur s'en va, et la fin se voit
    CHECK(shutdown(fd, SHUT_WR) == 0);
    char rest[256];
    for (int tries = 0; tries < 100; tries++) {
        CHECK(poll(&one, 1, 10000) == 1 && (one.revents & POLLIN));
        if (read(fd, rest, sizeof(rest)) <= 0)
            break;
    }
    close(fd);
    printf("ssh test: poll works on a socket\n");
}

// ── 3. ssh ──
struct result {
    int code;                   // le code de retour de ssh
    char *out, *err;            // ce qu'il a écrit, terminé par un 0
    size_t out_size, err_size;
};

// Lance « ssh <arguments> ». `mode` choisit les réponses à ses questions (voir
// answer). `input` va sur son entrée ; 0 : /dev/null.
static struct result ssh(const char *mode, const void *input, size_t input_size,
                         const char *arguments)
{
    static char text[512];
    char *argv[32] = { "ssh" };
    int argc = 1;
    CHECK(strlen(arguments) < sizeof(text));
    strcpy(text, arguments);
    for (char *word = strtok(text, " "); word; word = strtok(0, " ")) {
        CHECK(argc < 31);
        argv[argc++] = word;
    }
    argv[argc] = 0;

    int in[2] = { -1, -1 }, out[2], err[2];
    CHECK(pipe(out) == 0 && pipe(err) == 0 && (!input || pipe(in) == 0));
    pid_t child = fork();
    CHECK(child >= 0);
    if (child == 0) {
        int source = input ? in[0] : open("/dev/null", O_RDONLY);
        dup2(source, 0);
        dup2(out[1], 1);
        dup2(err[1], 2);
        for (int fd = 3; fd < 20; fd++)
            close(fd);
        setenv("HOME", HOME, 1);
        setenv("SSH_ASKPASS", "/bin/sshtest", 1);
        setenv("SSHTEST_MODE", mode, 1);
        unsetenv("TERM");
        execv("/bin/ssh", argv);
        _exit(126);
    }
    close(out[1]);
    close(err[1]);
    // Un autre enfant remplit l'entrée, pendant qu'on vide les sorties : à tout faire
    // soi-même à la suite, on resterait bloqué dès qu'un tube est plein
    pid_t writer = -1;
    if (input) {
        close(in[0]);
        CHECK((writer = fork()) >= 0);
        if (writer == 0) {
            close(out[0]);
            close(err[0]);
            _exit(write_all(in[1], input, input_size) < 0);
        }
        close(in[1]);
    }

    struct result r = { 0 };
    struct pollfd list[2] = { { out[0], POLLIN, 0 }, { err[0], POLLIN, 0 } };
    size_t room[2] = { 0, 0 };
    char **data[2] = { &r.out, &r.err };
    size_t *size[2] = { &r.out_size, &r.err_size };
    while (list[0].fd >= 0 || list[1].fd >= 0) {
        if (poll(list, 2, 60000) <= 0) {
            // Rien depuis une minute : dire où ssh en était aide à comprendre
            if (r.err)
                r.err[r.err_size] = 0;
            printf("ssh %s: nothing for a minute, after %zu bytes; it said: %s\n", arguments,
                   r.out_size, r.err ? r.err : "");
            fail(__LINE__, "ssh does not finish");
        }
        for (int i = 0; i < 2; i++) {
            if (list[i].fd < 0 || !list[i].revents)
                continue;
            if (*size[i] + 65536 + 1 > room[i]) {
                room[i] = room[i] * 2 + 65536 + 1;
                CHECK((*data[i] = realloc(*data[i], room[i])));
            }
            ssize_t n = read(list[i].fd, *data[i] + *size[i], 65536);
            CHECK(n >= 0);
            *size[i] += (size_t)n;
            if (n == 0) {
                close(list[i].fd);
                list[i].fd = -1;
            }
        }
    }
    for (int i = 0; i < 2; i++) {
        if (!*data[i])
            CHECK((*data[i] = malloc(1)));
        (*data[i])[*size[i]] = 0;
    }
    int status = wait_child(child);
    r.code = WIFEXITED(status) ? WEXITSTATUS(status) : 1000 + WTERMSIG(status);
    if (writer >= 0)
        wait_child(writer);
    return r;
}

static void done(struct result *r)
{
    free(r->out);
    free(r->err);
}

// En cas d'échec, ce que ssh a dit aide à comprendre
#define EXPECT(r, ok) do { if (!(ok)) { \
    printf("ssh said (code %d): %s\n", (r).code, (r).err); fail(__LINE__, #ok); } } while (0)

// Tout le contenu d'un petit fichier, terminé par un 0 ; "" s'il manque
static char *file_text(const char *path)
{
    static char text[8192];
    text[0] = 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return text;
    ssize_t n, size = 0;
    while (size < (ssize_t)sizeof(text) - 1 && (n = read(fd, text + size, sizeof(text) - 1 - (size_t)size)) > 0)
        size += n;
    text[size] = 0;
    close(fd);
    return text;
}

// Combien de questions contenant ce texte ssh a posées depuis le début
static int asked(const char *what)
{
    int count = 0;
    for (char *at = file_text(QUESTIONS); (at = strstr(at, what)); at++)
        count++;
    return count;
}

// Le rôle de SSH_ASKPASS : répondre à une question de ssh
static int answer(const char *mode, const char *question)
{
    FILE *log = fopen(QUESTIONS, "a");
    if (log) {
        fprintf(log, "%s\n", question);
        fclose(log);
    }
    if (strstr(question, "yes/no"))
        puts(!strcmp(mode, "refuse") ? "no" : "yes");
    else if (strstr(question, "sky"))
        puts("blue");
    else if (strstr(question, "assword"))
        puts(!strcmp(mode, "wrong") ? "wrong" : "not-a-secret");
    else
        return 1;
    return 0;
}

static uint8_t pattern(long i)
{
    return (uint8_t)(i % 251);
}

static void test_ssh(void)
{
    struct stat s;
    struct result r;
    mkdir(HOME, 0700);
    unlink(QUESTIONS);
    unlink(KNOWN);

    // La première fois : la clé du serveur est inconnue, ssh la montre et demande
    r = ssh("yes", 0, 0, "-v test@" SERVER " echo hello from denyx");
    EXPECT(r, r.code == 0 && !strcmp(r.out, "hello from denyx\n"));
    EXPECT(r, strstr(r.err, "curve25519-sha256") && strstr(r.err, "ssh-ed25519")
              && strstr(r.err, "chacha20-poly1305@openssh.com") && strstr(r.err, "strict"));
    CHECK(asked("yes/no") == 1 && asked("SHA256:") == 1 && asked("assword") == 1);
    CHECK(stat(KNOWN, &s) == 0 && (s.st_mode & 0777) == 0600);
    CHECK(stat(HOME "/.ssh", &s) == 0 && (s.st_mode & 0777) == 0700);
    static const char line_start[] = SERVER " ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAI";
    CHECK(!strncmp(file_text(KNOWN), line_start, sizeof(line_start) - 1));
    done(&r);

    // Ensuite elle est connue : plus de question. Le code de retour est celui de la commande.
    r = ssh("yes", 0, 0, "test@" SERVER " exit 7");
    EXPECT(r, r.code == 7 && !r.out_size && !r.err_size);
    CHECK(asked("yes/no") == 1 && asked("assword") == 2);
    done(&r);

    // La sortie d'erreur reste séparée de la sortie
    r = ssh("yes", 0, 0, "-l test " SERVER " err oops");
    EXPECT(r, r.code == 3 && !r.out_size && !strcmp(r.err, "oops\n"));
    done(&r);

    // 300 000 octets envoyés : le serveur en donne le nombre et la somme
    static uint8_t data[300000];
    unsigned long sum = 0;
    for (long i = 0; i < (long)sizeof(data); i++) {
        data[i] = (uint8_t)(i * 7 + i / 255);
        sum += data[i];
    }
    char wanted[64];
    snprintf(wanted, sizeof(wanted), "%zu bytes, sum %lu\n", sizeof(data), sum & 0xFFFFFFFF);
    r = ssh("yes", data, sizeof(data), "test@" SERVER " sum");
    EXPECT(r, r.code == 0 && !strcmp(r.out, wanted));
    done(&r);

    // Les mêmes, qui reviennent tels quels (cat)
    r = ssh("yes", data, sizeof(data), "test@" SERVER " cat");
    EXPECT(r, r.code == 0 && r.out_size == sizeof(data) && !memcmp(r.out, data, sizeof(data)));
    done(&r);

    // 3 Mo reçus, plus que la fenêtre de 2 Mo : il faut la rouvrir en route
    r = ssh("yes", 0, 0, "test@" SERVER " count 3000000");
    EXPECT(r, r.code == 0 && r.out_size == 3000000);
    for (long i = 0; i < 3000000; i++)
        if ((uint8_t)r.out[i] != pattern(i))
            fail(__LINE__, "the bytes received are not those sent");
    done(&r);

    // Le serveur change de clés au milieu de la session
    r = ssh("yes", 0, 0, "test@" SERVER " rekey");
    EXPECT(r, r.code == 0 && !strcmp(r.out, "new keys\n"));
    done(&r);

    // Un programme distant tué par un signal ; une commande inconnue
    r = ssh("yes", 0, 0, "test@" SERVER " kill");
    EXPECT(r, r.code == 255 && strstr(r.err, "killed by signal TERM"));
    done(&r);
    r = ssh("yes", 0, 0, "test@" SERVER " nothing");
    EXPECT(r, r.code == 127);
    done(&r);

    // Un terminal demandé avec -t : le serveur le voit, avec sa sorte et sa taille
    r = ssh("yes", 0, 0, "-t test@" SERVER " tty");
    EXPECT(r, r.code == 0 && !strcmp(r.out, "terminal xterm, 80 columns, 24 rows\r\n"));
    EXPECT(r, strstr(r.err, "Connection to " SERVER " closed."));
    done(&r);
    r = ssh("yes", 0, 0, "test@" SERVER " tty");
    EXPECT(r, r.code == 0 && !strcmp(r.out, "no terminal\n"));
    done(&r);

    // Trois mauvais mots de passe, puis ssh renonce
    int before = asked("assword");
    r = ssh("wrong", 0, 0, "test@" SERVER " echo no");
    EXPECT(r, r.code == 255 && !r.out_size && strstr(r.err, "ermission denied"));
    CHECK(asked("assword") == before + 3);
    done(&r);
    r = ssh("yes", 0, 0, "nobody@" SERVER " echo no");
    EXPECT(r, r.code == 255 && !r.out_size);
    done(&r);
    printf("ssh test: commands, large transfers, new keys and wrong passwords\n");

    // Port 2201 : clé RSA, AES-256, HMAC-SHA-256, et le serveur pose lui-même ses
    // questions. Son message d'accueil contient des séquences d'échappement : elles
    // ne doivent pas arriver jusqu'à l'écran.
    r = ssh("yes", 0, 0, "-v -p 2201 test@" SERVER " echo rsa");
    EXPECT(r, r.code == 0 && !strcmp(r.out, "rsa\n"));
    EXPECT(r, strstr(r.err, "rsa-sha2-512") && strstr(r.err, "aes256-ctr hmac-sha2-256 "));
    EXPECT(r, strstr(r.err, "Test server") && !strchr(r.err, 27));
    CHECK(asked("sky") == 1 && asked("yes/no") == 2);
    CHECK(strstr(file_text(KNOWN), "[" SERVER "]:2201 ssh-rsa "));
    done(&r);

    // Port 2202 : clé ECDSA, échange sur la courbe P-256, AES-128, HMAC-SHA-512 « ETM »,
    // et un serveur qui ne connaît pas l'échange strict
    r = ssh("yes", data, 100000, "-v -p 2202 test@" SERVER " cat");
    EXPECT(r, r.code == 0 && r.out_size == 100000 && !memcmp(r.out, data, 100000));
    EXPECT(r, strstr(r.err, "ecdh-sha2-nistp256") && strstr(r.err, "ecdsa-sha2-nistp256")
              && strstr(r.err, "aes128-ctr hmac-sha2-512-etm@openssh.com") && !strstr(r.err, "strict"));
    done(&r);
    r = ssh("yes", 0, 0, "-p 2202 test@" SERVER " rekey");
    EXPECT(r, r.code == 0 && !strcmp(r.out, "new keys\n"));
    done(&r);
    printf("ssh test: RSA and ECDSA host keys, AES, both kinds of HMAC\n");

    // Port 2203 : un serveur qui signe mal. Il ne prouve pas qu'il a la clé : on
    // s'arrête là, sans rien retenir de lui et sans lui donner de mot de passe.
    before = asked("assword");
    r = ssh("yes", 0, 0, "-p 2203 test@" SERVER " echo no");
    EXPECT(r, r.code == 255 && !r.out_size && strstr(r.err, "bad signature"));
    CHECK(asked("assword") == before && !strstr(file_text(KNOWN), "2203"));
    done(&r);

    // Port 2204 : un message glissé avant l'échange de clés, comme dans l'attaque
    // « Terrapin ». L'échange strict l'interdit.
    r = ssh("yes", 0, 0, "-p 2204 test@" SERVER " echo no");
    EXPECT(r, r.code == 255 && !r.out_size && strstr(r.err, "unexpected message"));
    CHECK(asked("assword") == before);
    done(&r);

    // Port 2205 : un serveur inconnu, et on répond « no » : rien n'est retenu
    r = ssh("refuse", 0, 0, "-p 2205 test@" SERVER " echo no");
    EXPECT(r, r.code == 255 && !r.out_size && strstr(r.err, "host key verification failed"));
    CHECK(asked("assword") == before && !strstr(file_text(KNOWN), "2205"));
    done(&r);

    // Le même, connu sous une autre clé de la même sorte (on lui prête celle du port
    // 22) : c'est peut-être quelqu'un qui se fait passer pour lui. Refus, sans question.
    char line[512];
    char *first = file_text(KNOWN), *end = strchr(first, '\n');
    CHECK(end && !strncmp(first, SERVER " ssh-ed25519 ", 23));
    *end = 0;
    snprintf(line, sizeof(line), "[" SERVER "]:2205%s\n", first + strlen(SERVER));
    int fd = open(KNOWN, O_WRONLY | O_APPEND);
    CHECK(fd >= 0 && write(fd, line, strlen(line)) == (ssize_t)strlen(line) && close(fd) == 0);
    int questions = asked("yes/no");
    r = ssh("yes", 0, 0, "-p 2205 test@" SERVER " echo no");
    EXPECT(r, r.code == 255 && !r.out_size && strstr(r.err, "HAS CHANGED"));
    CHECK(asked("yes/no") == questions && asked("assword") == before);
    done(&r);

    // Personne à l'autre bout ; un nom qui n'existe pas ; un mauvais usage
    r = ssh("yes", 0, 0, "-p 9 test@127.0.0.1 echo no");
    EXPECT(r, r.code == 255 && strstr(r.err, "connect to 127.0.0.1 port 9"));
    done(&r);
    r = ssh("yes", 0, 0, "test@no-such-name.invalid echo no");
    EXPECT(r, r.code == 255 && strstr(r.err, "no-such-name.invalid"));
    done(&r);
    r = ssh("yes", 0, 0, "-p 0 test@" SERVER);
    EXPECT(r, r.code == 255);
    done(&r);
    printf("ssh test: bad servers and changed keys are refused\n");
}

int main(int argc, char **argv)
{
    const char *mode = getenv("SSHTEST_MODE");
    if (mode && argc == 2)
        return answer(mode, argv[1]);

    test_vectors();
    test_poll();

    // L'adresse de DHCP arrive peut-être encore
    struct interface_info info = { 0 };
    for (int tries = 0; tries < 100 && !info.address; tries++) {
        CHECK(network(NETWORK_GET, 1, &info) == 1);
        if (!info.address)
            sleep_ms(100);
    }
    CHECK(info.address);
    test_poll_socket();
    test_ssh();
    printf("ssh test passed\n");
    return 0;
}
