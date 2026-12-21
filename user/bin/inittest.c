// inittest : vérifie init et ses services (make test-init)
//
// Le noyau le lance à la place d'init. Il écrit une configuration, puis devient
// init, qui le relance comme « console » : c'est là qu'il vérifie tout.
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <denyx/system.h>
#include <denyx/text.h>
#include <denyx/users.h>

#define CHECK(ok) do { if (!(ok)) fail(__LINE__, #ok); } while (0)
#define FAILS_WITH(call, code) ((call) < 0 && errno == (code))     // échoue, pour cette raison

static const char configuration[] =
    "# un commentaire, une ligne vide, puis des erreurs volontaires\n"
    "\n"
    "broken always\n"
    "broken sometimes /bin/ls\n"
    "a/b    always    /bin/ls\n"
    "check  console   /bin/inittest check\n"
    "again  always    /bin/sleep 1000   # fin de ligne\n"
    "again  always    /bin/ls\n"
    "other  console   /bin/sh\n"
    "second console2  /bin/sh\n"
    "wrong2 console7  /bin/sh\n"
    "wrong3 console2  /bin/sh\n"
    "one    once      /bin/echo one two\n"
    "wrong  always    /bin/nothing\n"
    "short\talways\t/bin/pwd\n"
    "deaf   always    /bin/inittest deaf\n"
    "last   once      /bin/false";        // sans fin de ligne, et il n'existe pas

static void fail(int line, const char *what)
{
    printf("init test FAILED, line %d: %s\n", line, what);
    for (;;)
        sleep_ms(1000);
}

static char text[16384];

static void read_file(const char *path)
{
    int fd = open(path, O_RDONLY);
    ssize_t n = fd < 0 ? 0 : read(fd, text, sizeof(text) - 1);
    text[n > 0 ? n : 0] = 0;
    close(fd);
}

// L'état d'un service dans /run/services ; remplit aussi pid et starts
static const char *state_of(const char *name, int *pid, int *starts)
{
    static char state[9];
    size_t n = strlen(name);
    read_file("/run/services");
    for (char *line = strchr(text, '\n'); line && *++line; line = strchr(line, '\n'))
        if (memcmp(line, name, n) == 0 && line[n] == ' ') {
            memcpy(state, line + 21, 8);
            *strchr(state, strchr(state, ' ') ? ' ' : 0) = 0;
            *pid = *starts = 0;
            for (char *c = line + 30; c < line + 35; c++)
                *pid = *c == ' ' ? *pid : *pid * 10 + *c - '0';
            for (char *c = line + 37; c < line + 43; c++)
                *starts = *c == ' ' ? *starts : *starts * 10 + *c - '0';
            return state;
        }
    return "missing";
}

static int is(const char *name, const char *state)
{
    int pid, starts;
    return strcmp(state_of(name, &pid, &starts), state) == 0;
}

static int service(const char *action, const char *name)
{
    int status = -1;
    pid_t pid = fork();
    if (pid == 0) {
        execv("/bin/service", (char *[]){ "service", (char *)action, (char *)name, 0 });
        _exit(127);
    }
    waitpid(pid, &status, 0);
    return status;
}

// La même demande, faite par un autre utilisateur. Renvoie 0, ou la raison (errno).
static int ask_as(uid_t uid, const char *action, const char *name)
{
    int status = -1;
    pid_t pid = fork();
    if (pid == 0)
        _exit(setuid(uid) < 0 ? 99 : ask_init(action, name) < 0 ? errno : 0);
    waitpid(pid, &status, 0);
    return WEXITSTATUS(status);
}

