// usertest : éprouve les processus et les appels système (make test-user)
//
// Il fait exprès tout ce qu'un programme ne devrait pas faire. Le noyau doit
// refuser, ou arrêter le coupable, et continuer comme si de rien n'était.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utime.h>
#include <denyx/error_codes.h>          // syscall() rend les codes du noyau, sans errno
#include <denyx/system.h>
#include <denyx/users.h>

#define CHECK(ok) do { if (!(ok)) fail(__LINE__, #ok); } while (0)
#define FAILS_WITH(call, code) ((call) < 0 && errno == (code))     // échoue, pour cette raison
#define KERNEL_ADDRESS 0xFFFFFFFF80000000ul
#define PAGE 4096ul

static char program[] = "/bin/usertest";

static void fail(int line, const char *what)
{
    printf("user test FAILED, line %d: %s\n", line, what);
    exit(1);
}

// mmap, mais 0 en cas d'échec : plus court à vérifier
static void *map(void *address, size_t size, int rights, int kind, int fd, off_t offset)
{
    void *p = mmap(address, size, rights, kind, fd, offset);
    return p == MAP_FAILED ? 0 : p;
}

// Les signaux bloqués : on donne tout l'ensemble, on reçoit l'ancien
static sigset_t block_signals(sigset_t set)
{
    sigset_t old;
    sigprocmask(SIG_SETMASK, &set, &old);
    return old;
}

static sigset_t blocked_signals(void)
{
    sigset_t now;
    sigprocmask(SIG_BLOCK, 0, &now);
    return now;
}

static int wait_signal(sigset_t blocked)    // attend un signal ; -1 et EINTR
{
    return sigsuspend(&blocked);
}

#define SIGNAL_SET(n) (1u << (n))

// Lance f chez un enfant et renvoie sa fin, telle que wait la donne
static int in_child(void (*f)(void))
{
    int pid = fork(), status = -1;
    if (pid == 0) {
        f();
        exit(0);
    }
    CHECK(pid > 0);
    CHECK(waitpid(pid, &status, 0) == pid);
    return status;
}

static long free_memory(void)               // en Ko
{
    char text[64];
    int fd = open("/proc/meminfo", O_RDONLY);
    long n = read(fd, text, sizeof(text) - 1), value = 0;
    CHECK(n > 0);
    for (long i = 0; i < n && text[i] != '\n'; i++)     // la première ligne
        if (text[i] >= '0' && text[i] <= '9')
            value = value * 10 + text[i] - '0';
    close(fd);
    return value;
}

// ── fork, exec, wait ──
static void test_processes(void)
{
    static int shared = 1;
    int me = getpid(), status;
    CHECK(me > 0);
    CHECK(FAILS_WITH(waitpid(-1, &status, 0), ECHILD));
    int pid = fork();
    if (pid == 0) {
        shared = 2;                         // seulement chez l'enfant
        exit(getppid() == me && getpid() != me ? 42 : 1);
    }
    CHECK(waitpid(pid, &status, 0) == pid);
    CHECK(WTERMSIG(status) == 0 && WEXITSTATUS(status) == 42);
    CHECK(shared == 1);

    // N'importe quel enfant, et sans attendre
    if ((pid = fork()) == 0) {
        sleep_ms(100);
        exit(7);
    }
    CHECK(waitpid(-1, &status, WNOHANG) == 0);
    CHECK(waitpid(-1, &status, 0) == pid && WEXITSTATUS(status) == 7);

    // exec : les arguments arrivent, l'ancien programme disparaît
    if ((pid = fork()) == 0) {
        execv(program, (char *[]){ program, "arguments", "", "two words", 0 });
        _exit(1);
    }
    CHECK(waitpid(pid, &status, 0) == pid && status == 33 << 8);

    // Les échecs de exec laissent le programme en vie
    char *none[] = { "x", 0 };
    CHECK(FAILS_WITH(execv("/bin/nothing", none), ENOENT));
    CHECK(FAILS_WITH(execv("/etc", none), EISDIR));
    CHECK(FAILS_WITH(execv("/etc/motd", none), EACCES));
    close(open("/tmp/text", O_WRONLY | O_CREAT, 0666));
    chmod("/tmp/text", 0755);
    CHECK(FAILS_WITH(execv("/tmp/text", none), ENOEXEC));
    unlink("/tmp/text");
    CHECK(FAILS_WITH(execv("/dev/null", none), ENOEXEC));
    static char big[40000];
    memset(big, 'x', sizeof(big) - 1);
    CHECK(FAILS_WITH(execv(program, (char *[]){ big, 0 }), E2BIG));
    CHECK(FAILS_WITH(execv(program, (char **)KERNEL_ADDRESS), EFAULT));
    CHECK(FAILS_WITH(execv(program, (char *[]){ (char *)KERNEL_ADDRESS, 0 }), EFAULT));
}

// Chaque programme a sa console, héritée de son parent
static void on_console_6(void)
{
    char c;
    CHECK(use_console(6) == 6 && use_console(0) == 6);
    CHECK(FAILS_WITH(use_console(7), EINVAL) && FAILS_WITH(use_console(-1), EINVAL));
    CHECK(tcsetpgrp(0, getpgid(0)) == 0);              // sans prendre le clavier de la 1
    int fd = open("/dev/console1", O_RDWR);
    CHECK(fd >= 0 && FAILS_WITH(read(fd, &c, 1), EINVAL) && write(fd, "\r", 1) == 1);
    int pid = fork(), status;
    if (pid == 0)
        exit(use_console(0));
    CHECK(waitpid(pid, &status, 0) == pid && WEXITSTATUS(status) == 6);
}

static void test_consoles(void)
{
    pid_t mine = tcgetpgrp(0);
    CHECK(use_console(0) == 1);
    CHECK(in_child(on_console_6) == 0);
    CHECK(use_console(0) == 1 && tcgetpgrp(0) == mine);
    CHECK(FAILS_WITH(show_console(0), EINVAL) && FAILS_WITH(show_console(7), EINVAL));
    CHECK(show_console(6) == 0 && show_console(1) == 0);
}

// ── Les images dans la console ──
#define SMALL 64                            // le côté des petites images, en pixels
static void test_many(void (*f)(void), int count);      // plus bas

// Cent petites images, posées un peu partout, bords de l'écran compris
static void put_small_images(void)
{
    static uint32_t pixels[SMALL * SMALL];
    int columns, rows;
    CHECK(console_size(1, &columns, &rows) == 0);
    for (int i = 0; i < 100; i++) {
        for (int p = 0; p < SMALL * SMALL; p++)
            pixels[p] = (uint32_t)(getpid() * 0x010203 + i * 0x040506 + p);
        printf("\033[%d;%dH", 1 + (getpid() + i * 7) % rows, 1 + (getpid() + i * 13) % columns);
        CHECK(console_image(1, pixels, 1 + i * 3 % SMALL, 1 + i * 5 % SMALL) == 0);
    }
}

