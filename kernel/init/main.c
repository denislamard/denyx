// kernel/init/main.c : l'entrée du noyau
//
// Appelé par le chargeur (boot/paging.c, jump_to_kernel) : le firmware est parti,
// les interruptions sont coupées, et bi décrit la machine.
#include "acpi/acpi.h"
#include "acpi/madt.h"
#include "arch/x86_64/cpu.h"
#include "arch/x86_64/interrupts.h"
#include "arch/x86_64/ioapic.h"
#include "arch/x86_64/lapic.h"
#include "arch/x86_64/smp.h"
#include "arch/x86_64/timer.h"
#include "block/block.h"
#include "bootinfo.h"
#include "console/console.h"
#include "drivers/clock.h"
#include "arch/x86_64/user_mode.h"
#include "drivers/fw_cfg.h"
#include "drivers/keymap.h"
#include "drivers/ps2.h"
#include "drivers/rtc.h"
#include "drivers/serial.h"
#include "drivers/net/igb.h"
#include "drivers/usb/usb.h"
#include "drivers/wifi/iwlwifi.h"
#include "drivers/wifi/mt7902.h"
#include "fs/devfs.h"
#include "fs/ext2.h"
#include "fs/procfs.h"
#include "fs/tmpfs.h"
#include "init/crash_test.h"
#include "init/file_test.h"
#include "init/memory_test.h"
#include "init/prompt.h"
#include "init/sched_test.h"
#include "init/smp_test.h"
#include "lib/kprintf.h"
#include "lib/random.h"
#include "lib/units.h"
#include "mm/pmm.h"
#include "mm/vmm.h"
#include "net/net.h"
#include "proc/process.h"
#include "sched/scheduler.h"
#include "version.h"

#define CHECK_MS 500
#define CHECK_OTHERS_MS 200
#define ROOT_WAIT_MS    15000   // attente de la clé au démarrage

// Notre copie : l'original est dans la mémoire basse, qu'on va quitter
static struct boot_info boot;

// Pour vérifier que le chargeur a bien copié .data et mis .bss à zéro.
// volatile : le compilateur doit vraiment lire la mémoire.
static volatile uint32_t in_data = 0x05F1;
static volatile uint32_t in_bss[2048];

static void check_loading(const struct boot_info *bi)
{
    if (bi->magic != BOOTINFO_MAGIC)
        panic("invalid boot_info (loader and kernel versions differ?)");
    if (in_data != 0x05F1)
        panic(".data was not loaded correctly");
    for (unsigned i = 0; i < sizeof(in_bss) / sizeof(in_bss[0]); i++)
        if (in_bss[i])
            panic(".bss is not zeroed");
}

// Un cadre de 52 caractères de large. %-48s complète le texte avec des espaces
// jusqu'à 48 caractères, pour que l'étoile de droite soit toujours alignée.
static void print_banner(const char *t)
{
    kprintf("****************************************************\n");
    kprintf("* %-48s *\n", t);
    kprintf("****************************************************\n");
}

static void print_title(const char *t)
{
    console_set_color(BLUE);
    kprintf("\n%s\n", t);
    console_set_color(WHITE);
}

static void print_memory(const struct boot_info *bi)
{
    static const char *names[] = {
        [MEM_FREE] = "free", [MEM_LOADER] = "kernel",
        [MEM_ACPI] = "ACPI tables", [MEM_RESERVED] = "reserved",
    };
    const struct memory_region *z = phys_to_virt(bi->regions);
    uint64_t pages[MEM_RESERVED + 1] = { 0 }, count[MEM_RESERVED + 1] = { 0 };

    for (uint64_t i = 0; i < bi->region_count; i++) {
        uint64_t t = z[i].type;
        if (t < MEM_FREE || t > MEM_RESERVED)
            panic("memory region %lu: unknown type %lu", i, t);
        pages[t] += z[i].pages;
        count[t]++;
    }
    print_title("Memory");
    for (int t = MEM_FREE; t <= MEM_RESERVED; t++) {
        kprintf("  %-18s ", names[t]);
        print_size_column(pages[t] * PAGE_SIZE);
        kprintf(" in %3lu regions\n", count[t]);
    }
}