static void check(void)
{
    int pid, old, starts, status;
    struct stat info;

    // Première fois : se terminer, pour voir si init nous relance
    if (stat("/tmp/second", &info) < 0) {
        close(open("/tmp/second", O_WRONLY | O_CREAT, 0666));
        exit(0);
    }
    CHECK(getppid() == 1);
    sleep_ms(7000);                     // le temps d'abandonner « wrong »
    CHECK(!is("broken", "running") && is("broken", "missing") && is("other", "missing"));
    CHECK(strcmp(state_of("check", &pid, &starts), "running") == 0);
    CHECK(pid == getpid() && starts == 2);
    CHECK(is("second", "running") && is("wrong2", "missing") && is("wrong3", "missing"));
    CHECK(is("one", "finished") && is("last", "failed"));
    CHECK(strcmp(state_of("wrong", &pid, &starts), "failed") == 0 && starts == 5);
    state_of("short", &pid, &starts);
    CHECK(starts >= 4 && starts <= 8);  // une fois par seconde environ
    read_file("/run/log/one");
    CHECK(strcmp(text, "one two\n") == 0);

    // Tué, un service revient sous un autre numéro
    CHECK(strcmp(state_of("again", &old, &starts), "running") == 0 && starts == 1);
    CHECK(kill(old, SIGKILL) == 0);
    sleep_ms(500);
    CHECK(strcmp(state_of("again", &pid, &starts), "running") == 0 && starts == 2 && pid != old);

    // Les demandes
    CHECK(service("stop", "again") == 0 && is("again", "stopped"));
    CHECK(FAILS_WITH(kill(pid, 0), ESRCH));
    sleep_ms(1500);
    CHECK(is("again", "stopped"));      // et il le reste
    CHECK(service("start", "again") == 0 && is("again", "running"));
    CHECK(service("restart", "again") == 0);
    CHECK(strcmp(state_of("again", &pid, &starts), "running") == 0 && starts == 4);
    CHECK(service("stop", "deaf") == 0 && is("deaf", "stopped"));   // ignore SIGTERM
    // Seul le service de la première console arrête init avec lui
    CHECK(service("stop", "second") == 0 && is("second", "stopped"));
    CHECK(service("start", "second") == 0 && is("second", "running"));
    CHECK(service("stop", "nobody") != 0 && service("jump", "again") != 0);
    int fd = open("/run/requests/bad", O_WRONLY | O_CREAT, 0666);  // jamais finie
    write(fd, "stop aga", 8);
    close(fd);
    CHECK(mkdir("/run/requests/directory", 0777) == 0);
    sleep_ms(3500);
    CHECK(stat("/run/requests/bad", &info) < 0 && stat("/run/requests/directory", &info) < 0);
    CHECK(is("again", "running"));

    // root et le groupe admin, mais personne d'autre
    CHECK(ask_as(4242, "stop", "again") == EPERM && is("again", "running"));
    CHECK(ask_as(4242, "poweroff", "now") == EPERM);
    CHECK(add_user("denis", "") == 0 && join_group("admin", "denis") == 0);     // n° 1000
    CHECK(ask_as(1000, "restart", "again") == 0);
    sleep_ms(500);
    CHECK(is("again", "running"));

    // Un orphelin est confié à init, qui lit son résultat
    int fds[2];
    CHECK(pipe(fds) == 0);
    if ((pid = fork()) == 0) {
        if (fork() == 0) {
            sleep_ms(300);
            int numbers[2] = { getpid(), getppid() };
            write(fds[1], numbers, sizeof(numbers));
        }
        _exit(0);
    }
    CHECK(waitpid(pid, &status, 0) == pid);
    int numbers[2];
    CHECK(read(fds[0], numbers, sizeof(numbers)) == sizeof(numbers) && numbers[1] == 1);
    sleep_ms(500);
    CHECK(FAILS_WITH(kill(numbers[0], 0), ESRCH));

    // init lui-même ne peut pas être arrêté
    CHECK(FAILS_WITH(kill(1, SIGKILL), EINVAL) && FAILS_WITH(kill(1, SIGTERM), EINVAL));
    CHECK(kill(1, 0) == 0);

    state_of("again", &pid, &starts);
    printf("init test: stopping the console, the services must follow\n");
    char number[16];
    snprintf(number, sizeof(number), "%d", pid);
    if (fork() == 0) {                  // survit à init, pour regarder
        setpgid(0, 0);                  // init arrête tout le groupe de la console
        sleep_ms(4000);
        CHECK(FAILS_WITH(kill(pid, 0), ESRCH) && stat("/run/services", &info) < 0);
        CHECK(getppid() == 0);
        printf("init test passed\n");
        exit(0);
    }
    service("stop", "check");
    fail(__LINE__, "still alive");
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "deaf") == 0) {
        signal(SIGTERM, SIG_IGN);
        for (;;)
            sleep_ms(1000);
    }
    if (argc > 1)
        check();
    int fd = open("/tmp/init.conf", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    write_all(fd, configuration, sizeof(configuration) - 1);
    close(fd);
    execv("/bin/init", (char *[]){ "init", "/tmp/init.conf", 0 });
    return complain("inittest", "/bin/init", errno);
}
