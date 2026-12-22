// kernel/drivers/pci.h : le bus PCI, où sont branchés les contrôleurs du PC
#ifndef PCI_H
#define PCI_H

#include <stdint.h>

#include "arch/x86_64/interrupts.h"

// Un périphérique PCI est désigné par trois numéros : bus, emplacement, fonction
struct pci_device {
    uint8_t bus, slot, function;
    uint16_t vendor, device;
    uint32_t class;                 // classe, sous-classe, interface : 0x0C0330
};

// Appelle `found` pour chaque périphérique présent
void pci_scan(void (*found)(const struct pci_device *d));

// Le sort de sa mise en veille, et l'autorise à lire et écrire la mémoire
void pci_enable(const struct pci_device *d);

// Adresse physique des registres n° `n` du périphérique (son « BAR »), 0 = aucune
uint64_t pci_registers(const struct pci_device *d, int n);

// Choisit l'interruption que le périphérique enverra. Renvoie 0 s'il ne sait
// pas en envoyer directement aux processeurs (MSI ou MSI-X).
int pci_set_interrupt(const struct pci_device *d, int vector, interrupt_handler handler);

// La même chose, mais seulement par MSI-X, pour un périphérique qui se comporte
// autrement selon le mécanisme choisi (la carte Wi-Fi). Renvoie 0 s'il n'a pas MSI-X.
int pci_set_interrupt_msix(const struct pci_device *d, int vector, interrupt_handler handler);

// Les 32 bits de sa configuration à la position `reg` (un multiple de 4)
uint32_t pci_config_read(const struct pci_device *d, int reg);

#endif
