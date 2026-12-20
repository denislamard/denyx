// kernel/drivers/ps2.c : le contrôleur PS/2 (la puce « i8042 »)
//
// Le clavier d'un PC est relié à ce contrôleur depuis 1984. Beaucoup de
// portables l'imitent encore pour leur clavier intégré, mais pas tous.
//
// On lui parle par deux ports :
//   0x64  en lecture, son état ; en écriture, un ordre pour lui
//   0x60  les données : ce que dit le clavier, ou un ordre pour le clavier
//
// Chaque touche enfoncée ou relâchée déclenche l'interruption ISA 1. On lit
// alors le code reçu, et on le donne à keyboard.c.
#include "drivers/ps2.h"
#include "acpi/acpi.h"
#include "arch/x86_64/cpu.h"
#include "arch/x86_64/interrupts.h"
#include "arch/x86_64/ioapic.h"
#include "drivers/clock.h"
#include "drivers/keyboard.h"
#include "lib/kprintf.h"
#include "sched/scheduler.h"

#define PORT_DATA       0x60
#define PORT_STATUS     0x64
#define PORT_COMMAND    0x64

#define STATUS_OUTPUT   0x01            // un octet nous attend
#define STATUS_INPUT    0x02            // il n'a pas encore lu le nôtre
#define STATUS_MOUSE    0x20            // l'octet vient de la souris

#define READ_CONFIG     0x20
#define WRITE_CONFIG    0x60
#define DISABLE_MOUSE   0xA7
#define SELF_TEST       0xAA
#define SELF_TEST_OK    0x55
#define TEST_PORT       0xAB
#define DISABLE_PORT    0xAD
#define ENABLE_PORT     0xAE

#define CONFIG_IRQ      0x01            // une interruption par octet
#define CONFIG_MOUSE    0x02
#define CONFIG_OFF      0x10            // clavier coupé
#define CONFIG_TRANSLATE 0x40           // codes traduits dans le jeu n° 1

#define KEYBOARD_ENABLE 0xF4            // ordre au clavier : envoie les touches
#define KEYBOARD_ACK    0xFA            // sa réponse : d'accord
#define KEYBOARD_RESEND 0xFE            // sa réponse : répète

#define ISA_KEYBOARD    1
#define VECTOR_KEYBOARD (VECTOR_IRQ + ISA_KEYBOARD)
#define POLL_MS         10

static struct spinlock lock;            // un seul lecteur à la fois
static int reply;                       // dernière réponse du clavier, -1 = aucune
static int interrupts_seen;

// ── Parler au contrôleur ──
static int wait_status(uint8_t bit, uint8_t wanted, int ms)
{
    for (;; ms--) {
        if ((inb(PORT_STATUS) & bit) == wanted)
            return 1;
        if (ms <= 0)
            return 0;
        clock_wait_ms(1);
    }
}

static void command(uint8_t c)
{
    wait_status(STATUS_INPUT, 0, 100);
    outb(PORT_COMMAND, c);
}

static void send_data(uint8_t v)
{
    wait_status(STATUS_INPUT, 0, 100);
    outb(PORT_DATA, v);
}

static int read_data(int ms)            // -1 si rien ne vient
{
    return wait_status(STATUS_OUTPUT, STATUS_OUTPUT, ms) ? inb(PORT_DATA) : -1;
}

// ── Recevoir les touches ──

// Range tout ce que le contrôleur a pour nous
static void receive(void)
{
    uint64_t flags = spin_lock(&lock);
    uint8_t status;
    // Au plus 32 octets : un contrôleur en panne ne doit pas nous bloquer ici
    for (int i = 0; i < 32 && (status = inb(PORT_STATUS)) & STATUS_OUTPUT; i++) {
        uint8_t v = inb(PORT_DATA);
        if (status & STATUS_MOUSE)
            continue;
        if (v == KEYBOARD_ACK || v == KEYBOARD_RESEND)
            reply = v;
        else
            keyboard_add_codes(&v, 1);
    }
    spin_unlock(&lock, flags);
}

