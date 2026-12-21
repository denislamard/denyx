// libctest : vérifie la libc de denyx (make test-libc)
//
// Il n'utilise que des fonctions standard : le même fichier compile aussi sous Linux,
// et doit y donner le même résultat. Ainsi, ce qu'on attend ici est bien ce que fait
// une vraie libc, et pas seulement ce que fait la nôtre.
#define _GNU_SOURCE                     // pour asprintf, sous Linux
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <libgen.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int checks, failures;

#define CHECK(ok) check(ok, __LINE__, #ok)

static void check(int ok, int line, const char *what)
{
    checks++;
    if (!ok) {
        failures++;
        printf("libc test FAILED, line %d: %s\n", line, what);
    }
}

// Ce que printf écrit, comparé au texte attendu
#define FORMAT(expected, ...) do { \
    char text_[256]; \
    int n_ = snprintf(text_, sizeof(text_), __VA_ARGS__); \
    checks++; \
    if (strcmp(text_, expected) || n_ != (int)strlen(expected)) { \
        failures++; \
        printf("libc test FAILED, line %d: got \"%s\", expected \"%s\"\n", \
               __LINE__, text_, expected); \
    } \
} while (0)

// ── printf ──
static void test_printf(void)
{
    const char *volatile nothing = 0;  // volatile : gcc ne doit pas savoir qu'il vaut 0
    FORMAT("42|-42|  42|42  |0042|+42| 42", "%d|%d|%4d|%-4d|%04d|%+d|% d", 42, -42, 42, 42, 42, 42, 42);
    FORMAT("ff|FF|0xff|377|0377|0", "%x|%X|%#x|%o|%#o|%#x", 255, 255, 255, 255, 255, 0);
    FORMAT("-2147483648|4294967295", "%d|%u", INT_MIN, UINT_MAX);
    FORMAT("9223372036854775807|-9223372036854775808", "%ld|%lld", LONG_MAX, LLONG_MIN);
    FORMAT("18446744073709551615|ffffffffffffffff", "%lu|%llx", ULONG_MAX, ULLONG_MAX);
    FORMAT("-1|255|65535", "%hhd|%hhu|%hu", 255, 255, 65535);
    FORMAT("123|  -5|7", "%zu|%4jd|%td", (size_t)123, (intmax_t)-5, (ptrdiff_t)7);
    FORMAT("00042|  00042|-00042", "%.5d|%7.5d|%.5d", 42, 42, -42);
    FORMAT("||0", "|%.0d|%d", 0, 0);       // précision 0 : zéro ne s'écrit pas
    FORMAT("abc|  abc|abc  |ab|(null)", "%s|%5s|%-5s|%.2s|%s", "abc", "abc", "abc", "abc", nothing);
    FORMAT("x|  x|%", "%c|%3c|%%", 'x', 'x');
    FORMAT("  ab|ab  ", "%*s|%-*s", 4, "ab", 4, "ab");
    FORMAT("3.14|3.141593|3|3.1416|  3.14|3.14  |+3.14", "%.2f|%f|%.0f|%.4f|%6.2f|%-6.2f|%+.2f",
           3.14159265, 3.14159265, 3.14159265, 3.14159265, 3.14159265, 3.14159265, 3.14159265);
    FORMAT("-0.50|0.001|1000000.000000|0.000000", "%.2f|%.3f|%f|%f", -0.5, 0.001, 1e6, 0.0);
    FORMAT("2.50|3|4", "%.2f|%.0f|%.0f", 2.5, 2.5001, 3.5);
    FORMAT("1.500000e+00|1.5E+10|-2.50e-03", "%e|%.1E|%.2e", 1.5, 1.5e10, -0.0025);
    FORMAT("0.0001|1e-05|123457|1.23457e+06|100", "%g|%g|%g|%g|%g", 0.0001, 0.00001, 123456.7, 1234567.0, 100.0);
    FORMAT("inf|-inf|nan", "%f|%f|%f", 1.0 / 0.0, -1.0 / 0.0, __builtin_nan(""));
    FORMAT("0x1234", "%p", (void *)0x1234);
    int count = 0;
    FORMAT("hello", "hel%nlo", &count);
    CHECK(count == 3);

    // Trop petit : coupé, mais renvoie la taille entière
    char small[5];
    CHECK(snprintf(small, sizeof(small), "%s", "123456789") == 9 && !strcmp(small, "1234"));
    CHECK(snprintf(0, 0, "%d", 12345) == 5);
    char *made = 0;
    CHECK(asprintf(&made, "%s-%d", "a", 7) == 3 && !strcmp(made, "a-7"));
    free(made);
}