// Le noyau garde une copie de chaque image : on lui en donne bien plus qu'il n'en
// garde, à plusieurs à la fois, et rien de faux ne doit l'atteindre. Tout se passe
// sur le second écran de la console, pour rendre le premier comme il était.
static void test_images(void)
{
    static uint32_t pixels[SMALL * SMALL];
    int columns, rows, width, height;
    CHECK(console_size(1, &columns, &rows) == 0);
    if (console_cell_size(1, &width, &height) < 0) {    // pas d'écran : rien à dessiner
        CHECK(FAILS_WITH(console_image(1, pixels, 1, 1), EINVAL));
        return;
    }
    long screen_width = (long)columns * width, screen_height = (long)rows * height;
    printf("\033[?1049h");

    // Des tailles impossibles, dont deux dont le produit ne tient pas sur 64 bits
    long sizes[][2] = { { 0, 1 }, { 1, 0 }, { -1, 1 }, { 1, -1 }, { screen_width + 1, 1 },
                        { 1, screen_height + 1 }, { 1L << 32 | 1, 1 }, { 1, 1L << 32 | 1 },
                        { 1L << 62, 1L << 62 }, { 1L << 32, 1L << 32 } };
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++)
        CHECK(syscall6(SYS_CONSOLE_IMAGE, 1, (long)pixels, sizes[i][0], sizes[i][1], 0, 0)
              == ERROR_INVALID);
    // Ailleurs que sur la console
    int null = open("/dev/null", O_RDWR), other = open("/dev/console6", O_RDWR);
    CHECK(null >= 0 && other >= 0);
    int not_console[] = { null, other, -1, 99 };
    for (unsigned i = 0; i < sizeof(not_console) / sizeof(not_console[0]); i++)
        CHECK(FAILS_WITH(console_image(not_console[i], pixels, 1, 1), ENOTTY));
    CHECK(syscall(SYS_CONSOLE_SIZE, 1, 2, 0) == ERROR_INVALID
          && syscall(SYS_CONSOLE_SIZE, null, CONSOLE_SIZE_CELL, 0) == ERROR_INVALID);
    close(null);
    close(other);
    // Des pixels là où il n'y a pas de mémoire, ou qui dépassent de la nôtre
    char *end = sbrk(0);
    long bad[] = { 0, 1, (long)end - 3, (long)KERNEL_ADDRESS, -1, (long)0x8000000000000000ul,
                   0x00007FFFFFFFF000, (long)0xFFFF800000000000ul };
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        CHECK(FAILS_WITH(console_image(1, (void *)bad[i], SMALL, SMALL), EFAULT));
    CHECK(FAILS_WITH(console_image(1, end - PAGE, (int)screen_width, (int)screen_height), EFAULT));

    // La plus grande possible, plusieurs fois, puis beaucoup de petites à plusieurs :
    // les anciennes doivent céder la place
    uint32_t *whole = malloc((size_t)(screen_width * screen_height) * sizeof(*whole));
    CHECK(whole != 0);
    for (int i = 0; i < 6; i++) {
        memset(whole, 40 * i, (size_t)(screen_width * screen_height) * sizeof(*whole));
        printf("\033[%d;%dH", 1 + i, 1 + 2 * i);
        CHECK(console_image(1, whole, (int)screen_width, (int)screen_height) == 0);
    }
    free(whole);
    test_many(put_small_images, 8);

    // Pour finir comme on a commencé, à une image d'un pixel près : effacer le second
    // écran, où plus rien ne montre alors les autres, que la suivante fait donc rendre
    printf("\033[?1049l\033[?1049h");
    CHECK(console_image(1, pixels, 1, 1) == 0);
    printf("\033[?1049l");
    fflush(stdout);
}

// Suspendre, reprendre, et viser tout un groupe
static void test_groups(void)
{
    int status, pid, other, fds[2], options = WNOHANG | WUNTRACED;
    char c;
    CHECK(FAILS_WITH(setpgid(1 << 30, 0), ESRCH) && FAILS_WITH(setpgid(getppid(), 0), ESRCH));
    CHECK(FAILS_WITH(setpgid(0, 1 << 30), EINVAL) && FAILS_WITH(getpgid(1 << 30), ESRCH));
    CHECK(FAILS_WITH(kill(-(1 << 30), SIGKILL), ESRCH));
    CHECK(FAILS_WITH(tcsetpgrp(0, 1 << 30), ESRCH));

    for (int computes = 0; computes < 2; computes++) {      // ou dort, ou calcule
        pipe(fds);
        if ((pid = fork()) == 0)
            for (;;) {
                write(fds[1], "x", 1);
                if (computes)
                    for (volatile int i = 0; i < 100000; i++)
                        ;
                else
                    sleep_ms(1);
            }
        close(fds[1]);
        CHECK(read(fds[0], &c, 1) == 1);
        CHECK(setpgid(pid, 0) == 0 && getpgid(pid) == pid && getpgid(0) != pid);
        for (int i = 0; i < 50; i++) {
            CHECK(kill(pid, SIGSTOP) == 0);
            CHECK(waitpid(pid, &status, WUNTRACED) == pid && WIFSTOPPED(status)
                  && WSTOPSIG(status) == SIGSTOP);
            CHECK(waitpid(pid, &status, options) == 0);        // annoncé une seule fois
            CHECK(kill(-pid, SIGCONT) == 0);
            CHECK(read(fds[0], &c, 1) == 1);
        }
        kill(pid, SIGSTOP);

        // Un voisin dans le même groupe. Suspendu ou non, la fin les prend tous deux.
        if ((other = fork()) == 0)
            for (;;)
                sleep_ms(1000);
        CHECK(setpgid(other, pid) == 0 && getpgid(other) == pid);
        CHECK(kill(-pid, SIGTERM) == 0);
        CHECK(waitpid(pid, &status, 0) == pid && WTERMSIG(status) == SIGTERM);
        CHECK(waitpid(other, &status, 0) == other && WTERMSIG(status) == SIGTERM);
        CHECK(FAILS_WITH(kill(-pid, 0), ESRCH));
        close(fds[0]);
    }

    // En arrière-plan, lire le clavier suspend, ou échoue si on l'ignore
    if ((pid = fork()) == 0) {
        setpgid(0, 0);
        signal(SIGTTIN, SIG_IGN);
        if (!FAILS_WITH(read_key(), EIO))
            _exit(1);
        signal(SIGTTIN, SIG_DFL);
        read_key();
        exit(2);
    }
    CHECK(waitpid(pid, &status, WUNTRACED) == pid && WIFSTOPPED(status)
          && WSTOPSIG(status) == SIGTTIN);
    CHECK(kill(pid, SIGKILL) == 0);
    CHECK(waitpid(pid, &status, 0) == pid && WTERMSIG(status) == SIGKILL);
}

// Abîme un octet à la fois dans l'en-tête d'un programme, puis le lance
static void test_damaged_programs(void)
{
    static uint8_t image[65536];
    int fd = open("/bin/pwd", O_RDONLY), status;
    long size = read(fd, image, sizeof(image));
    close(fd);
    CHECK(size > 1000);
    for (int i = 0; i < 400; i++) {
        uint8_t saved = image[i % 350];
        image[i % 350] ^= i < 350 ? 0xFF : 0x10;
        fd = open("/tmp/damaged", O_WRONLY | O_CREAT | O_TRUNC, 0666);
        CHECK(write_all(fd, image, (size_t)size) == size);
        close(fd);
        image[i % 350] = saved;
        int pid = fork();
        if (pid == 0) {
            int null = open("/dev/null", O_RDWR);
            dup2(null, 1);
            execv("/tmp/damaged", (char *[]){ "damaged", 0 });
            _exit(1);
        }
        CHECK(waitpid(pid, &status, 0) == pid);
    }
    unlink("/tmp/damaged");
}

// ── Les fautes ──
static void write_null(void)    { *(volatile int *)0 = 1; }
static void read_kernel(void)   { (void)*(volatile int *)KERNEL_ADDRESS; }
static void write_kernel(void)  { *(volatile int *)KERNEL_ADDRESS = 1; }
static void read_direct(void)   { (void)*(volatile int *)0xFFFF800000000000ul; }
static void write_code(void)    { *(volatile char *)(uintptr_t)write_null = 0; }
static void not_canonical(void) { *(volatile int *)0x8000000000000000ul = 1; }
static void run_data(void)      { static char ret[] = "\xC3"; ((void (*)(void))(uintptr_t)ret)(); }
static void run_kernel(void)    { ((void (*)(void))KERNEL_ADDRESS)(); }
static void divide(void)        { __asm__ volatile ("xor %%edx,%%edx; xor %%ecx,%%ecx; div %%ecx" : : "a"(1) : "ecx", "edx"); }
static void invalid(void)       { __asm__ volatile ("ud2"); }
static void halt(void)          { __asm__ volatile ("hlt"); }
static void stop_irqs(void)     { __asm__ volatile ("cli"); }
static void port(void)          { __asm__ volatile ("outb %%al, $0x64" : : "a"(0xFE)); }
static void read_cr3(void)      { __asm__ volatile ("mov %%cr3, %%rax" : : : "rax"); }
static void bad_iret(void)      { __asm__ volatile ("push $0; push $0; push $0; push $8; push $0; iretq"); }
static void bad_segment(void)   { __asm__ volatile ("mov %0, %%ds" : : "r"(0x2B)); }
static void breakpoint(void)    { __asm__ volatile ("int3"); }
static void step(void)          { __asm__ volatile ("pushf; orq $0x100, (%%rsp); popf; mov $39, %%eax; syscall; nop" : : : "rax", "rcx", "r11"); }
static void no_stack(void)      { __asm__ volatile ("mov $0x1000, %rsp; push %rax"); }
static void kernel_stack(void)  { __asm__ volatile ("mov $0xFFFFFFFF80100000, %rsp; push %rax"); }
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winfinite-recursion"
static int recurse(volatile int n) { volatile char space[1000]; space[0] = (char)n; return recurse(n + 1) + space[0]; }
#pragma GCC diagnostic pop
static void overflow(void)      { recurse(0); }

