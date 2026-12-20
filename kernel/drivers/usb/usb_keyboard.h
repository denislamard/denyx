// kernel/drivers/usb/usb_keyboard.h : les claviers USB
#ifndef USB_KEYBOARD_H
#define USB_KEYBOARD_H

#include <stdint.h>

struct usb_keyboard {
    uint8_t report[8];              // le dernier rapport reçu
    uint8_t repeated;               // touche à répéter, 0 = aucune
    uint64_t repeat_tick;           // quand la répéter
};

// Comprend un rapport du clavier, et donne les touches à drivers/keyboard.c
void usb_keyboard_receive(struct usb_keyboard *k, const uint8_t *report, int length);

// Répète la touche restée enfoncée, si c'est le moment. À appeler souvent.
void usb_keyboard_repeat(struct usb_keyboard *k);

// Relâche toutes les touches, quand le clavier est débranché
void usb_keyboard_release(struct usb_keyboard *k);

#endif
