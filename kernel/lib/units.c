// kernel/lib/units.c : afficher une grandeur avec l'unité qui convient
#include "lib/units.h"
#include "lib/kprintf.h"

// `base` est le rapport entre une unité et la suivante, `last` le numéro de la
// plus grande unité.
static void print_scaled(uint64_t value, uint64_t base, const char *const units[], int last,
                         int column)
{
    int u = 0;
    uint64_t unit = 1;              // combien vaut l'unité choisie

    // Le noyau n'utilise pas de nombres à virgule : on compte en centièmes.
    // Ajouter la moitié de l'unité avant de diviser arrondit au plus proche.
    // On change d'unité dès que l'arrondi atteindrait la suivante.
    uint64_t hundredths = value * 100;
    while (hundredths >= base * 100 && u < last) {
        unit *= base;
        u++;
        hundredths = (value * 100 + unit / 2) / unit;
    }

    uint64_t whole = hundredths / 100, decimals = hundredths % 100;
    if (column)
        kprintf("%4lu.%02lu %s", whole, decimals, units[u]);
    else if (decimals == 0)
        kprintf("%lu %s", whole, units[u]);
    else if (decimals % 10 == 0)    // 3.5 plutôt que 3.50
        kprintf("%lu.%lu %s", whole, decimals / 10, units[u]);
    else
        kprintf("%lu.%02lu %s", whole, decimals, units[u]);
}

void print_frequency(uint64_t hertz)
{
    static const char *const units[] = { "Hz", "kHz", "MHz", "GHz" };
    print_scaled(hertz, 1000, units, 3, 0);
}

static const char *const size_units[] = { "B", "KB", "MB", "GB", "TB" };

void print_size(uint64_t bytes)
{
    print_scaled(bytes, 1024, size_units, 4, 0);
}

void print_size_column(uint64_t bytes)
{
    print_scaled(bytes, 1024, size_units, 4, 1);
}