static void test_faults(void)
{
    static const struct {
        void (*run)(void);
        int signal;
    } faults[] = {
        { write_null, SIGSEGV }, { read_kernel, SIGSEGV },
        { write_kernel, SIGSEGV }, { read_direct, SIGSEGV },
        { write_code, SIGSEGV }, { not_canonical, SIGSEGV },
        { run_data, SIGSEGV }, { run_kernel, SIGSEGV },
        { divide, SIGFPE }, { invalid, SIGILL }, { halt, SIGSEGV },
        { stop_irqs, SIGSEGV }, { port, SIGSEGV }, { read_cr3, SIGSEGV },
        { bad_iret, SIGSEGV }, { bad_segment, SIGSEGV },
        { breakpoint, SIGSEGV }, { step, SIGTRAP }, { no_stack, SIGSEGV },
        { kernel_stack, SIGSEGV }, { overflow, SIGSEGV },
    };
    for (unsigned i = 0; i < sizeof(faults) / sizeof(faults[0]); i++) {
        int status = in_child(faults[i].run);
        if (WTERMSIG(status) != faults[i].signal) {
            printf("fault %u: status %x\n", i, (unsigned)status);
            fail(__LINE__, "wrong signal");
        }
    }
}

// ── Les adresses données au noyau ──
static void test_addresses(void)
{
    // Deux pages du tas, et rien après
    char *pages = sbrk(0);
    pages += (PAGE - (uintptr_t)pages % PAGE) % PAGE;
    CHECK(sbrk(pages + 2 * PAGE - (char *)sbrk(0)) != (void *)-1);
    char *end = pages + 2 * PAGE;
    long bad[] = { 0, 1, (long)end, (long)end - 3, (long)KERNEL_ADDRESS, -1, -8,
                   (long)0x8000000000000000ul, 0x00007FFFFFFFF000, 0x00007FFFFFFFEFFE,
                   (long)0xFFFF800000000000ul };
    int file = open("/tmp/addresses", O_RDWR | O_CREAT | O_TRUNC, 0666);
    int zero = open("/dev/zero", O_RDONLY), root = open("/", O_RDONLY);
    CHECK(file >= 0 && zero >= 0 && root >= 0);
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(syscall(SYS_WRITE, file, bad[i], 100) == ERROR_BAD_ADDRESS);
        CHECK(syscall(SYS_READ, zero, bad[i], 100) == ERROR_BAD_ADDRESS);
        CHECK(syscall(SYS_LIST, root, bad[i], 0) == ERROR_BAD_ADDRESS);
        CHECK(syscall(SYS_INFO, (long)"/", bad[i], 0) == ERROR_BAD_ADDRESS);
        CHECK(syscall(SYS_PIPE, bad[i], 0, 0) == ERROR_BAD_ADDRESS);
        if (i != 3 && i != 9) {          // là, un texte court pourrait tenir
            CHECK(syscall(SYS_OPEN, bad[i], 0, 0) == ERROR_BAD_ADDRESS);
            CHECK(syscall(SYS_EXEC, bad[i], 0, 0) == ERROR_BAD_ADDRESS);
            CHECK(syscall(SYS_CHDIR, bad[i], 0, 0) == ERROR_BAD_ADDRESS);
        }
    }
    CHECK(lseek(file, 0, SEEK_END) == 0);
    // Le noyau ne doit pas écrire dans notre code à notre place
    CHECK(FAILS_WITH(read(zero, (void *)(uintptr_t)write_null, 1), EFAULT));
    CHECK(write(file, (void *)(uintptr_t)write_null, 1) == 1);
    // Des tailles absurdes
    CHECK(syscall(SYS_WRITE, file, (long)end - 10, -1) < 0);
    CHECK(syscall(SYS_READ, zero, (long)end - 10, -1) == ERROR_BAD_ADDRESS);
    // Un texte qui finit au dernier octet possible, puis un sans fin
    memcpy(end - 5, "/etc", 5);
    int fd = open(end - 5, O_RDONLY);
    CHECK(fd >= 0);
    close(fd);
    end[-1] = 'x';
    CHECK(FAILS_WITH(open(end - 5, O_RDONLY), EFAULT));
    CHECK(syscall(123456, 0, 0, 0) == ERROR_NO_CALL && syscall(-1, 0, 0, 0) == ERROR_NO_CALL);
    for (int n = -2; n < 40; n++)
        if (n < 0 || n > root)
            CHECK(FAILS_WITH(close(n), EBADF) && syscall(SYS_DUP2, n, 5, 0) == ERROR_BAD_FD);
    CHECK(FAILS_WITH(dup2(zero, 1000), EBADF));
    // sbrk : la mémoire rendue ne l'est pas qu'en apparence, et revient à zéro
    pages[PAGE] = 'a';
    CHECK(sbrk(-(long)PAGE) != (void *)-1 && sbrk((long)PAGE) != (void *)-1 && pages[PAGE] == 0);
    close(file);
    close(zero);
    close(root);
    unlink("/tmp/addresses");
}

static void fuzz(void)                      // des demandes au hasard
{
    uint64_t seed = (uint64_t)getpid() * 0x9E3779B97F4A7C15ul;
    static long area[64];
    int null = open("/dev/null", O_RDWR);  // ni clavier, ni écran
    for (int fd = 0; fd < 3; fd++)
        dup2(null, fd);
    for (int i = 0; i < 3000; i++) {
        long a[4];
        for (int k = 0; k < 4; k++) {
            seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
            a[k] = seed % 5 == 0 ? (long)seed : seed % 5 == 1 ? (long)(seed >> 40) % 40
                 : seed % 5 == 2 ? (long)&area[seed >> 58] : seed % 5 == 3 ? -(long)(seed >> 60)
                 : (long)(KERNEL_ADDRESS + (seed >> 44));
        }
        static const int numbers[] = { 0, 1, 2, 3, 8, 9, 10, 11, 26, 12, 22, 33, 39, 59, 61, 79, 80, 83, 84,
                                       87, 110, 201, 1000, 1001, 1002, 1003, 1004,
                                       SYS_RENAME, SYS_SET_TIME, SYS_DISK_INFO, SYS_CONSOLE_SIZE,
                                       SYS_SIGNAL_RETURN, SYS_SIGNAL_BLOCK, SYS_ALARM,
                                       21, 86, 90, 92, 95, 102, 105, 106, 115, 116,
                                       41, 42, 43, 44, 45, 48, 49, 50, 51, 52, 54, SYS_NETWORK, SYS_CLOCK,
                                       SYS_CONSOLE_IMAGE, SYS_CONSOLE_CAPTURE };
        int number = numbers[(uint64_t)a[3] % (sizeof(numbers) / sizeof(numbers[0]))];
        syscall6(number, a[0], a[1], a[2], a[3] % 64, a[1] % 8, 0);
    }
}

static void test_random_calls(void)
{
    int pids[8], status;
    for (int i = 0; i < 8; i++)
        if ((pids[i] = fork()) == 0) {
            fuzz();
            exit(0);
        }
    sleep_ms(1500);
    for (int i = 0; i < 8; i++) {           // certains lisent un tube vide
        kill(pids[i], SIGKILL);
        CHECK(waitpid(pids[i], &status, 0) == pids[i]);
    }
}