static void on_key(struct interrupt_frame *f)
{
    (void)f;
    __atomic_store_n(&interrupts_seen, 1, __ATOMIC_RELAXED);
    receive();
}

// En secours, si l'interruption n'arrive pas : regarder 100 fois par seconde
static void poll(void *argument)
{
    (void)argument;
    for (;;) {
        thread_sleep_ms(POLL_MS);
        receive();
    }
}

// ── Le démarrage ──

// Ce que le firmware annonce dans la table FADT. Seulement pour l'afficher :
// certains se trompent, donc on essaie dans tous les cas.
static const char *firmware_opinion(void)
{
    const uint8_t *t = acpi_find("FACP");
    const struct acpi_header *header = (const struct acpi_header *)t;
    if (!t || header->revision < 3 || header->length < 111)
        return "says nothing about it";
    return t[109] & 2 ? "declares one" : "declares none";       // IAPC_BOOT_ARCH
}

// Demande au clavier d'envoyer les touches. Sa réponse passe par le même chemin
// que les touches : elle permet de vérifier l'interruption.
static int enable_keyboard(void)
{
    for (int attempt = 0; attempt < 3; attempt++) {
        __atomic_store_n(&reply, -1, __ATOMIC_RELAXED);
        send_data(KEYBOARD_ENABLE);
        for (int ms = 0; ms < 300; ms += POLL_MS) {
            thread_sleep_ms(POLL_MS);
            if (ms >= 100 && !__atomic_load_n(&interrupts_seen, __ATOMIC_RELAXED))
                receive();              // l'interruption aurait déjà dû venir
            int r = __atomic_load_n(&reply, __ATOMIC_RELAXED);
            if (r == KEYBOARD_ACK)
                return 1;
            if (r == KEYBOARD_RESEND)
                break;
        }
    }
    return 0;
}

int ps2_init(void)
{
    kprintf("  PS/2 controller: the firmware %s\n", firmware_opinion());
    if (inb(PORT_STATUS) == 0xFF) {     // un port sans rien derrière donne 0xFF
        kprintf("  no PS/2 controller found (status port reads 0xff)\n");
        return 0;
    }

    // Couper le clavier et la souris, et jeter les touches déjà arrivées
    command(DISABLE_PORT);
    command(DISABLE_MOUSE);
    for (int i = 0; i < 64 && inb(PORT_STATUS) & STATUS_OUTPUT; i++)
        inb(PORT_DATA);

    command(READ_CONFIG);
    int config = read_data(200);
    command(SELF_TEST);
    int test = read_data(1000);
    if (config < 0 || test < 0) {
        kprintf("  the PS/2 controller does not answer (configuration %d, self-test %d)\n",
                config, test);
        return 0;
    }
    command(TEST_PORT);
    int port = read_data(200);
    kprintf("  self-test %s (0x%x), keyboard port %s (0x%x)\n",
            test == SELF_TEST_OK ? "passed" : "failed", (unsigned)test,
            port == 0 ? "ok" : "failed", (unsigned)port);

    // L'auto-test a pu effacer les réglages : on les écrit après
    config = (config | CONFIG_IRQ | CONFIG_TRANSLATE) & ~(CONFIG_MOUSE | CONFIG_OFF);
    command(WRITE_CONFIG);
    send_data((uint8_t)config);
    interrupts_set_handler(VECTOR_KEYBOARD, on_key);
    int routed = ioapic_route_isa(ISA_KEYBOARD, VECTOR_KEYBOARD);
    command(ENABLE_PORT);

    int answered = enable_keyboard();
    int interrupt = routed && __atomic_load_n(&interrupts_seen, __ATOMIC_RELAXED);
    if (!interrupt)
        thread_create("keyboard", poll, 0);
    kprintf("  keyboard: %s, %s\n", answered ? "ready" : "DOES NOT ANSWER",
            interrupt ? "interrupt received" : "no interrupt, checked 100 times per second");
    return 1;
}