// ── Les nombres écrits en texte ──
static void test_numbers(void)
{
    char *end;
    CHECK(strtol("  -123abc", &end, 10) == -123 && !strcmp(end, "abc"));
    CHECK(strtol("0x1F", &end, 16) == 31 && !*end);
    CHECK(strtol("0x1F", &end, 0) == 31 && strtol("017", 0, 0) == 15 && strtol("17", 0, 0) == 17);
    CHECK(strtol("z", &end, 36) == 35);
    CHECK(strtol("abc", &end, 10) == 0 && !strcmp(end, "abc"));     // rien de lu
    CHECK(strtol("+7", 0, 10) == 7);
    errno = 0;
    CHECK(strtol("99999999999999999999", 0, 10) == LONG_MAX && errno == ERANGE);
    errno = 0;
    CHECK(strtol("-99999999999999999999", 0, 10) == LONG_MIN && errno == ERANGE);
    errno = 0;
    CHECK(strtoul("18446744073709551615", 0, 10) == ULONG_MAX && errno == 0);
    CHECK(strtoul("-1", 0, 10) == ULONG_MAX);
    CHECK(strtoull("ffffffffffffffff", 0, 16) == ULLONG_MAX);
    CHECK(atoi("  42 ") == 42 && atoi("x") == 0 && atol("-5") == -5 && atoll("123456789012") == 123456789012);
    CHECK(strtod("3.25", &end) == 3.25 && !*end);
    CHECK(strtod("-2e3x", &end) == -2000 && !strcmp(end, "x"));
    CHECK(strtod(".5", 0) == 0.5 && atof("1.5e-1") == 0.15);
    CHECK(abs(-3) == 3 && labs(-4) == 4 && llabs(-5) == 5);
}

// ── Trier et chercher ──
static int compare_ints(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}

