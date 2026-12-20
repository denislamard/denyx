// kernel/init/prompt.c : une petite invite, en attendant le vrai shell
//
// Elle fait partie du noyau, et sert surtout à essayer le clavier. Elle sera
// remplacée par un programme, sh, quand le noyau saura en lancer.
#include "init/prompt.h"
#include "arch/x86_64/timer.h"
#include "console/console.h"
#include "console/line.h"
#include "drivers/usb/usb.h"
#include "lib/kprintf.h"
#include "lib/units.h"
#include "mm/pmm.h"

static void help(const char *text);

static void echo(const char *text)
{
    kprintf("%s\n", text);
}

static void memory(const char *text)
{
    (void)text;
    print_size(pmm_free_pages() * PAGE_SIZE);
    kprintf(" available\n");
}

static void uptime(const char *text)
{
    (void)text;
    kprintf("%lu s\n", timer_ticks() / TIMER_HZ);
}

static void usb(const char *text)
{
    (void)text;
    usb_print();
}

// Pour ajouter une commande : écrire sa fonction et l'inscrire ici
static const struct {
    const char *name, *description;
    void (*run)(const char *text);      // reçoit ce qui suit le nom
} commands[] = {
    { "help",   "shows this list",            help },
    { "echo",   "repeats the text after it",  echo },
    { "memory", "shows the available memory", memory },
    { "uptime", "time since the start",       uptime },
    { "usb",    "lists the USB devices",      usb },
};
#define COMMAND_COUNT (int)(sizeof(commands) / sizeof(commands[0]))

static void help(const char *text)
{
    (void)text;
    for (int i = 0; i < COMMAND_COUNT; i++)
        kprintf("  %-8s %s\n", commands[i].name, commands[i].description);
}

// Si la ligne commence par ce nom, renvoie ce qui le suit, sinon 0
static const char *match(const char *line, const char *name)
{
    while (*name)
        if (*line++ != *name++)
            return 0;
    if (*line == 0)
        return line;
    return *line == ' ' ? line + 1 : 0;
}

static void run(const char *line)
{
    while (*line == ' ')
        line++;
    if (!*line)
        return;
    for (int i = 0; i < COMMAND_COUNT; i++) {
        const char *text = match(line, commands[i].name);
        if (text) {
            commands[i].run(text);
            return;
        }
    }
    kprintf("unknown command: %s (try help)\n", line);
}

void prompt(void)
{
    char line[256];
    console_set_color(WHITE);
    kprintf("Type help for the list of commands.\n");
    for (;;) {
        kprintf("os-fi> ");
        if (read_line(line, sizeof(line)))
            run(line);
    }
}
