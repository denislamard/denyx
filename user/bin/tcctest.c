// tcctest : vérifie le compilateur tcc, dans denyx (make test-tcc)
//
// Chaque essai donne un texte à « sh -c », comme si on le tapait, puis regarde ce qui
// s'affiche et le code de fin. Dans l'ordre :
//   1. un premier programme, en une fois puis en deux temps (.o, puis les liens)
//   2. les messages d'erreur de tcc
//   3. libctest, qui éprouve la libc... et donc le code que tcc a fabriqué pour lui
//   4. des programmes de /bin, recompilés depuis /usr/src/bin : ils doivent afficher
//      exactement la même chose que les originaux, compilés par gcc
//   5. le shell, qui tient en plusieurs fichiers
//   6. tcc lui-même : le tcc de /bin compile tcc2, et tcc2 compile tcc3. Si tcc2 marche
//      comme le tcc qui l'a fabriqué, tcc3 est le même fichier que lui, à l'octet près.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define HELLO "Hello from a program compiled in denyx!\n"

static int checks, failures;
static char output[65536], other[65536];

static void check(int ok, const char *what, const char *got)
{
    checks++;
    if (ok)
        return;
    failures++;
    printf("tcc test FAILED: %s\n", what);
    if (got)
        printf("  got: %s\n", got);
}

// Lance `script`, range ce qu'il affiche (erreurs comprises) dans `text`, et renvoie son
// code de fin
static int run(const char *script, char *text, size_t size)
{
    int fds[2], status = 0;
    size_t length = 0;
    ssize_t got;
    if (pipe(fds) < 0)
        return -1;
    pid_t pid = fork();
    if (pid == 0) {
        dup2(fds[1], 1);
        dup2(fds[1], 2);
        close(fds[0]);
        close(fds[1]);
        char *words[] = { "sh", "-c", (char *)script, 0 };
        execv("/bin/sh", words);
        _exit(99);
    }
    close(fds[1]);
    while ((got = read(fds[0], text + length, size - 1 - length)) > 0)
        length += (size_t)got;
    text[length] = 0;
    close(fds[0]);
    waitpid(pid, &status, 0);
    return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
}

// Le script doit finir avec ce code, et afficher exactement ce texte
static void expect(const char *script, int code, const char *expected)
{
    int got = run(script, output, sizeof(output));
    check(got == code && !strcmp(output, expected), script, output);
}

// ... ou seulement finir par ce texte
static void expect_end(const char *script, const char *end)
{
    int got = run(script, output, sizeof(output));
    size_t length = strlen(output), wanted = strlen(end);
    check(got == 0 && length >= wanted && !strcmp(output + length - wanted, end), script, output);
}

// Le programme recompilé (« ./ ») doit afficher la même chose que celui de /bin, et pas rien
static void expect_same(const char *program, const char *arguments)
{
    char mine[256], original[256];
    snprintf(mine, sizeof(mine), "./%s %s", program, arguments);
    snprintf(original, sizeof(original), "/bin/%s %s", program, arguments);
    int code = run(mine, output, sizeof(output));
    int original_code = run(original, other, sizeof(other));
    check(code == 0 && original_code == 0 && output[0] && !strcmp(output, other), mine, output);
}

static void write_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (!f || fputs(text, f) < 0 || fclose(f) != 0) {
        printf("tcc test FAILED: cannot write %s: %s\n", path, strerror(errno));
        exit(1);
    }
}

// Deux fichiers au contenu identique ?
static int same_files(const char *a, const char *b)
{
    FILE *fa = fopen(a, "r"), *fb = fopen(b, "r");
    int same = fa && fb, ca, cb;
    long size = 0;
    while (same) {
        ca = fgetc(fa);
        cb = fgetc(fb);
        same = ca == cb;
        if (ca == EOF || cb == EOF)
            break;
        size++;
    }
    if (fa)
        fclose(fa);
    if (fb)
        fclose(fb);
    return same && size > 0;
}

static void step(const char *name)
{
    printf("tcctest: %s\n", name);
}

