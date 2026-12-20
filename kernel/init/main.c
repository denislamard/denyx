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
#include "bootinfo.h"
#include "console/console.h"
#include "drivers/clock.h"
#include "drivers/keymap.h"
#include "drivers/ps2.h"
#include "drivers/serial.h"
#include "drivers/usb/usb.h"
#include "init/crash_test.h"
#include "init/memory_test.h"
#include "init/prompt.h"
#include "init/sched_test.h"
#include "init/smp_test.h"
#include "lib/kprintf.h"
#include "lib/units.h"
#include "mm/pmm.h"
#include "mm/vmm.h"
#include "sched/scheduler.h"

#define CHECK_MS 500
#define CHECK_OTHERS_MS 200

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
        [MEM_FREE] = "free", [MEM_LOADER] = "kernel and loader",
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

// Cherche un clavier, en USB et en PS/2. Son absence n'empêche pas le noyau de
// marcher. Renvoie 1 si on peut en attendre des touches, 2 s'il faut d'abord
// en brancher un.
static int start_keyboard(void)
{
    print_title("USB");
    int controllers = usb_init();
    print_title("Keyboard");
    int ps2 = ps2_init(), usb = usb_keyboard_count();
    kprintf("  USB keyboards: %d\n  layout: %s\n", usb, KEYMAP_NAME);
    return ps2 || usb ? 1 : controllers ? 2 : 0;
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
    sched_init();               // ce code devient le thread « main »
    // Sans timer, rien ne permet de mesurer les délais du réveil
    const char *problem = !start_interrupts(&boot) ? "TIMER NOT WORKING"
                        : !start_processors() ? "SOME PROCESSORS NOT WORKING"
                        : !start_scheduler() ? "SCHEDULER NOT WORKING" : 0;
    smp_test();
    sched_test();
    crash_test();
    int keyboard = !problem && start_keyboard();

    // Le texte change aussi, pas seulement la couleur : le journal série n'a pas
    // de couleurs, et « make test » y cherche KERNEL STARTED
    console_set_color(problem ? RED : GREEN);
    kprintf("\n");
    print_banner(problem ? problem : "KERNEL STARTED");

    if (keyboard == 2)
        kprintf("No keyboard found: plug in a USB keyboard.\n");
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

    print_boot_info(&boot);

    // La mémoire : nos tables de pages, puis une pile avec une page de garde
    pmm_init(&boot);
    vmm_init(&boot);
    switch_stack(vmm_new_stack(), kernel_main);
}