static int compare_texts(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static void test_sort(void)
{
    static int list[1000];
    srand(7);
    for (int i = 0; i < 1000; i++)
        list[i] = rand() % 500 - 250;
    qsort(list, 1000, sizeof(int), compare_ints);
    int sorted = 1;
    for (int i = 1; i < 1000; i++)
        sorted &= list[i - 1] <= list[i];
    CHECK(sorted);
    int key = list[500];
    int *found = bsearch(&key, list, 1000, sizeof(int), compare_ints);
    CHECK(found && *found == key);
    key = 1000;
    CHECK(!bsearch(&key, list, 1000, sizeof(int), compare_ints));
    const char *words[] = { "pear", "apple", "fig", "banana" };
    qsort(words, 4, sizeof(char *), compare_texts);
    CHECK(!strcmp(words[0], "apple") && !strcmp(words[3], "pear"));
    qsort(list, 0, sizeof(int), compare_ints);          // rien à faire
    CHECK(rand() >= 0 && rand() <= RAND_MAX);
}

// ── Les textes ──
static void test_strings(void)
{
    char text[64], *rest;
    CHECK(strlen("") == 0 && strnlen("abcdef", 3) == 3);
    CHECK(strcmp("a", "b") < 0 && strcmp("b", "a") > 0 && strncmp("abcx", "abcy", 3) == 0);
    CHECK(strcasecmp("HeLLo", "hello") == 0 && strncasecmp("ABx", "aby", 2) == 0);
    strcpy(text, "one");
    strcat(text, "two");
    strncat(text, "three", 2);
    CHECK(!strcmp(text, "onetwoth"));
    memset(text, 'x', sizeof(text));
    strncpy(text, "ab", 5);
    CHECK(text[0] == 'a' && text[2] == 0 && text[4] == 0 && text[5] == 'x');
    CHECK(strchr("hello", 'l') - "hello" == 2 && strrchr("hello", 'l') - "hello" == 3);
    CHECK(strchr("hello", 0) - "hello" == 5 && !strchr("hello", 'z'));
    CHECK(!strcmp(strstr("needle in haystack", "hay"), "haystack") && !strstr("abc", "abd"));
    CHECK(strstr("abc", "") != 0);
    CHECK(strspn("123abc", "0123456789") == 3 && strcspn("abc,def", ",") == 3);
    CHECK(!strcmp(strpbrk("key=value", "=:"), "=value"));
    CHECK(memchr("abc", 'c', 3) && !memchr("abc", 'c', 2));
    strcpy(text, "abcdef");
    memmove(text + 2, text, 4);
    CHECK(!strcmp(text, "ababcd"));
    strcpy(text, "  one, two,,three ");
    CHECK(!strcmp(strtok(text, " ,"), "one") && !strcmp(strtok(0, " ,"), "two"));
    CHECK(!strcmp(strtok(0, " ,"), "three") && !strtok(0, " ,"));
    strcpy(text, "a:b");
    CHECK(!strcmp(strtok_r(text, ":", &rest), "a") && !strcmp(strtok_r(0, ":", &rest), "b"));
    char *copy = strdup("copy"), *part = strndup("partial", 4);
    CHECK(!strcmp(copy, "copy") && !strcmp(part, "part"));
    free(copy);
    free(part);
    CHECK(strerror(ENOENT) && strlen(strerror(ENOENT)) > 5);
    CHECK(isdigit('7') && !isdigit('a') && isxdigit('F') && isalpha('z') && isspace('\t'));
    CHECK(isupper('Q') && islower('q') && ispunct('!') && !isprint('\n') && iscntrl(127));
    CHECK(toupper('a') == 'A' && tolower('Z') == 'z' && toupper('1') == '1');
}

// ── sscanf ──
static void test_scanf(void)
{
    int a = 0, b = 0, n = 0;
    unsigned x = 0;
    char word[16], rest[16];
    double d = 0;
    CHECK(sscanf("12 34", "%d %d", &a, &b) == 2 && a == 12 && b == 34);
    CHECK(sscanf("ff 0x10", "%x %i", &x, &a) == 2 && x == 255 && a == 16);
    CHECK(sscanf("name=denyx;", "name=%15[^;]", word) == 1 && !strcmp(word, "denyx"));
    CHECK(sscanf("abc123", "%[a-z]%d", word, &a) == 2 && !strcmp(word, "abc") && a == 123);
    CHECK(sscanf("  hello world", "%s %n%s", word, &n, rest) == 2 && n == 8 && !strcmp(rest, "world"));
    CHECK(sscanf("3.5e2", "%lf", &d) == 1 && d == 350);
    CHECK(sscanf("12:34", "%d:%*d", &a) == 1 && a == 12);
    CHECK(sscanf("abcdef", "%3s", word) == 1 && !strcmp(word, "abc"));
    CHECK(sscanf("x", "%d", &a) == 0 && sscanf("", "%d", &a) == EOF);
    char c[3] = { 0 };
    CHECK(sscanf("xy", "%2c", c) == 1 && c[0] == 'x' && c[1] == 'y');
}

// ── FILE ──
static void test_files(void)
{
    const char *path = "/tmp/libctest.txt";
    FILE *f = fopen(path, "w");
    CHECK(f != 0);
    if (!f)
        return;
    CHECK(fprintf(f, "line %d\n", 1) == 7 && fputs("line 2\n", f) >= 0 && fputc('x', f) == 'x');
    CHECK(fwrite("\nend\n", 1, 5, f) == 5);
    CHECK(fclose(f) == 0);

    f = fopen(path, "r");
    char line[32];
    CHECK(fgets(line, sizeof(line), f) && !strcmp(line, "line 1\n"));
    CHECK(fgetc(f) == 'l' && ungetc('L', f) == 'L' && fgetc(f) == 'L');
    CHECK(fgets(line, 4, f) && !strcmp(line, "ine"));
    CHECK(ftell(f) == 11);
    char *text = 0;
    size_t size = 0;
    CHECK(getline(&text, &size, f) == 3 && !strcmp(text, " 2\n"));   // la fin de la ligne
    CHECK(getline(&text, &size, f) == 2 && !strcmp(text, "x\n"));
    CHECK(getline(&text, &size, f) == 4 && !strcmp(text, "end\n"));
    CHECK(getline(&text, &size, f) == -1 && feof(f) && !ferror(f));
    free(text);
    CHECK(fseek(f, 5, SEEK_SET) == 0 && fgetc(f) == '1');
    CHECK(fseek(f, -4, SEEK_END) == 0 && fgets(line, sizeof(line), f) && !strcmp(line, "end\n"));
    rewind(f);
    char block[8] = { 0 };
    CHECK(fread(block, 1, 4, f) == 4 && !strcmp(block, "line"));
    CHECK(fclose(f) == 0);

    f = fopen(path, "a");                   // à la fin, sans rien effacer
    fputs("more\n", f);
    fclose(f);
    struct stat info;
    CHECK(stat(path, &info) == 0 && info.st_size == 25);
    CHECK(fopen(path, "wx") == 0 && errno == EEXIST);
    f = fopen(path, "r+");
    CHECK(f && fputs("LINE", f) >= 0 && fseek(f, 0, SEEK_SET) == 0 && fgets(line, 8, f));
    CHECK(!strcmp(line, "LINE 1\n"));
    fclose(f);
    CHECK(remove(path) == 0 && fopen(path, "r") == 0 && errno == ENOENT);

    // fdopen et fileno, sur un tube
    int fds[2];
    CHECK(pipe(fds) == 0);
    FILE *in = fdopen(fds[0], "r"), *out = fdopen(fds[1], "w");
    CHECK(in && out && fileno(in) == fds[0]);
    fprintf(out, "through the pipe %d\n", 9);
    fclose(out);                            // envoie le tampon, puis ferme
    CHECK(fgets(line, sizeof(line), in) && !strcmp(line, "through the pipe 9\n"));
    CHECK(fgetc(in) == EOF && feof(in));
    fclose(in);
}

// Un programme qui écrit avec printf puis se termine : exit doit vider le tampon
static void test_exit_flush(void)
{
    int fds[2];
    char text[64] = { 0 };
    CHECK(pipe(fds) == 0);
    fflush(stdout);                     // sinon l'enfant aurait aussi notre tampon
    pid_t pid = fork();
    if (pid == 0) {
        dup2(fds[1], 1);
        close(fds[0]);
        close(fds[1]);
        printf("buffered ");            // pas un terminal : tout reste dans le tampon
        printf("%s", "until exit");
        exit(3);
    }
    close(fds[1]);
    ssize_t n, got = 0;
    while ((n = read(fds[0], text + got, sizeof(text) - 1 - (size_t)got)) > 0)
        got += n;
    close(fds[0]);
    int status;
    CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 3);
    CHECK(!strcmp(text, "buffered until exit"));
}

