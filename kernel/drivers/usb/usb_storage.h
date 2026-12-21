// kernel/drivers/usb/usb_storage.h : les clés et disques USB
#ifndef USB_STORAGE_H
#define USB_STORAGE_H

struct usb_device;
struct usb_storage;

// Reconnaît le disque et l'ajoute dans /dev. En cas d'échec, renvoie 0 et remplit
// d->problem.
int usb_storage_start(struct usb_device *d, int interface);
void usb_storage_stop(struct usb_device *d);        // il a été débranché
const char *usb_storage_name(const struct usb_storage *s);      // « usb0 »

#endif
