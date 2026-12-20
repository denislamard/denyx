// kernel/drivers/usb/usb_keyboard.c : les claviers USB
//
// Un clavier PS/2 annonce chaque touche enfoncée ou relâchée. Un clavier USB
// envoie à la place l'état complet, un « rapport » de 8 octets :
//   octet 0       Ctrl, Maj, Alt... : un bit par touche
//   octet 1       rien
//   octets 2 à 7  les numéros des autres touches enfoncées, 6 au plus
// On compare avec le rapport précédent pour savoir ce qui a changé, et on donne
// les codes PS/2 correspondants : tout le reste du noyau sert aux deux.
#include "drivers/usb/usb_keyboard.h"
#include "arch/x86_64/timer.h"
#include "drivers/keyboard.h"

#define REPORT_SIZE     8
#define TOO_MANY_KEYS   1               // à la place des numéros : on ne sait plus
#define RELEASED        0x80

// Contrairement au PS/2, c'est à nous de répéter une touche restée enfoncée
#define REPEAT_DELAY_MS 400
#define REPEAT_MS       35

// Numéro USB (à partir de 4) vers code PS/2. 0xE0xx : deux codes, E0 puis xx.
#define FIRST_KEY 4
static const uint16_t codes[] = {
    0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17,   // A à I (américain)
    0x24, 0x25, 0x26, 0x32, 0x31, 0x18, 0x19, 0x10, 0x13,   // J à R
    0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C,         // S à Z
    0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B,     // 1 à 0
    0x1C, 0x01, 0x0E, 0x0F, 0x39,           // Entrée, Échap, Retour, Tab, espace
    0x0C, 0x0D, 0x1A, 0x1B, 0x2B, 0x2B, 0x27, 0x28, 0x29, 0x33, 0x34, 0x35,
    0x3A,                                                   // Verr. Maj
    0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43, 0x44, 0x57, 0x58,  // F1 à F12
    0xE037, 0x46, 0,                        // Impr. écran, Arrêt défil, Pause
    0xE052, 0xE047, 0xE049, 0xE053, 0xE04F, 0xE051,     // Inser, Début, Page...
    0xE04D, 0xE04B, 0xE050, 0xE048,         // droite, gauche, bas, haut
    0x45, 0xE035, 0x37, 0x4A, 0x4E, 0xE01C, // pavé : Verr. Num / * - + Entrée
    0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, 0x48, 0x49, 0x52, 0x53,
    0x56, 0xE05D,                           // < >, Menu
};
#define KEY_COUNT (int)(sizeof(codes) / sizeof(codes[0]))

// Les bits de l'octet 0
static const uint16_t modifiers[8] = {
    0x1D, 0x2A, 0x38, 0xE05B,               // Ctrl, Maj, Alt, Windows de gauche
    0xE01D, 0x36, 0xE038, 0xE05C,           // et de droite
};

static void send(uint16_t code, int pressed)
{
    uint8_t bytes[2];
    int n = 0;
    if (!code)
        return;
    if (code >> 8)
        bytes[n++] = (uint8_t)(code >> 8);
    bytes[n++] = (uint8_t)(code | (pressed ? 0 : RELEASED));
    keyboard_add_codes(bytes, n);
}

static void send_key(uint8_t key, int pressed)
{
    if (key >= FIRST_KEY && key < FIRST_KEY + KEY_COUNT)
        send(codes[key - FIRST_KEY], pressed);
}

static int contains(const uint8_t *report, uint8_t key)
{
    for (int i = 2; i < REPORT_SIZE; i++)
        if (report[i] == key)
            return 1;
    return 0;
}

static uint64_t after_ms(int ms)
{
    return timer_ticks() + (uint64_t)(ms * TIMER_HZ / 1000) + 1;
}

void usb_keyboard_receive(struct usb_keyboard *k, const uint8_t *report, int length)
{
    uint8_t new[REPORT_SIZE] = { 0 };
    for (int i = 0; i < length && i < REPORT_SIZE; i++)
        new[i] = report[i];
    if (length < 3 || new[2] == TOO_MANY_KEYS)
        return;

    // Les touches relâchées, puis Maj et les autres, puis les touches enfoncées
    for (int i = 2; i < REPORT_SIZE; i++)
        if (k->report[i] && !contains(new, k->report[i])) {
            send_key(k->report[i], 0);
            if (k->repeated == k->report[i])
                k->repeated = 0;
        }
    for (int i = 0; i < 8; i++)
        if ((k->report[0] ^ new[0]) >> i & 1)
            send(modifiers[i], new[0] >> i & 1);
    for (int i = 2; i < REPORT_SIZE; i++)
        if (new[i] && !contains(k->report, new[i])) {
            send_key(new[i], 1);
            k->repeated = new[i];
            k->repeat_tick = after_ms(REPEAT_DELAY_MS);
        }
    for (int i = 0; i < REPORT_SIZE; i++)
        k->report[i] = new[i];
}

void usb_keyboard_repeat(struct usb_keyboard *k)
{
    if (!k->repeated || timer_ticks() < k->repeat_tick)
        return;
    if (k->repeated != 0x39)                // Verr. Maj ne se répète pas
        send_key(k->repeated, 1);
    k->repeat_tick = after_ms(REPEAT_MS);
}

void usb_keyboard_release(struct usb_keyboard *k)
{
    static const uint8_t nothing[REPORT_SIZE];
    usb_keyboard_receive(k, nothing, REPORT_SIZE);
}