// ── Le temps ──
static void test_time(void)
{
    char text[64];
    time_t t = 1700000000;                  // 14 novembre 2023, 22:13:20 UTC
    struct tm *d = gmtime(&t);
    CHECK(d->tm_year == 123 && d->tm_mon == 10 && d->tm_mday == 14 && d->tm_hour == 22);
    CHECK(d->tm_min == 13 && d->tm_sec == 20 && d->tm_wday == 2 && d->tm_yday == 317);
    CHECK(strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", d) == 19
          && !strcmp(text, "2023-11-14 22:13:20"));
    strftime(text, sizeof(text), "%a %b %e %j %%", d);
    CHECK(!strcmp(text, "Tue Nov 14 318 %"));
    CHECK(timegm(d) == t);
    struct tm leap = { .tm_year = 124, .tm_mon = 1, .tm_mday = 29, .tm_hour = 12 };
    CHECK(timegm(&leap) == 1709208000 && leap.tm_wday == 4);
    struct tm over = { .tm_year = 123, .tm_mon = 11, .tm_mday = 32 };       // le 32 décembre
    timegm(&over);
    CHECK(over.tm_year == 124 && over.tm_mon == 0 && over.tm_mday == 1);
    CHECK(time(0) > 1600000000);
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    tzset();
    time_t summer = 1720000000;             // 3 juillet 2024, 9:46:40 UTC
    d = localtime(&summer);
    CHECK(d->tm_hour == 11 && d->tm_isdst == 1);
    CHECK(mktime(d) == summer);
    time_t winter = 1700000000;
    d = localtime(&winter);
    CHECK(d->tm_hour == 23 && d->tm_isdst == 0);
    strftime(text, sizeof(text), "%H:%M %Z %z", d);
    CHECK(!strcmp(text, "23:13 CET +0100"));
}

