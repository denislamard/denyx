// kernel/drivers/usb/usb.h : les périphériques USB
//
// Trois étages :
//   xhci.c           le contrôleur : transporter des données vers un périphérique
//   usb.c            reconnaître les périphériques, sur les ports et les hubs
//   usb_storage.c    lire une clé ou un disque
//   usb_keyboard.c   comprendre ce que dit un clavier
#ifndef USB_H
#define USB_H

#include <stdint.h>

#include "drivers/usb/usb_keyboard.h"
#include "drivers/usb/usb_network.h"
#include "drivers/usb/usb_storage.h"

struct xhci;

// Les vitesses, avec les numéros du contrôleur
enum {
    SPEED_FULL = 1,                 // 12 Mbit/s : beaucoup de claviers
    SPEED_LOW = 2,                  // 1.5 Mbit/s : souris et claviers simples
    SPEED_HIGH = 3,                 // 480 Mbit/s : USB 2
    SPEED_SUPER = 4,                // 5 Gbit/s et plus : USB 3
};

// Un port, sur le contrôleur ou sur un hub
struct usb_port {
    struct usb_device *device;      // 0 = rien, ou pas reconnu
    const char *problem;            // pourquoi il n'est pas reconnu
    int code;                       // réponse du contrôleur à ce moment-là
    int changed;                    // à regarder de nouveau
};

// Une suite circulaire de demandes au contrôleur, voir xhci.c
struct ring {
    volatile struct trb *entries;
    int next;
    uint32_t cycle;
};

// Ce que ce noyau sait faire d'un périphérique
enum usb_kind { USB_OTHER, USB_HUB, USB_KEYBOARD, USB_STORAGE, USB_NETWORK };

// Un canal (endpoint) ouvert, en plus du canal de commande
enum { CHANNEL_BULK = 2, CHANNEL_INTERRUPT = 3 };
struct usb_channel {
    int endpoint, in;               // numéro, et sens : 1 = vers nous
    int type;                       // par blocs, ou à intervalles réguliers
    int packet_size, burst, interval;
    struct ring ring;
    uint64_t trb;                   // transfert par bloc en cours
    int code;                       // sa réponse, 0 = pas encore
    uint32_t missing;
    int listening;                  // ce transfert est une écoute, voir xhci_listen_bulk
    uint32_t trb_length;            // sa taille
};

struct usb_device {
    // Où il est
    struct xhci *controller;
    struct usb_device *hub;         // 0 = sur un port du contrôleur
    int port, root_port;            // root_port : le port du contrôleur
    int level;                      // nombre de hubs traversés
    uint32_t route;                 // ports suivis de hub en hub, 4 bits chacun
    int speed;
    // Un périphérique lent derrière un hub rapide : c'est le hub qui traduit
    int translator_slot, translator_port;

    // Ce qu'il est
    uint16_t vendor, product;
    int class;
    char name[40];
    const char *problem;
    int problem_code;

    // Ses canaux. Le premier d'un clavier ou d'un hub est « permanent » : le
    // clavier y envoie ses touches, un hub les ports qui ont changé.
    enum usb_kind kind;
    struct usb_channel channels[2];
    int channel_count;
    int channel_broken, channel_errors;

    // Si c'est un hub
    int port_count, think_time;
    struct usb_port *ports;         // numérotés à partir de 1

    struct usb_keyboard keyboard;
    struct usb_storage *storage;
    struct usb_network *network;

    // Pour xhci.c
    int slot;                       // son numéro chez le contrôleur
    uint64_t input, output;         // sa description, en mémoire physique
    struct ring control_ring;
    uint8_t *data;                  // ce que les transferts lisent et écrivent
    uint8_t *channel_data;
    uint64_t status_trb;            // fin du transfert en cours
    int transfer_code;              // sa réponse, 0 = pas encore
    uint32_t missing;               // octets demandés mais pas reçus
};

// Cherche les contrôleurs et leurs périphériques, et affiche le résultat.
// Ensuite, un thread par contrôleur surveille les branchements. Renvoie le
// nombre de contrôleurs qui marchent.
int usb_init(void);
void usb_print(void);               // ce qui est branché en ce moment
int usb_describe(char *text, int size);     // la même chose pour /proc/usb, voir lsusb
int usb_keyboard_count(void);

// Appelées par xhci.c quand des données arrivent par le canal permanent
void usb_receive(struct usb_device *d, int length);

// Fait exécuter une fonction par le thread de ce contrôleur, le seul à pouvoir
// s'en servir, et attend qu'elle soit finie
void usb_run(struct xhci *c, void (*function)(void *), void *argument);

#endif
