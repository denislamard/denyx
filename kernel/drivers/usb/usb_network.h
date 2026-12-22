// kernel/drivers/usb/usb_network.h : les cartes réseau USB, dont le partage de
// connexion d'un téléphone
#ifndef USB_NETWORK_H
#define USB_NETWORK_H

#include <stdint.h>

struct usb_device;
struct usb_network;

// Cette configuration est-elle celle d'une carte réseau (RNDIS, CDC-ECM ou CDC-NCM) ?
// Renvoie 0 si non. Sinon, un nombre d'autant plus grand que c'est celle à préférer,
// pour un périphérique qui a plusieurs configurations.
int usb_network_rank(const uint8_t *config, int length);
// Reconnaît dans la configuration une interface réseau. Si oui, prépare les canaux de d
// et renvoie 1.
int usb_network_match(struct usb_device *d, const uint8_t *config, int length);
// Après SET_CONFIGURATION et l'ouverture des canaux : l'ajoute au réseau (usb0...).
// En cas d'échec, remplit d->problem.
void usb_network_start(struct usb_device *d);
void usb_network_stop(struct usb_device *d);            // il a été débranché
// Appelée par xhci.c quand le canal d'arrivée a reçu `length` octets (-1 : erreur)
void usb_network_receive(struct usb_device *d, int length);
void usb_network_restart(struct usb_device *d);         // après une erreur du canal
const char *usb_network_name(const struct usb_device *d);   // « rndis »...

#endif