// ── Le reste ──
static void test_other(void)
{
    char path[32];
    strcpy(path, "/usr/lib/file.txt");
    CHECK(!strcmp(basename(path), "file.txt"));
    strcpy(path, "/usr/lib/");
    CHECK(!strcmp(basename(path), "lib"));
    strcpy(path, "/usr/lib/file.txt");
    CHECK(!strcmp(dirname(path), "/usr/lib"));
    strcpy(path, "file");
    CHECK(!strcmp(dirname(path), "."));
    strcpy(path, "/");
    CHECK(!strcmp(dirname(path), "/"));
    CHECK(fnmatch("*.c", "main.c", 0) == 0 && fnmatch("*.c", "main.h", 0) == FNM_NOMATCH);
    CHECK(fnmatch("[a-c]?x", "b1x", 0) == 0 && fnmatch("[!a-c]*", "apple", 0) == FNM_NOMATCH);
    CHECK(fnmatch("*", ".hidden", FNM_PERIOD) == FNM_NOMATCH && fnmatch("a/*", "a/b/c", FNM_PATHNAME) != 0);
    CHECK(setenv("LIBCTEST", "one", 1) == 0 && !strcmp(getenv("LIBCTEST"), "one"));
    CHECK(setenv("LIBCTEST", "two", 0) == 0 && !strcmp(getenv("LIBCTEST"), "one"));
    CHECK(unsetenv("LIBCTEST") == 0 && !getenv("LIBCTEST"));
    CHECK(setenv("A=B", "x", 1) == -1 && errno == EINVAL);
    CHECK(open("/nothing/here", O_RDONLY) == -1 && errno == ENOENT);
    CHECK(close(-1) == -1 && errno == EBADF);
    char *p = calloc(100, 4);
    int zero = 1;
    for (int i = 0; i < 400; i++)
        zero &= p[i] == 0;
    CHECK(p && zero);
    p = realloc(p, 100000);
    CHECK(p && p[399] == 0);
    free(p);
    CHECK(system("exit 4") == 4 << 8);
}

int main(void)
{
    test_printf();
    test_numbers();
    test_sort();
    test_strings();
    test_scanf();
    test_files();
    test_exit_flush();
    test_time();
    test_other();
    printf("%d checks, %d failed\n", checks, failures);
    if (failures)
        return 1;
    printf("libc test passed\n");
    return 0;
}