// ── Les registres ──
static void test_registers(void)
{
    // Un appel système ne change que RAX, RCX et R11
    long ok;
    __asm__ volatile (
        "mov $1, %%rbx; mov $2, %%r8; mov $3, %%r9; mov $4, %%r10; mov $5, %%r12\n"
        "mov $6, %%r13; mov $7, %%r14; mov $8, %%r15; mov $9, %%rdi; mov $10, %%rsi\n"
        "mov $11, %%rdx; mov $39, %%eax; syscall\n"
        "add %%r8, %%rbx; add %%r9, %%rbx; add %%r10, %%rbx; add %%r12, %%rbx\n"
        "add %%r13, %%rbx; add %%r14, %%rbx; add %%r15, %%rbx; add %%rdi, %%rbx\n"
        "add %%rsi, %%rbx; add %%rdx, %%rbx; mov %%rbx, %0"
        : "=a"(ok) : : "rbx", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12",
                       "r13", "r14", "r15", "memory");
    CHECK(ok == 66);
    // Sens des copies inversé, et bit AC, en appelant le noyau
    char text[64];
    __asm__ volatile ("pushf; orq $0x40400, (%%rsp); popf; syscall; pushf; andq $~0x40400, (%%rsp); popf"
                      : "=a"(ok) : "a"((long)SYS_GETCWD), "D"(text), "S"(sizeof(text))
                      : "rcx", "r11", "memory");
    CHECK(ok == 2 && strcmp(text, "/") == 0);
}

// Chaque processus calcule avec ses propres registres SSE
static void compute(void)
{
    double x = getpid(), sum = 0, expected = 0;
    for (int round = 0; round < 40; round++) {
        sum = 0;
        for (int i = 1; i < 200000; i++)
            sum += x / i;
        if (round == 0)
            expected = sum;
        if (sum != expected)
            exit(1);
        syscall(SYS_GETPID, 0, 0, 0);
    }
}

static void test_many(void (*f)(void), int count)
{
    int status;
    for (int i = 0; i < count; i++) {
        int pid = fork();
        CHECK(pid >= 0);
        if (pid == 0) {
            f();
            exit(0);
        }
    }
    for (int i = 0; i < count; i++)
        CHECK(waitpid(-1, &status, 0) > 0 && status == 0);
}

static void fork_and_exec(void)
{
    int status;
    for (int i = 0; i < 15; i++) {
        int pid = fork();
        if (pid == 0)
            execv(program, (char *[]){ program, "nothing", 0 });
        if (pid < 0 || waitpid(pid, &status, 0) != pid || status)
            exit(1);
    }
}

// ── Les tubes et les signaux ──
static void test_pipes(void)
{
    static uint8_t data[10000];
    int fds[2], status;
    CHECK(pipe(fds) == 0);
    CHECK(FAILS_WITH(lseek(fds[0], 0, SEEK_CUR), ESPIPE));
    CHECK(FAILS_WITH(write(fds[0], "x", 1), EBADF));
    int pid = fork();
    if (pid == 0) {
        close(fds[0]);
        for (int i = 0; i < 100; i++) {     // un million d'octets dans un tampon de 4096
            memset(data, i, sizeof(data));
            CHECK(write_all(fds[1], data, sizeof(data)) == sizeof(data));
        }
        exit(0);
    }
    close(fds[1]);
    long total = 0, n;
    while ((n = read(fds[0], data, sizeof(data))) > 0) {
        for (long i = 0; i < n; i++)
            CHECK(data[i] == (uint8_t)((total + i) / (long)sizeof(data)));
        total += n;
    }
    CHECK(n == 0 && total == 100 * (long)sizeof(data));
    CHECK(waitpid(pid, &status, 0) == pid && status == 0);
    close(fds[0]);

    // Écrire quand plus personne ne lit
    if ((pid = fork()) == 0) {
        pipe(fds);
        close(fds[0]);
        signal(SIGPIPE, SIG_IGN);
        CHECK(FAILS_WITH(write(fds[1], "x", 1), EPIPE));
        signal(SIGPIPE, SIG_DFL);
        write(fds[1], "x", 1);
        exit(0);
    }
    CHECK(waitpid(pid, &status, 0) == pid && WTERMSIG(status) == SIGPIPE);
}

static void wait_forever(void)
{
    int fds[2];
    char c;
    pipe(fds);
    read(fds[0], &c, 1);
}
static void sleep_long(void) { sleep_ms(1000000); }
static void spin(void)       { for (;;) __asm__ volatile (""); }
static void wait_child(void) { if (!fork()) { sleep_ms(300); exit(0); } waitpid(-1, 0, 0); }
static void fill_pipe(void)
{
    int fds[2];
    pipe(fds);
    for (;;)
        write(fds[1], "full", 4);
}
static void stubborn(void)   { for (int i = 1; i < 32; i++) signal(i, SIG_IGN); spin(); }

static void test_signals(void)
{
    static void (*const victims[])(void) = { wait_forever, sleep_long, spin, wait_child,
                                             fill_pipe, stubborn };
    int status;
    for (unsigned i = 0; i < sizeof(victims) / sizeof(victims[0]); i++) {
        int pid = fork(), last = i == sizeof(victims) / sizeof(victims[0]) - 1;
        if (pid == 0) {
            victims[i]();
            exit(1);
        }
        sleep_ms(50);
        CHECK(kill(pid, 0) == 0);
        CHECK(kill(pid, SIGTERM) == 0);
        if (last) {                         // il refuse tous les signaux, sauf un
            sleep_ms(50);
            CHECK(waitpid(pid, &status, WNOHANG) == 0);
            CHECK(kill(pid, SIGKILL) == 0);
        }
        CHECK(waitpid(pid, &status, 0) == pid);
        CHECK(WTERMSIG(status) == (last ? SIGKILL : SIGTERM));
        CHECK(FAILS_WITH(kill(pid, 0), ESRCH));
    }
    CHECK(signal(SIGKILL, SIG_IGN) == SIG_ERR && errno == EINVAL);
    CHECK(FAILS_WITH(kill(0, SIGKILL), ESRCH));
}

// ── Les fonctions appelées par un signal ──
static volatile int calls, last_signal, inside, deepest;
static char *hidden_page;

static void count_call(int signal)
{
    inside++;
    if (inside > deepest)
        deepest = inside;
    calls++;
    last_signal = signal;
    inside--;
}
static void send_again(int signal)          // elle-même : seulement après sa fin
{
    inside++;
    if (inside > deepest)
        deepest = inside;
    if (calls++ < 5)
        kill(getpid(), signal);
    inside--;
}
static void use_registers(int signal)       // abîme tout ce qu'elle peut
{
    volatile double x = signal;
    __asm__ volatile ("xorps %%xmm0, %%xmm0; xorps %%xmm7, %%xmm7; mov $-1, %%rax; mov $-1, %%rcx\n"
                      "mov $-1, %%rdx; mov $-1, %%r8; mov $-1, %%r11; std; cld; cmp %%rax, %%rax"
                      : : : "xmm0", "xmm7", "rax", "rcx", "rdx", "r8", "r11", "cc");
    for (int i = 0; i < 10; i++)
        x = x * 1.5 + 1;
    calls++;
}
static void show_page(int signal)
{
    last_signal = signal;
    calls++;
    mprotect(hidden_page, PAGE, PROT_READ | PROT_WRITE);
}
static void leave_7(int signal) { exit(signal == SIGFPE ? 7 : 8); }
static void handle_then_fail(void)          // une faute dans sa propre fonction : la fin
{
    signal(SIGSEGV, (void (*)(int))(uintptr_t)write_null);
    write_null();
}
static void no_room_for_signal(void)
{
    signal(SIGSEGV, leave_7);
    no_stack();
}
static void bad_return(void)                // un faux état à reprendre
{
    uint64_t seed = (uint64_t)getpid() * 0x9E3779B97F4A7C15ul;
    static uint64_t state[100];
    for (int i = 0; i < 100; i++) {
        seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
        state[i] = seed % 3 ? seed : 0x23;
    }
    __asm__ volatile ("mov %0, %%rsp; mov $1014, %%eax; syscall" : : "r"(&state[3]) : "rax");
}