static void print_boot_info(const struct boot_info *bi)
{
    print_title("Screen");
    if (bi->format == PIXEL_NONE)
        kprintf("  none\n");
    else {
        uint32_t c, l, e;
        console_size(&c, &l, &e);
        kprintf("  %u x %u pixels %s, %u bytes per line, at %p\n", bi->width, bi->height,
                bi->format == PIXEL_BGRX ? "BGRX" : "RGBX", bi->pitch, (void *)bi->screen);
        kprintf("  console: %u x %u characters, font scale x%u\n", c, l, e);
    }

    print_memory(bi);

    print_title("Kernel");
    kprintf("  ");
    print_size(bi->kernel_pages * PAGE_SIZE);
    kprintf(" at physical address %p\n", (void *)bi->kernel_phys);
}

// Exceptions mises à part, rien n'interrompt le noyau avant la fin de cette
// fonction. Renvoie 0 si le timer ne bat pas au bon rythme.
static int start_interrupts(const struct boot_info *bi)
{
    if (!acpi_init(bi->rsdp))
        panic("no valid ACPI tables");
    if (!madt_init())
        panic("ACPI does not describe the APIC");
    lapic_init();
    ioapic_init();

    print_title("Interrupts");
    kprintf("  local APIC in %s mode, %d I/O APIC\n",
            lapic_is_x2apic() ? "x2APIC" : "xAPIC", madt.ioapic_count);
    if (!clock_init()) {
        kprintf("  no reference clock: cannot set the timer\n");
        return 0;
    }
    timer_init();
    interrupts_enable();

    // Le timer et l'horloge doivent être d'accord, à 10 % près
    uint64_t start = timer_ticks(), expected = CHECK_MS * TIMER_HZ / 1000;
    clock_wait_ms(CHECK_MS);
    uint64_t ticks = timer_ticks() - start;
    kprintf("  %lu ticks in %d ms (expected %lu)\n", ticks, CHECK_MS, expected);
    return ticks >= expected * 9 / 10 && ticks <= expected * 11 / 10;
}

// Réveille les processeurs que la MADT décrit. Jusqu'ici un seul travaille :
// celui qui exécute ce code, appelé BSP (bootstrap processor). Renvoie 0 si l'un
// d'eux ne répond pas, ou si son timer ne bat pas.
static int start_processors(void)
{
    print_title("Processors");
    int ok = smp_start_others() == 0;
    kprintf("  %d found, %d running\n", madt.cpu_count, cpu_online_count);
    if (madt.cpu_spare_count)
        kprintf("  %d empty slots for hot-plug\n", madt.cpu_spare_count);

    kprintf("  APIC IDs:");
    for (int i = 0; i < cpu_online_count; i++) {
        if (i && i % 16 == 0)
            kprintf("\n           ");
        kprintf(" %u%s", cpus[i]->apic_id, i == 0 ? " (BSP)" : "");
    }

    // Chaque timer doit battre. On est moins exigeant que pour le premier : sous
    // QEMU, plusieurs processeurs se partagent parfois un seul vrai processeur.
    uint64_t start[MAX_CPUS], expected = CHECK_OTHERS_MS * TIMER_HZ / 1000;
    for (int i = 0; i < cpu_online_count; i++)
        start[i] = __atomic_load_n(&cpus[i]->ticks, __ATOMIC_RELAXED);
    clock_wait_ms(CHECK_OTHERS_MS);
    kprintf("\n  ticks in %d ms:", CHECK_OTHERS_MS);
    for (int i = 0; i < cpu_online_count; i++) {
        uint64_t ticks = __atomic_load_n(&cpus[i]->ticks, __ATOMIC_RELAXED) - start[i];
        if (i && i % 16 == 0)
            kprintf("\n                  ");
        kprintf(" %lu", ticks);
        if (ticks < expected / 2)
            ok = 0;
    }
    kprintf(" (expected %lu)\n", expected);
    return ok;
}