int main(void)
{
    char folder[64], script[512];
    snprintf(folder, sizeof(folder), "/tmp/tcctest.%d", getpid());
    if (mkdir(folder, 0777) < 0 || chdir(folder) < 0) {
        printf("tcc test FAILED: %s: %s\n", folder, strerror(errno));
        return 1;
    }

    step("a first program");
    expect("tcc /usr/src/examples/hello.c -o hello && ./hello one 'two words'", 0,
           HELLO "  argument 1: one\n  argument 2: two words\n");
    write_file("part1.c", "int twice(int v) { return 2 * v; }\n");
    write_file("part2.c", "#include <stdio.h>\nint twice(int v);\n"
                          "int main(void) { printf(\"%d %s\\n\", twice(21), WORD); return 3; }\n");
    expect("tcc -c part1.c && tcc -DWORD='\"defined\"' -c part2.c -o second.o "
           "&& tcc part1.o second.o -o parts && ./parts", 3, "42 defined\n");

    step("error messages");
    write_file("bad.c", "int main(void)\n{\n    return oops;\n}\n");
    expect("tcc bad.c -o bad; echo $?; ls bad 2> /dev/null", 1,
           "bad.c:3: error: 'oops' undeclared\n1\n");
    write_file("missing.c", "int nowhere(void);\nint main(void) { return nowhere(); }\n");
    expect("tcc missing.c -o missing", 1, "tcc: error: unresolved reference to 'nowhere'\n");
    expect("tcc nothing.c", 1, "tcc: error: file 'nothing.c' not found\n");

    step("libctest");
    expect_end("tcc /usr/src/bin/libctest.c -o libctest -lm && ./libctest", "libc test passed\n");

    step("programs of /bin");
    static const char *const programs[] = {
        "cat", "wc", "sort", "grep", "head", "tail", "ls", "find", "cut", "tr", "uniq", "du", 0,
    };
    for (int i = 0; programs[i]; i++) {
        snprintf(script, sizeof(script), "tcc /usr/src/bin/%s.c -o %s", programs[i], programs[i]);
        expect(script, 0, "");
    }
    expect_same("cat", "/etc/group /usr/src/examples/hello.c");
    expect_same("wc", "/etc/group /usr/src/bin/cat.c");
    expect_same("sort", "-r /usr/src/bin/true.c");
    expect_same("grep", "-n include /usr/src/bin/cat.c /usr/src/bin/wc.c");
    expect_same("head", "-n 3 /usr/src/bin/cat.c");
    expect_same("tail", "-n 3 /usr/src/bin/cat.c");
    expect_same("ls", "-l /usr/src/examples /usr/lib");
    expect_same("find", "/usr/lib -name '*.a'");
    expect_same("cut", "-d : -f 1 /etc/group");
    expect_same("tr", "a-z A-Z < /usr/src/examples/hello.c");
    expect_same("uniq", "-c /usr/src/bin/true.c");
    expect_same("du", "/usr/include");

    step("the shell");
    expect("tcc /usr/src/bin/sh/*.c -o sh && "
           "./sh -c 'for i in 1 2 3; do echo line $i; done | ./wc; A=ok; echo $A'", 0,
           "      3       6      21 \nok\n");

    step("on the disk");
    snprintf(script, sizeof(script),
             "mkdir /home/tcctest.%d && cd /home/tcctest.%d && tcc /usr/src/examples/hello.c -o hello "
             "&& ./hello && rm hello && cd / && rmdir /home/tcctest.%d", getpid(), getpid(), getpid());
    expect(script, 0, HELLO);

    step("tcc compiles tcc");
    snprintf(script, sizeof(script), "cd /usr/src/tcc && sh build.sh %s/tcc2", folder);
    expect(script, 0, "");
    step("... and that tcc compiles tcc again");
    snprintf(script, sizeof(script), "cd /usr/src/tcc && TCC=%s/tcc2 sh build.sh %s/tcc3", folder, folder);
    expect(script, 0, "");
    check(same_files("tcc2", "tcc3"), "tcc2 and tcc3 are the same file", 0);
    expect("./tcc3 /usr/src/examples/hello.c -o hello3 && ./hello3", 0, HELLO);
    check(same_files("hello", "hello3"), "hello and hello3 are the same file", 0);

    snprintf(script, sizeof(script), "cd / && rm -r %s", folder);
    expect(script, 0, "");
    printf("%d checks, %d failed\n", checks, failures);
    if (failures)
        return 1;
    printf("tcc test passed\n");
    return 0;
}
