// kernel/drivers/usb/xhci.h : le contrôleur USB 3
#ifndef XHCI_H
#define XHCI_H

#include "drivers/pci.h"
#include "drivers/usb/usb.h"
#include "sched/scheduler.h"

// Un travail confié au thread du contrôleur, voir usb_run
struct usb_work {
    void (*function)(void *);
    void *argument;
    int done;
    struct thread_queue waiting;
    struct usb_work *next;
};

// Un contrôleur. Seul le thread `owner` s'en sert. L'interruption et usb_run ne
// touchent que ce que `lock` protège.
struct xhci {
    struct pci_device pci;
    const char *problem;            // pourquoi il ne marche pas, 0 = il marche
    uint32_t problem_value;         // son état à ce moment-là
    int version;                    // 0x0110 = 1.10

    volatile uint8_t *capabilities, *operational, *runtime;
    volatile uint32_t *doorbells;
    int context_size;               // 32 ou 64 octets

    uint64_t *contexts;             // adresse de la description de chaque slot
    struct ring commands;
    volatile struct trb *events;
    int event_next;
    uint32_t event_cycle;
    uint64_t command_trb;           // commande en cours
    int command_code, command_slot; // sa réponse

    int port_count;
    struct usb_port *ports;         // numérotés à partir de 1
    uint8_t *port_version;          // 2 ou 3 : un port USB 3 est deux ports
    uint8_t *port_slot_type;
    struct usb_device *devices[256];    // par numéro de slot

    struct thread *owner;
    struct spinlock lock;           // protège tout ce qui suit
    struct thread_queue waiting;
    int signal, interrupts_seen;
    struct usb_work *works;         // du premier arrivé au dernier
};

// Codes de réponse
enum {
    CODE_TIMEOUT = 0,               // pas de réponse (invention de ce pilote)
    CODE_SUCCESS = 1,
    CODE_TRANSACTION_ERROR = 4,
    CODE_STALL = 6,                 // le périphérique refuse
    CODE_SHORT_PACKET = 13,         // moins d'octets que demandé : normal
};

// Démarre le contrôleur décrit par c->pci. Renvoie 0 et remplit c->problem s'il
// ne marche pas.
int xhci_start(struct xhci *c, int vector, interrupt_handler handler);
void xhci_interrupt(struct xhci *c);            // à appeler par `handler`
// Attend un événement, au plus `ms` millisecondes, puis les traite tous
void xhci_wait(struct xhci *c, uint32_t ms);

// Les ports du contrôleur
int xhci_port_connected(struct xhci *c, int port);
int xhci_port_enabled(struct xhci *c, int port);
int xhci_port_take_change(struct xhci *c, int port);    // branché ou débranché ?
int xhci_port_reset(struct xhci *c, int port);          // renvoie la vitesse, 0 = échec

// Présente un périphérique au contrôleur, qui lui donne une adresse. Renvoie le
// code de réponse. xhci_forget_device rend sa mémoire dans tous les cas.
int xhci_add_device(struct usb_device *d);
void xhci_forget_device(struct usb_device *d);
// Taille des paquets de commande, connue seulement après une première lecture
int xhci_set_packet_size(struct usb_device *d, int size);
// Ouvre les canaux de d->channels, et déclare les hubs
int xhci_configure(struct usb_device *d);
void xhci_listen(struct usb_device *d);         // demande les prochaines données
int xhci_restart_channel(struct usb_device *d); // après une erreur

// Une demande au périphérique. Les données sont dans d->data. Renvoie le nombre
// d'octets, ou -1 ; d->transfer_code dit alors pourquoi.
#define USB_DATA_SIZE 2048
int usb_request(struct usb_device *d, uint8_t type, uint8_t request,
                uint16_t value, uint16_t index, uint16_t length);


// Un transfert par bloc vers ou depuis cette adresse physique, qui ne doit pas
// passer une limite de 64 Ko. Même résultat que usb_request.
int usb_bulk(struct usb_device *d, int channel, uint64_t address, uint32_t length);
// Écoute un canal par blocs, sans attendre : quand des données arrivent dans ce
// tampon, xhci.c appelle usb_network_receive. Même limite de 64 Ko.
void xhci_listen_bulk(struct usb_device *d, int channel, uint64_t address, uint32_t length);
// Débloque un canal que le périphérique a bloqué (CODE_STALL)
int usb_clear_halt(struct usb_device *d, int channel);

#endif