static int start_scheduler(void)
{
    print_title("Scheduler");
    kprintf("  round-robin, %d ms for each thread\n", SLICE_TICKS * 1000 / TIMER_HZ);
    return sched_check();
}

// Renvoie le nombre de contrôleurs USB qui marchent
static int start_usb(void)
{
    print_title("USB");
    int controllers = usb_init();
    print_title("Disks");
    block_print();
    return controllers;
}

// Cherche un clavier, en USB et en PS/2. Son absence n'empêche pas le noyau de
// marcher. Renvoie 1 si on peut en attendre des touches, 2 s'il faut d'abord
// en brancher un.
static int start_keyboard(int controllers)
{
    print_title("Keyboard");
    int ps2 = ps2_init(), usb = usb_keyboard_count();
    kprintf("  USB keyboards: %d\n  layout: %s\n", usb, KEYMAP_NAME);
    return ps2 || usb ? 1 : controllers ? 2 : 0;
}

// La racine de la partition système, celle qui contient /bin, /etc et le reste. La
// clé met parfois plusieurs secondes à répondre : on l'attend. Renvoie 0 si elle
// manque ou si elle est illisible.
static struct node *find_system(int controllers)
{
    struct block_device *b = block_find_label(ROOT_LABEL);
    if (!b && controllers)
        kprintf("  waiting for the partition " ROOT_LABEL "...\n");
    for (int ms = 0; !b && controllers && ms < ROOT_WAIT_MS; ms += 100) {
        thread_sleep_ms(100);
        b = block_find_label(ROOT_LABEL);
    }
    if (!b) {
        kprintf("  not found\n");
        return 0;
    }
    struct node *root;
    int error = ext2_open(b, &root);
    if (error)
        kprintf("  %s: %s\n", b->name, error_text(error));
    else
        kprintf("  %s is the system partition\n", b->name);
    node_put(&b->node);
    return error ? 0 : root;
}

// Installe « / », et dessus ce qui n'est pas sur le disque. Sans partition système,
// « / » est vide, en mémoire : de quoi utiliser la console du noyau. Renvoie 0 dans
// ce cas.
static int start_files(int controllers)
{
    print_title("Files");
    rtc_init();                         // pour dater les fichiers
    random_init();
    struct node *system = find_system(controllers), *root = system ? system : tmpfs_new(0755);
    if (!root || vfs_mount("/", root, system ? "ext2" : "tmpfs"))
        panic("cannot create the root directory");

    const struct {
        const char *path, *name;
        struct node *root;
    } others[] = {
        { "/dev", "devfs", devfs_init() }, { "/proc", "procfs", procfs_init() },
        { "/tmp", "tmpfs", tmpfs_new(01777) }, { "/run", "tmpfs", tmpfs_new(0755) },
    };
    kprintf("  %s on /", system ? "ext2" : "tmpfs");
    for (unsigned i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        int error = others[i].root ? vfs_mount(others[i].path, others[i].root, others[i].name)
                                   : ERROR_NO_MEMORY;
        kprintf(", %s on %s%s%s", others[i].name, others[i].path, error ? ": " : "",
                error ? error_text(error) : "");
    }
    kprintf("\n");
    return system != 0;
}

// Les cartes réseau. DHCP répond en quelques millisecondes sur un réseau local : on
// l'attend un peu, pour afficher l'adresse obtenue.
static void start_network(void)
{
    print_title("Network");
    net_init();
    igb_init();
    iwlwifi_init();             // pas encore une carte réseau : son microcode démarre
    mt7902_init();              // de même pour la carte MediaTek du portable
    net_wait_addresses(2000);
    net_print();
}

