// kernel/drivers/keymap.c : le clavier français (AZERTY)
//
// Le clavier n'envoie pas des lettres, mais des numéros de touches. Le bit 7
// dit si la touche est relâchée. Les touches ajoutées après 1984 envoient
// d'abord 0xE0. C'est à nous de suivre l'état de Maj, Ctrl et AltGr.
#include "drivers/keymap.h"
#include "syscall.h"

#define RELEASED    0x80
#define EXTENDED    0xE0                // le code suivant est une touche ajoutée
#define PAUSE       0xE1                // deux codes suivent, à ignorer

enum {
    KEY_ESCAPE = 0x01, KEY_BACKSPACE = 0x0E, KEY_TAB = 0x0F, KEY_ENTER = 0x1C, KEY_CTRL = 0x1D,
    KEY_LEFT_SHIFT = 0x2A, KEY_RIGHT_SHIFT = 0x36, KEY_ALT = 0x38,
    KEY_SPACE = 0x39, KEY_CAPS_LOCK = 0x3A, KEY_PAD_SLASH = 0x35,
    KEY_F1 = 0x3B, KEY_F6 = 0x40,
};

// Des touches dont les numéros se suivent, avec leurs caractères : seules, avec
// Maj, avec AltGr. Une espace = rien.
static const struct {
    uint8_t first, count;
    const uint16_t *plain, *shift, *altgr;
} rows[] = {
    { 0x02, 12, u"&é\"'(-è_çà)=", u"1234567890°+", u" ~#{[|`\\^@]}" },
    { 0x10, 12, u"azertyuiop^$",  u"AZERTYUIOP¨£", u"  €        ¤" },
    { 0x1E, 12, u"qsdfghjklmù²",  u"QSDFGHJKLM% ", u"            " },
    { 0x2B, 11, u"*wxcvbn,;:!",   u"µWXCVBN?./§",  u"           " },
    { 0x37,  1, u"*",             u"*",            u" " },          // pavé
    { 0x47, 13, u"789-456+1230.", u"789-456+1230.", u"             " },
    { 0x56,  1, u"<",             u">",            u" " },
};

// Les touches sans caractère, qui suivent toutes 0xE0
static const struct {
    uint8_t key;
    uint32_t code;
} others[] = {
    { 0x48, KEY_UP }, { 0x50, KEY_DOWN }, { 0x4B, KEY_LEFT }, { 0x4D, KEY_RIGHT },
    { 0x47, KEY_HOME }, { 0x4F, KEY_END }, { 0x53, KEY_DELETE },
    { 0x49, KEY_PAGE_UP }, { 0x51, KEY_PAGE_DOWN },
};

#define DEAD_KEY 0x1A                   // ^ et ¨ attendent la lettre suivante

static int left_shift, right_shift, ctrl, alt, altgr, caps_lock;
static int extended, to_skip;
static uint32_t accent;                 // accent en attente, 0 = aucun

static uint32_t to_upper(uint32_t c)
{
    // De à jusqu'à þ, les majuscules accentuées sont aussi 32 places avant
    if ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7))
        return c - 32;
    return c;
}

static uint32_t add_accent(uint32_t mark, uint32_t letter)
{
    static const uint16_t letters[] = u"aeiouAEIOUy";
    static const uint16_t circumflex[] = u"âêîôûÂÊÎÔÛ ", diaeresis[] = u"äëïöüÄËÏÖÜÿ";
    for (int i = 0; letters[i]; i++)
        if (letters[i] == letter) {
            uint32_t c = (mark == '^' ? circumflex : diaeresis)[i];
            return c == ' ' ? 0 : c;
        }
    return letter == ' ' ? mark : 0;    // accent puis espace : l'accent seul
}

static uint32_t find_character(uint8_t key)
{
    for (unsigned i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        if (key < rows[i].first || key >= rows[i].first + rows[i].count)
            continue;
        int n = key - rows[i].first, shift = left_shift || right_shift;
        uint32_t c = altgr ? rows[i].altgr[n] : shift ? rows[i].shift[n] : rows[i].plain[n];
        // Verr. Maj donne aussi É, È, Ç, À et Ù, impossibles à taper autrement.
        // Avec Maj en plus, une lettre redevient minuscule.
        if (caps_lock && !altgr)
            c = shift && c >= 'A' && c <= 'Z' ? c + 32 : to_upper(c);
        return c == ' ' ? 0 : c;
    }
    return 0;
}

int keymap_decode(uint8_t code, uint32_t out[2])
{
    if (to_skip > 0) {
        to_skip--;
        return 0;
    }
    if (code == PAUSE) {
        to_skip = 2;
        return 0;
    }
    if (code == EXTENDED) {
        extended = 1;
        return 0;
    }
    int added = extended, pressed = !(code & RELEASED);
    uint8_t key = code & ~RELEASED;
    extended = 0;

    // Les touches qui changent le sens des autres
    switch (key) {
    case KEY_LEFT_SHIFT:
        if (!added)                     // E0 2A accompagne les flèches : à ignorer
            left_shift = pressed;
        return 0;
    case KEY_RIGHT_SHIFT:
        if (!added)
            right_shift = pressed;
        return 0;
    case KEY_CTRL:
        ctrl = pressed;
        return 0;
    case KEY_ALT:
        if (added)                      // Alt de droite = AltGr
            altgr = pressed;
        else
            alt = pressed;
        return 0;
    case KEY_CAPS_LOCK:
        caps_lock ^= pressed;
        return 0;
    }
    if (!pressed)
        return 0;

    if (alt && !added && key >= KEY_F1 && key <= KEY_F6) {
        out[0] = KEY_CONSOLE + key - KEY_F1;
        return 1;
    }
    uint32_t c;
    if (key == KEY_ENTER)
        c = '\n';
    else if (added && key != KEY_PAD_SLASH) {       // flèches, Suppr...
        for (unsigned i = 0; i < sizeof(others) / sizeof(others[0]); i++)
            if (others[i].key == key) {
                out[0] = others[i].code;
                if (alt && (out[0] == KEY_LEFT || out[0] == KEY_RIGHT))
                    out[0] = out[0] == KEY_LEFT ? KEY_CONSOLE_PREVIOUS : KEY_CONSOLE_NEXT;
                return 1;
            }
        return 0;
    } else if (added)
        c = '/';
    else if (key == KEY_BACKSPACE)
        c = '\b';
    else if (key == KEY_ESCAPE)
        c = 27;
    else if (key == KEY_TAB)
        c = '\t';
    else if (key == KEY_SPACE)
        c = ' ';
    else
        c = find_character(key);
    if (!c)
        return 0;

    if (ctrl)                           // Ctrl+A = 1, Ctrl+B = 2, Ctrl+C = 3...
        return to_upper(c) >= 'A' && to_upper(c) <= 'Z' ? (out[0] = c & 31, 1) : 0;

    uint32_t mark = accent;
    accent = 0;
    if (key == DEAD_KEY && !added && !altgr && !mark) {
        accent = c;
        return 0;
    }
    if (!mark || c == '\b' || c == 27) {    // Retour arrière et Échap annulent un accent
        out[0] = c;
        return !mark;
    }
    if ((out[0] = add_accent(mark, c)))
        return 1;
    out[0] = mark;
    out[1] = c;
    return 2;
}