static void test_handlers(void)
{
    int status, pid, fds[2], me = getpid();
    char c;
    calls = deepest = 0;
    CHECK(signal(SIGUSR1, count_call) != SIG_ERR);
    for (int i = 1; i <= 100; i++)
        CHECK(kill(me, SIGUSR1) == 0 && calls == i && last_signal == SIGUSR1);
    CHECK(signal(SIGKILL, count_call) == SIG_ERR && errno == EINVAL);
    CHECK(signal(SIGSTOP, count_call) == SIG_ERR && errno == EINVAL);
    CHECK(signal(SIGUSR1, (void (*)(int))KERNEL_ADDRESS) == SIG_ERR && errno == EFAULT);

    // Une fonction n'est pas interrompue par son propre signal
    calls = deepest = 0;
    signal(SIGUSR2, send_again);
    kill(me, SIGUSR2);
    CHECK(calls == 6 && deepest == 1);

    // Bloqué, il attend ; plusieurs fois le même n'en font qu'un
    signal(SIGUSR2, count_call);
    calls = 0;
    CHECK(block_signals(SIGNAL_SET(SIGUSR1) | SIGNAL_SET(SIGKILL)) == 0);
    CHECK(blocked_signals() == SIGNAL_SET(SIGUSR1));
    kill(me, SIGUSR1);
    kill(me, SIGUSR1);
    CHECK(calls == 0 && kill(me, SIGUSR2) == 0 && calls == 1);
    CHECK(FAILS_WITH(wait_signal(0), EINTR) && calls == 2);
    CHECK(blocked_signals() == SIGNAL_SET(SIGUSR1));
    block_signals(0);
    CHECK(calls == 2);

    // Une attente est interrompue ; l'alarme
    calls = 0;
    signal(SIGALRM, count_call);
    pipe(fds);
    CHECK(alarm_ms(50) == 0 && FAILS_WITH(read(fds[0], &c, 1), EINTR) && calls == 1);
    CHECK(alarm_ms(50) == 0 && FAILS_WITH(sleep_ms(5000), EINTR) && calls == 2);
    CHECK(alarm_ms(100000) == 0 && alarm_ms(0) > 90000 && calls == 2);
    signal(SIGALRM, SIG_DFL);
    if ((pid = fork()) == 0) {
        alarm_ms(30);
        spin();
    }
    CHECK(waitpid(pid, &status, 0) == pid && WTERMSIG(status) == SIGALRM);

    // Un enfant qui finit prévient son parent, et wait le trouve quand même
    calls = 0;
    signal(SIGCHLD, count_call);
    for (int i = 0; i < 20; i++) {
        if ((pid = fork()) == 0) {
            sleep_ms(i % 3);
            exit(i);
        }
        CHECK(waitpid(pid, &status, 0) == pid && WEXITSTATUS(status) == i);
    }
    CHECK(calls == 20 && last_signal == SIGCHLD);
    signal(SIGCHLD, SIG_DFL);

    // Fork garde les fonctions, exec les oublie
    calls = 0;
    if ((pid = fork()) == 0) {
        kill(getpid(), SIGUSR1);
        exit(calls == 1 ? 0 : 1);
    }
    CHECK(waitpid(pid, &status, 0) == pid && status == 0 && calls == 0);
    if ((pid = fork()) == 0)
        execv("/bin/sleep", (char *[]){ "sleep", "100", 0 });
    sleep_ms(100);
    kill(pid, SIGUSR1);
    CHECK(waitpid(pid, &status, 0) == pid && WTERMSIG(status) == SIGUSR1);

    // Suspendu, il ne fait rien avant d'être repris
    close(fds[0]);
    close(fds[1]);
    pipe(fds);
    if ((pid = fork()) == 0) {
        signal(SIGCONT, count_call);
        write(fds[1], "x", 1);
        while (calls < 2)
            wait_signal(0);
        exit(calls);
    }
    CHECK(read(fds[0], &c, 1) == 1);
    kill(pid, SIGSTOP);
    CHECK(waitpid(pid, &status, WUNTRACED) == pid && WIFSTOPPED(status));
    kill(pid, SIGUSR1);
    sleep_ms(20);
    CHECK(waitpid(pid, &status, WNOHANG) == 0);
    kill(pid, SIGCONT);
    CHECK(waitpid(pid, &status, 0) == pid && status == 2 << 8);
    close(fds[0]);
    close(fds[1]);

    // Réparer une faute, et refaire l'instruction
    calls = 0;
    hidden_page = map(0, PAGE, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    signal(SIGSEGV, show_page);
    *(volatile char *)hidden_page = 'a';
    CHECK(calls == 1 && last_signal == SIGSEGV && hidden_page[0] == 'a');
    signal(SIGSEGV, SIG_DFL);
    munmap(hidden_page, PAGE);
    if ((pid = fork()) == 0) {
        signal(SIGFPE, leave_7);
        divide();
    }
    CHECK(waitpid(pid, &status, 0) == pid && status == 7 << 8);
    CHECK(WTERMSIG(in_child(handle_then_fail)) == SIGSEGV);
    CHECK(WTERMSIG(in_child(no_room_for_signal)) == SIGSEGV);
    for (int i = 0; i < 30; i++)
        CHECK(WTERMSIG(in_child(bad_return)) != 0);

    // Des signaux n'importe quand : le calcul n'en voit rien
    CHECK(pipe(fds) == 0);
    if ((pid = fork()) == 0) {
        signal(SIGUSR1, use_registers);
        calls = 0;
        write(fds[1], "x", 1);              // avant, le signal l'arrêterait
        compute();
        exit(calls > 0 ? 0 : 1);
    }
    CHECK(read(fds[0], &c, 1) == 1);
    close(fds[0]);
    close(fds[1]);
    while (waitpid(pid, &status, WNOHANG) == 0) {
        kill(pid, SIGUSR1);
        for (volatile int i = 0; i < 3000; i++)
            ;
    }
    CHECK(status == 0);
    signal(SIGUSR1, SIG_DFL);
    signal(SIGUSR2, SIG_DFL);
}

// ── mmap et copy-on-write ──
static long my_memory(void)                 // ce que ce programme occupe, en Ko
{
    static char list[40000];
    int fd = open("/proc/processes", O_RDONLY), me = getpid();
    long n = read(fd, list, sizeof(list) - 1), value[7] = { 0 };
    close(fd);
    list[n > 0 ? n : 0] = 0;
    for (const char *s = strchr(list, '\n'); s && *++s; s = strchr(s, '\n')) {
        const char *c = s;
        for (int i = 0; i < 7; i++) {       // PID PARENT USER CONSOLE STATE TIME MEMORY
            value[i] = 0;
            while (*c == ' ')
                c++;
            for (; *c && *c != ' '; c++)
                value[i] = *c >= '0' && *c <= '9' ? value[i] * 10 + *c - '0' : 0;
        }
        if (value[0] == me)
            return value[6];
    }
    return -1;
}

#define MAP(size, kind) map(0, size, PROT_READ | PROT_WRITE, (kind) | MAP_ANONYMOUS, -1, 0)

static void touch_protected(void)
{
    char *p = MAP(2 * PAGE, MAP_PRIVATE);
    p[0] = p[PAGE] = 1;
    CHECK(mprotect(p, PAGE, PROT_READ) == 0 && p[0] == 1);
    p[PAGE] = 2;
    p[0] = 2;                               // ici
}
static void touch_hidden(void)
{
    volatile char *p = MAP(PAGE, MAP_PRIVATE);
    p[0] = 1;
    CHECK(mprotect((void *)p, PAGE, PROT_NONE) == 0);
    CHECK(FAILS_WITH(write(1, (void *)p, 1), EFAULT));
    (void)p[0];
}
static void touch_removed(void)
{
    volatile char *p = MAP(3 * PAGE, MAP_PRIVATE);
    p[PAGE] = 1;
    CHECK(munmap((char *)p + PAGE, PAGE) == 0);
    p[0] = p[2 * PAGE] = 1;
    p[PAGE] = 1;
}
static void touch_after_file(void)
{
    int fd = open("/etc/motd", O_RDONLY);
    const volatile char *p = map(0, 100 * PAGE, PROT_READ, MAP_PRIVATE, fd, 0);
    CHECK(p && p[0]);
    (void)p[99 * PAGE];
}

static void test_mmap(void)
{
    int status, pid;
    // Cent mégaoctets, presque gratuits tant qu'on n'y touche pas
    long before = my_memory();
    CHECK(before > 0);
    char *big = MAP(100 << 20, MAP_PRIVATE);
    CHECK(big && my_memory() - before < 100);
    for (int i = 0; i < 100; i++)
        CHECK(big[i << 20] == 0 && (big[i << 20] = (char)i) == (char)i);
    CHECK(my_memory() - before >= 400 && my_memory() - before < 500);

    // Après fork, les mêmes pages, jusqu'à la première écriture
    long left = free_memory();
    if ((pid = fork()) == 0) {
        CHECK(left - free_memory() < 600);  // ses tables, et non 100 pages de plus
        for (int i = 0; i < 100; i++)
            CHECK(big[i << 20] == (char)i);
        big[5 << 20] = 55;
        int fd = open("/dev/zero", O_RDONLY);      // le noyau aussi fait une copie
        CHECK(read(fd, &big[6 << 20], 1) == 1 && big[6 << 20] == 0);
        exit(0);
    }
    CHECK(waitpid(pid, &status, 0) == pid && status == 0);
    CHECK(big[5 << 20] == 5 && big[6 << 20] == 6);
    CHECK(munmap(big, 100 << 20) == 0 && my_memory() - before < 100);

    // Partagée : chacun voit ce que l'autre écrit
    volatile int *shared = MAP(3 * PAGE, MAP_SHARED);
    CHECK(shared);
    shared[0] = 1;
    if ((pid = fork()) == 0) {
        for (int i = 0; i < 1000 && shared[0] != 2; i++)
            sleep_ms(1);
        shared[2000] = shared[0] + 40;      // une page que personne n'avait touchée
        exit(0);
    }
    shared[0] = 2;
    CHECK(waitpid(pid, &status, 0) == pid && status == 0 && shared[2000] == 42);
    CHECK(munmap((void *)shared, 3 * PAGE) == 0);

    // Un fichier : en privé il ne change pas, partagé il change
    static char text[3 * PAGE];
    for (int where = 0; where < 2; where++) {
        const char *path = where ? "/home/mmap.test" : "/tmp/mmap.test";
        int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0666);
        for (unsigned i = 0; i < sizeof(text); i++)
            text[i] = (char)('a' + i % 23);
        CHECK(write_all(fd, text, 2 * PAGE + 10) == 2 * PAGE + 10);
        char *mine = map(0, 3 * PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
        char *both = map(0, 2 * PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, PAGE);
        CHECK(mine && both && memcmp(mine, text, 2 * PAGE + 10) == 0);
        CHECK(mine[2 * PAGE + 10] == 0 && both[0] == text[PAGE]);
        mine[0] = '!';
        both[1] = '?';
        if ((pid = fork()) == 0) {          // un autre programme, par le nom du fichier
            int again = open(path, O_RDONLY);
            const char *third = map(0, PAGE, PROT_READ, MAP_SHARED, again, PAGE);
            exit(third && third[1] == '?' ? 0 : 1);
        }
        CHECK(waitpid(pid, &status, 0) == pid && status == 0);
        CHECK(msync(both, 2 * PAGE, MS_SYNC) == 0);
        close(fd);
        both[PAGE + 2] = '#';               // écrit au plus tard par munmap
        CHECK(munmap(both, 2 * PAGE) == 0 && munmap(mine, 3 * PAGE) == 0);
        fd = open(path, O_RDONLY);
        CHECK(read(fd, text, sizeof(text)) == 2 * PAGE + 10);
        CHECK(text[0] == 'a' && text[PAGE + 1] == '?' && text[2 * PAGE + 2] == '#');
        CHECK(!map(0, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) && errno == EACCES);
        both = map(0, PAGE, PROT_READ, MAP_SHARED, fd, 0);
        CHECK(both && FAILS_WITH(mprotect(both, PAGE, PROT_READ | PROT_WRITE), EACCES));
        munmap(both, PAGE);
        close(fd);
        CHECK(unlink(path) == 0);
    }

    // Ce qui est refusé
    CHECK(!map(0, PAGE, PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    CHECK(!MAP(0, MAP_PRIVATE) && !MAP(1ul << 63, MAP_PRIVATE) && !MAP(PAGE, 0));
    CHECK(!map((void *)KERNEL_ADDRESS, PAGE, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0));
    CHECK(!map(0, PAGE, PROT_READ, MAP_PRIVATE, 31, 0) && errno == EBADF);
    CHECK(FAILS_WITH(munmap((void *)KERNEL_ADDRESS, PAGE), EINVAL) && FAILS_WITH(munmap(&status, 1), EINVAL));
    CHECK(FAILS_WITH(munmap((void *)0x7FFFFFFFE000, PAGE), EINVAL));   // la pile
    char *fixed = map((void *)0x100000000, 2 * PAGE, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    CHECK(fixed == (char *)0x100000000);
    fixed[PAGE] = 3;                        // une zone par-dessus : la page est neuve
    CHECK(map(fixed + PAGE, PAGE, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0));
    CHECK(fixed[PAGE] == 0 && munmap(fixed, 2 * PAGE) == 0);

    CHECK(WTERMSIG(in_child(touch_protected)) == SIGSEGV);
    CHECK(WTERMSIG(in_child(touch_hidden)) == SIGSEGV);
    CHECK(WTERMSIG(in_child(touch_removed)) == SIGSEGV);
    CHECK(WTERMSIG(in_child(touch_after_file)) == SIGBUS);
}

static void mmap_at_random(void)            // à plusieurs, sans jamais gêner le noyau
{
    static char *zones[40];
    static size_t sizes[40];
    static int marks[40];
    uint32_t seed = (uint32_t)getpid();
    for (int i = 0; i < 1500; i++) {
        seed = seed * 1103515245 + 12345;
        int k = (int)(seed >> 16) % 40, page = (int)(seed >> 8) % 8;
        if (zones[k]) {
            for (size_t j = 0; j < sizes[k]; j += PAGE)
                CHECK(zones[k][j] == (char)marks[k]);
            if (page == 0) {                // l'enfant change tout, nous ne voyons rien
                int pid = fork(), status;
                if (pid == 0) {
                    memset(zones[k], 99, sizes[k]);
                    exit(0);
                }
                if (pid > 0)
                    CHECK(waitpid(pid, &status, 0) == pid && status == 0);
            }
            CHECK(munmap(zones[k], sizes[k]) == 0);
        }
        sizes[k] = (size_t)(page + 1) * PAGE;
        marks[k] = i;
        zones[k] = MAP(sizes[k], MAP_PRIVATE);
        CHECK(zones[k]);
        memset(zones[k], i, sizes[k]);
    }
}

// ── Prendre tout ce qu'il y a ──
static void take_all_memory(void)
{
    for (;;) {
        char *p = sbrk(1 << 20);
        if (p == (void *)-1)                             // 1 Go, le maximum permis : trop de
            kill(getpid(), SIGKILL);    // mémoire dans ce PC pour l'épuiser
        for (unsigned long i = 0; i < 1 << 20; i += PAGE)
            p[i] = 1;
    }
}

static void many_children(void)             // sans jamais les attendre
{
    int n = 0;
    for (; n < 1000; n++) {
        int pid = fork();
        if (pid == 0) {
            sleep_ms(1500);
            exit(0);
        }
        if (pid < 0) {
            CHECK(errno == EAGAIN || errno == ENOMEM);
            break;
        }
    }
    CHECK(n > 50 && n < 1000);
}

static void fill_files(void)                // dans les fichiers, qui sont en mémoire
{
    static char data[65536];
    int fd = open("/tmp/big", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    long n;
    while ((n = write(fd, data, sizeof(data))) == sizeof(data))
        ;
    CHECK(n > 0 || errno == ENOSPC || errno == ENOMEM);
    close(fd);
    CHECK(unlink("/tmp/big") == 0);
}

static void test_malloc(void)
{
    static uint8_t *blocks[200];
    static size_t sizes[200];
    uint32_t seed = 1;
    for (int i = 0; i < 20000; i++) {
        seed = seed * 1103515245 + 12345;
        int k = (int)(seed >> 16) % 200;
        if (blocks[k]) {
            for (size_t j = 0; j < sizes[k]; j += 37)
                CHECK(blocks[k][j] == (uint8_t)k);
            free(blocks[k]);
        }
        sizes[k] = (seed >> 8) % 3000;
        CHECK((blocks[k] = malloc(sizes[k])) && (uintptr_t)blocks[k] % 16 == 0);
        memset(blocks[k], k, sizes[k]);
    }
    for (int k = 0; k < 200; k++) {
        free(blocks[k]);
        blocks[k] = 0;
    }
}

// ── Les droits ──
#define OTHER 4242                          // un utilisateur sans nom

static void become_other(void)
{
    gid_t groups[2] = { 77, 78 };
    CHECK(setgroups(2, groups) == 0 && setgid(OTHER) == 0 && setuid(OTHER) == 0);
}

static const char *folder;                  // où sont faits ces essais

static char *path_to(const char *name)
{
    static char paths[8][64];
    static int next;
    char *path = paths[next++ % 8];
    snprintf(path, 64, "%s/rights.test/%s", folder, name);
    return path;
}

// Tous les droits possibles, vus par le propriétaire, un membre du groupe et un autre
static void check_every_mode(void)
{
    static const char *const names[] = { "owner", "group", "other" };
    become_other();
    for (int who = 0; who < 3; who++)
        for (unsigned m = 0; m < 8; m++) {
            char name[16];
            snprintf(name, sizeof(name), "%s%u", names[who], m);
            const char *path = path_to(name);
            for (int wanted = 1; wanted < 8; wanted++)
                CHECK(wanted & ~m ? FAILS_WITH(access(path, wanted), EACCES) : access(path, wanted) == 0);
            int fd = open(path, O_RDONLY);
            CHECK(m & 4 ? close(fd) == 0 : fd < 0 && errno == EACCES);
            fd = open(path, O_WRONLY);
            CHECK(m & 2 ? close(fd) == 0 : fd < 0 && errno == EACCES);
            fd = open(path, O_RDWR | O_TRUNC);
            CHECK((m & 6) == 6 ? close(fd) == 0 : fd < 0 && errno == EACCES);
            CHECK(FAILS_WITH(execv(path, (char *[]){ "x", 0 }), m & 1 ? ENOEXEC : EACCES));
            CHECK(who ? FAILS_WITH(chmod(path, 0777), EPERM) : chmod(path, 0700 + m) == 0);
        }
}

// Ce qui est réservé à root
static void check_limits(void)
{
    gid_t groups[MAX_GROUPS];
    struct stat info;
    become_other();
    CHECK(getuid() == OTHER && geteuid() == OTHER && getgid() == OTHER && getegid() == OTHER);
    CHECK(getgroups(MAX_GROUPS, groups) == 2 && groups[0] == 77 && groups[1] == 78);
    CHECK(FAILS_WITH(getgroups(1, groups), EINVAL));
    CHECK(FAILS_WITH(setuid(0), EPERM) && FAILS_WITH(setgid(0), EPERM));
    CHECK(FAILS_WITH(setgroups(1, groups), EPERM) && setuid(OTHER) == 0);
    CHECK(FAILS_WITH(kill(getppid(), SIGKILL), EPERM));
    CHECK(kill(-getpgid(getppid()), 0) == 0);      // nous en sommes
    CHECK(FAILS_WITH(power(POWER_OFF), EPERM) && FAILS_WITH(use_console(2), EPERM));
    CHECK(FAILS_WITH(show_console(2), EPERM) && FAILS_WITH(hang_up(), EPERM));
    CHECK(FAILS_WITH(open("/dev/usb0", O_RDONLY), EACCES));
    CHECK(FAILS_WITH(open("/dev/console2", O_WRONLY), EACCES));
    CHECK(FAILS_WITH(open("/etc/shadow", O_RDONLY), EACCES));
    CHECK(FAILS_WITH(open("/proc/1/maps", O_RDONLY), EACCES));
    CHECK(FAILS_WITH(mkdir("/bin/x", 0777), EACCES) && rmdir("/home") != 0);
    CHECK(FAILS_WITH(open("/etc/motd", O_WRONLY | O_CREAT, 0666), EACCES));
    CHECK(FAILS_WITH(open("/etc/new", O_WRONLY | O_CREAT, 0666), EACCES));
    CHECK(rename("/etc/motd", "/tmp/x") != 0 && FAILS_WITH(rename("/etc/motd", "/etc/x"), EACCES));

    // Ce qu'on crée est à soi, selon umask
    umask(037);
    CHECK(close(open(path_to("mine"), O_WRONLY | O_CREAT | O_EXCL, 0666)) == 0);
    CHECK(FAILS_WITH(open(path_to("mine"), O_WRONLY | O_CREAT | O_EXCL, 0666), EEXIST));
    CHECK(stat(path_to("mine"), &info) == 0 && (info.st_mode & 07777) == 0640);
    CHECK(info.st_uid == OTHER && info.st_gid == OTHER);
    CHECK(FAILS_WITH(chown(path_to("mine"), 0, (gid_t)-1), EPERM));
    CHECK(FAILS_WITH(chown(path_to("mine"), (uid_t)-1, 0), EPERM));
    CHECK(chown(path_to("mine"), OTHER, 78) == 0);
    // Lire et écrire restent permis par un fichier déjà ouvert
    int fd = open(path_to("mine"), O_RDWR);
    CHECK(chmod(path_to("mine"), 0) == 0 && write(fd, "x", 1) == 1);
    CHECK(FAILS_WITH(open(path_to("mine"), O_RDONLY), EACCES));

    // Dans un dossier « sticky », on ne touche pas à ce qui est aux autres
    CHECK(FAILS_WITH(unlink(path_to("theirs")), EPERM));
    CHECK(FAILS_WITH(rename(path_to("theirs"), path_to("x")), EPERM));
    CHECK(FAILS_WITH(rename(path_to("mine"), path_to("theirs")), EPERM));
    CHECK(FAILS_WITH(link(path_to("theirs"), path_to("x")), EPERM));
    CHECK(FAILS_WITH(utime(path_to("theirs"), &(struct utimbuf){ 1, 1 }), EPERM));
    CHECK(link(path_to("mine"), path_to("mine2")) == 0 && unlink(path_to("mine")) == 0);
    CHECK(stat(path_to("mine2"), &info) == 0 && info.st_nlink == 1 && info.st_size == 1);
    CHECK(unlink(path_to("mine2")) == 0);

    // Sans x sur un dossier, rien de ce qu'il contient n'est accessible
    CHECK(FAILS_WITH(open(path_to("closed/file"), O_RDONLY), EACCES));
    CHECK(FAILS_WITH(stat(path_to("closed/file"), &info), EACCES));
    CHECK(FAILS_WITH(chdir(path_to("closed")), EACCES));
    CHECK(close(open(path_to("closed"), O_RDONLY)) == 0);      // mais r suffit pour les noms
}

// Un programme setuid : voir « who » dans main
static void check_set_user(void)
{
    char *words[] = { program, "who", 0 };
    become_other();
    int pid = fork(), status;
    if (pid == 0)
        _exit(execv(path_to("program"), words) < 0 ? 127 : 0);
    CHECK(waitpid(pid, &status, 0) == pid && status == 55 << 8);
}

static void copy_program(const char *to)
{
    static char buffer[65536];
    int in = open(program, O_RDONLY), out = open(to, O_WRONLY | O_CREAT, 0666);
    long n;
    while ((n = read(in, buffer, sizeof(buffer))) > 0)
        CHECK(write_all(out, buffer, (size_t)n) == n);
    close(in);
    close(out);
}

static void test_rights(void)
{
    static const char *const folders[] = { "/tmp", "/home" };
    for (int i = 0; i < 2; i++) {
        struct stat info;
        char name[16];
        folder = folders[i];
        CHECK(mkdir(path_to(""), 0777) == 0 && chmod(path_to(""), 01777) == 0);
        for (unsigned m = 0; m < 8; m++)
            for (int who = 0; who < 3; who++) {
                snprintf(name, sizeof(name), "%s%u", who == 0 ? "owner" : who == 1 ? "group" : "other", m);
                int fd = open(path_to(name), O_WRONLY | O_CREAT, 0666);
                write(fd, "text", 4);
                close(fd);
                // Les deux autres chiffres sont l'inverse : le prendre par erreur se verrait
                unsigned mode = who == 0 ? m << 6 | (7 - m) * 011 : who == 1
                              ? m << 3 | (7 - m) * 0101 : m | (7 - m) * 0110;
                CHECK(chown(path_to(name), who ? 1 : OTHER, who == 1 ? 78 : 1) == 0);
                CHECK(chmod(path_to(name), mode) == 0);
                CHECK(stat(path_to(name), &info) == 0 && (info.st_mode & 07777) == mode);
            }
        CHECK(in_child(check_every_mode) == 0);

        close(open(path_to("theirs"), O_WRONLY | O_CREAT, 0666));
        chmod(path_to("theirs"), 0666);
        mkdir(path_to("closed"), 0777);
        close(open(path_to("closed/file"), O_WRONLY | O_CREAT, 0666));
        chmod(path_to("closed/file"), 0666);
        chmod(path_to("closed"), 0666);
        CHECK(in_child(check_limits) == 0);
        unlink(path_to("closed/file"));
        rmdir(path_to("closed"));

        copy_program(path_to("program"));
        CHECK(chown(path_to("program"), 5, 6) == 0 && chmod(path_to("program"), 06755) == 0);
        CHECK(in_child(check_set_user) == 0);
        // Le modifier ou le donner lui retire ce pouvoir
        int fd = open(path_to("program"), O_WRONLY | O_APPEND);
        close(fd);
        CHECK(stat(path_to("program"), &info) == 0 && (info.st_mode & 07777) == 0755 && info.st_uid == 5);
        chmod(path_to("program"), 04755);
        CHECK(chown(path_to("program"), 7, (gid_t)-1) == 0);
        CHECK(stat(path_to("program"), &info) == 0 && (info.st_mode & 07777) == 0755 && info.st_gid == 6);

        char path[64];
        snprintf(path, sizeof(path), "%s/rights.test", folder);
        // Tout effacer. Le dossier est relu à chaque fois : effacer pendant la lecture
        // décale ce qui reste, et readdir en sauterait.
        for (;;) {
            DIR *directory = opendir(path);
            CHECK(directory);
            struct dirent *e;
            while ((e = readdir(directory)) && (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")))
                ;
            char name[64];
            snprintf(name, sizeof(name), "%s", e ? e->d_name : "");
            closedir(directory);
            if (!e)
                break;
            CHECK(unlink(path_to(name)) == 0);
        }
        CHECK(rmdir(path) == 0);
    }
    CHECK(umask(022) == 022);
}

// ── La capture d'écran ──
static void capture_as_other(void)
{
    int width, height;
    become_other();
    // Sa console, oui ; celle d'un autre, non
    CHECK(console_capture(0, 0, 0, &width, &height) == 0);
    CHECK(console_capture(1, 0, 0, &width, &height) == 0);
    CHECK(FAILS_WITH(console_capture(2, 0, 0, &width, &height), EPERM));
}

// Une image posée à l'écran doit se retrouver dans la capture, au pixel près, et rien de
// faux ne doit atteindre le noyau
static void test_capture(void)
{
    static uint32_t image[SMALL * SMALL];
    int width = 0, height = 0, columns, rows, cell_width, cell_height;
    if (console_cell_size(1, &cell_width, &cell_height) < 0) {      // pas d'écran
        CHECK(FAILS_WITH(console_capture(0, 0, 0, &width, &height), ENODEV));
        return;
    }
    CHECK(console_capture(0, 0, 0, &width, &height) == 0 && console_size(1, &columns, &rows) == 0);
    CHECK(width >= columns * cell_width && height >= rows * cell_height && width >= SMALL);
    size_t size = (size_t)width * (size_t)height * 4;
    uint32_t *pixels = malloc(size);
    CHECK(pixels != 0);

    // Une console qui n'existe pas, une mémoire trop petite, absente, ou qui s'arrête
    // avant la fin
    CHECK(FAILS_WITH(console_capture(7, pixels, size, &width, &height), EINVAL)
          && FAILS_WITH(console_capture(-1, pixels, size, &width, &height), EINVAL));
    CHECK(FAILS_WITH(console_capture(0, pixels, size - 1, &width, &height), EINVAL)
          && FAILS_WITH(console_capture(0, pixels, 1, &width, &height), EINVAL));
    char *end = sbrk(0);
    long bad[] = { 0, 1, (long)KERNEL_ADDRESS, -1, (long)0x8000000000000000ul,
                   0x00007FFFFFFFF000, (long)0xFFFF800000000000ul, (long)(end - PAGE) };
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        CHECK(FAILS_WITH(console_capture(0, (void *)bad[i], size, &width, &height), EFAULT));

    // Sur le second écran : l'image en haut à gauche, le curseur plus bas pour qu'il ne
    // soit pas dessiné dessus
    for (int p = 0; p < SMALL * SMALL; p++)
        image[p] = (uint32_t)p * 0x010305 & 0xFFFFFF;
    printf("\033[?1049h\033[H");
    CHECK(console_image(1, image, SMALL, SMALL) == 0);
    printf("\033[%d;1H", rows);
    memset(pixels, 0x55, size);
    CHECK(console_capture(0, pixels, size, &width, &height) == 0);
    int different = 0;
    for (int y = 0; y < SMALL; y++)
        for (int x = 0; x < SMALL; x++)
            different += (pixels[y * width + x] & 0xFFFFFF) != image[y * SMALL + x];
    CHECK(different == 0);
    // À côté de l'image, le fond noir
    CHECK((pixels[SMALL * width + width - 1] & 0xFFFFFF) == 0);
    // Une autre console : root en a le droit
    CHECK(console_capture(6, pixels, size, &width, &height) == 0);
    printf("\033[?1049l");
    fflush(stdout);
    free(pixels);
    CHECK(in_child(capture_as_other) == 0);
}

static void random_calls_as_other(void)
{
    become_other();
    test_random_calls();
}

static void step_done(const char *name)
{
    printf("  %-28s ok\n", name);
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "nothing") == 0)
        return 0;
    if (argc > 1 && strcmp(argv[1], "who") == 0)
        return geteuid() == 5 && getegid() == 6 && getuid() == OTHER && getgid() == OTHER
            && FAILS_WITH(setuid(0), EPERM) && setuid(OTHER) == 0 && geteuid() == OTHER
            && FAILS_WITH(setuid(5), EPERM) ? 55 : 1;
    if (argc > 1)                           // voir test_processes
        return argc == 4 && strcmp(argv[1], "arguments") == 0 && !argv[2][0]
            && strcmp(argv[3], "two words") == 0 && !argv[4] ? 33 : 1;

    // Lancé par le noyau, on reçoit aussi les orphelins des autres : le test se
    // fait donc chez un enfant, qui n'a que les siens
    if (getppid() == 0) {
        int pid = fork(), ended, status;
        if (pid) {
            while ((ended = waitpid(-1, &status, 0)) != pid)
                CHECK(ended > 0);
            return WEXITSTATUS(status);
        }
    }

    if (geteuid()) {
        fprintf(stderr, "usertest: only root can run me (try su)\n");
        return 1;
    }
    chdir("/");
    printf("User test (the errors shown below are deliberate)\n");
    for (int round = 0; round < 2; round++) {
        // Au 2e tour, tout ce que le noyau garde en réserve existe déjà
        static long before;
        if (round == 1)
            before = free_memory();
        test_processes();        step_done("fork, exec, wait");
        test_registers();        step_done("registers");
        test_many(compute, 12);  step_done("computing side by side");
        test_addresses();        step_done("bad addresses");
        test_faults();           step_done("faults");
        test_pipes();            step_done("pipes");
        test_signals();          step_done("signals");
        test_groups();           step_done("groups, stop and continue");
        test_handlers();         step_done("signal handlers, alarm");
        test_consoles();         step_done("consoles");
        test_images();           step_done("images in the console");
        test_capture();          step_done("screen capture");
        test_malloc();           step_done("malloc");
        test_mmap();             step_done("mmap, copy on write");
        test_rights();           step_done("users and rights");
        test_many(mmap_at_random, 6); step_done("many memory areas");
        test_many(fork_and_exec, 16); step_done("many programs");
        test_damaged_programs(); step_done("damaged programs");
        test_random_calls();     step_done("random system calls");
        CHECK(in_child(random_calls_as_other) == 0);
        step_done("the same, not as root");
        CHECK(WTERMSIG(in_child(take_all_memory)) == SIGKILL);
        step_done("no memory left");
        CHECK(in_child(fill_files) == 0);
        step_done("files fill the memory");
        CHECK(in_child(many_children) == 0);
        sleep_ms(2500);                     // les orphelins se terminent seuls
        step_done("too many processes");
        if (round == 1) {
            long lost = before - free_memory();
            printf("  memory not given back: %ld KB\n", lost);
            CHECK(lost < 200);
        }
    }
    printf("user test passed\n");
    return 0;
}