// init, ou le programme que QEMU demande (make test-user). On en revient quand il
// se termine.
static void start_programs(int keyboard)
{
    char path[64] = "/bin/init";
    console_set_color(WHITE);
    if (!fw_cfg_read("opt/denyx/program", path, sizeof(path)) && !keyboard)
        return;
    const char *const arguments[] = { path, 0 };
    int status = process_run(path, arguments);
    if (status < 0)
        kprintf("%s: %s\n", path, error_text(status));
}

// La suite du démarrage, sur la pile définitive du noyau
static void kernel_main(void)
{
    console_set_screen(phys_to_virt(boot.screen));
    vmm_drop_identity();        // dès maintenant, un pointeur nul fait une faute

    print_title("Memory manager");
    kprintf("  ");
    print_size(pmm_free_pages() * PAGE_SIZE);
    kprintf(" available\n  kernel stack: ");
    print_size(KERNEL_STACK_SIZE);
    kprintf(", with a guard page below\n");
    memory_test();
    user_mode_init_cpu();
    sched_init();               // ce code devient le thread « main »
    process_init();
    console_init_others();
    // Sans timer, rien ne permet de mesurer les délais du réveil
    const char *problem = !start_interrupts(&boot) ? "TIMER NOT WORKING"
                        : !start_processors() ? "SOME PROCESSORS NOT WORKING"
                        : !start_scheduler() ? "SCHEDULER NOT WORKING" : 0;
    smp_test();
    sched_test();
    crash_test();
    // Deux protections du processeur contre les erreurs du noyau (user_mode.h)
    print_title("Programs");
    kprintf("  ring 3: ready, SMEP %s, SMAP %s\n", user_mode_smep ? "on" : "not available",
            user_mode_smap ? "on" : "not available");
    int controllers = problem ? 0 : start_usb();
    int keyboard = problem ? 0 : start_keyboard(controllers);
    int system = problem ? 0 : start_files(controllers);
    if (system)
        file_test();
    if (!problem)
        start_network();

    // Le texte change aussi, pas seulement la couleur : le journal série n'a pas
    // de couleurs, et « make test » y cherche KERNEL STARTED
    console_set_color(problem ? RED : GREEN);
    kprintf("\n");
    print_banner(problem ? problem : "KERNEL STARTED, denyx " DENYX_VERSION);

    if (keyboard == 2)
        kprintf("No keyboard found: plug in a USB keyboard.\n");
    if (system)
        start_programs(keyboard);
    else if (!problem)
        kprintf("No system partition (" ROOT_LABEL ", in ext2): no programs. Plug in the key\n"
                "written by make usb, then restart this PC.\n");
    if (keyboard)
        prompt();

    // Aucun clavier possible : montrer que le temps passe. Entre deux regards,
    // ce thread dort et laisse le processeur aux autres.
    console_set_color(GRAY);
    uint64_t shown = 0;
    for (;;) {
        thread_sleep_ms(100);
        uint64_t seconds = timer_ticks() / TIMER_HZ;
        if (seconds != shown) {
            shown = seconds;
            kprintf("\ruptime: %lu s", seconds);
        }
    }
}

__attribute__((noreturn)) void kmain(const struct boot_info *bi)
{
    serial_init();
    // Si boot_info est faux, ses adresses d'écran le sont aussi : on ne s'en
    // sert qu'après avoir vérifié sa marque (le message de panic part sur le série)
    if (bi->magic == BOOTINFO_MAGIC)
        console_init(bi);
    smp_init_boot_cpu();
    interrupts_init();          // dès maintenant, une faute affiche un rapport
    check_loading(bi);
    boot = *bi;

    console_set_color(GREEN);
    print_banner("ENTERING THE KERNEL");
    kprintf("denyx " DENYX_VERSION "\n");

    print_boot_info(&boot);

    // La mémoire : nos tables de pages, puis une pile avec une page de garde
    pmm_init(&boot);
    vmm_init(&boot);
    switch_stack(vmm_new_stack(), kernel_main);
}
