// shelltest : vérifie le shell et les programmes de /bin
//
// Chaque essai donne un texte à « sh -c », et compare ce qui s'affiche et le code de
// fin avec ce qu'on attend. Tout est fait deux fois : dans /tmp, en mémoire, et dans
// /home, sur le disque. Ce qui se tape au clavier (flèches, Tab, Ctrl+Z) est vérifié
// par « make test-edit » et « make test-jobs ».
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <denyx/text.h>
#include <denyx/users.h>
#include "shelltest.h"

// La clé neuve n'a que root : il faut aussi un utilisateur, du groupe admin. Renvoie 1 si
// on vient de le créer.
static int make_user(const char *name)
{
    struct user u;
    if (find_user(name, &u) == 0)
        return 0;
    if (lock_users() < 0) {
        complain("shelltest", name, errno);
        return 0;
    }
    int failed = add_user(name, "") < 0 || join_group("admin", name) < 0, error = errno;
    unlock_users();
    if (failed)
        complain("shelltest", name, error);
    return !failed;
}

static int run_case(const struct test_case *t)
{
    static char output[4096];
    int fds[2], status = 0, length = 0;
    ssize_t got;
    pipe(fds);
    pid_t pid = fork();
    if (pid == 0) {
        dup2(fds[1], 1);
        dup2(fds[1], 2);
        close(fds[0]);
        close(fds[1]);
        char *words[] = { "sh", "-c", (char *)t->script, 0 };
        execv("/bin/sh", words);
        _exit(99);
    }
    close(fds[1]);
    while ((got = read(fds[0], output + length, sizeof(output) - 1 - (size_t)length)) > 0)
        length += (int)got;
    output[length] = 0;
    close(fds[0]);
    waitpid(pid, &status, 0);
    int code = WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
    if (strcmp(output, t->output) == 0 && code == t->code)
        return 1;
    printf("FAILED: %s\n  expected %d: %s\n  got      %d: %s\n", t->script,
           t->code, t->output, code, output);
    return 0;
}

static void run_program(char *const words[])
{
    int status;
    pid_t pid = fork();
    if (pid == 0) {
        execv(words[0], words);
        _exit(127);
    }
    waitpid(pid, &status, 0);
}

static void run_all(const struct test_case *t, const char *where, int own_folder, int *good, int *count)
{
    char folder[40];                    // un dossier neuf pour chaque liste
    int number = *count;
    snprintf(folder, sizeof(folder), "%s/shelltest.%d.%d", where, getpid(), number);
    if (mkdir(folder, 0777) < 0 || chdir(folder) < 0) {
        complain("shelltest", folder, errno);
        exit(1);
    }
    for (; t->script; t++, ++*count) {
        if (own_folder) {               // les programmes ne doivent pas se gêner
            char inside[16];
            snprintf(inside, sizeof(inside), "../%d", *count);
            mkdir(inside + 3 * (*count == number), 0777);
            chdir(inside + 3 * (*count == number));
        }
        *good += run_case(t);
    }
    chdir("/");
    run_program((char *[]){ "/bin/rm", "-r", folder, 0 });
}

int main(void)
{
    int good = 0, count = 0;
    if (geteuid()) {
        fprintf(stderr, "shelltest: only root can run me (try su)\n");
        return 1;
    }
    setenv("HOME", "/home", 1);         // init le fait d'habitude
    setenv("TZ", "CET-1CEST", 1);
    int made = make_user("denis");
    run_all(shell_cases, "/tmp", 0, &good, &count);
    run_all(tool_cases, "/tmp", 1, &good, &count);
    run_all(shell_cases, "/home", 0, &good, &count);
    run_all(tool_cases, "/home", 1, &good, &count);
    if (made) {
        // Son dossier n'a que les fichiers copiés de /etc/skel
        run_program((char *[]){ "/bin/rm", "-r", "/home/denis", 0 });
        run_program((char *[]){ "/bin/adduser", "-d", "denis", 0 });
    }
    sync();
    printf("%d of %d commands as expected\n", good, count);
    if (good != count)
        return 1;
    printf("shell test passed\n");
    return 0;
}
