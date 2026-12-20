// kernel/drivers/usb/usb.h : les périphériques USB
//
// Trois étages :
//   xhci.c           le contrôleur : transporter des données vers un périphérique
//   usb.c            reconnaître les périphériques, sur les ports et les hubs
//   usb_keyboard.c   comprendre ce que dit un clavier
#ifndef USB_H
#define USB_H

#include <stdint.h>

#include "drivers/usb/usb_keyboard.h"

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

    // Son canal permanent : le clavier y envoie ses touches, un hub les ports
    // qui ont changé. 0 = pas de canal.
    int endpoint, packet_size, burst, interval;
    int channel_broken, channel_errors;

    // Si c'est un hub
    int port_count, think_time;
    struct usb_port *ports;         // numérotés à partir de 1

    int is_keyboard;
    struct usb_keyboard keyboard;

    // Pour xhci.c
    int slot;                       // son numéro chez le contrôleur
    uint64_t input, output;         // sa description, en mémoire physique
    struct ring control_ring, channel_ring;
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
int usb_keyboard_count(void);

// Appelées par xhci.c quand des données arrivent par le canal permanent
void usb_receive(struct usb_device *d, int length);

#endif
