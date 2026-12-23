// kernel/net/wifi.c : la carte Wi-Fi, vue du reste du noyau et des programmes
//
// Le pilote (drivers/wifi/) sait parler à sa carte. Ici, on ne connaît que ce que
// toutes les cartes savent faire (struct wifi_device), et on le propose aux
// programmes par l'appel système SYS_WIFI : c'est ce que la commande wifi utilise.
//
// Voir la carte, chercher les réseaux, s'associer à une borne et la quitter.
//
// L'échange des clés (WPA2) ne se fait pas ici mais dans la commande wifi : le
// noyau ne fait que passer les messages. Ceux de la borne attendent dans une
// petite boîte aux lettres (WIFI_RECEIVE), ceux de la commande partent par le
// pilote (WIFI_SEND), et à la fin la commande donne les clés (WIFI_SET_KEYS).
// La commande reste ensuite en arrière-plan : la borne change de temps en temps la
// clé des trames envoyées à tout le monde, et il faut lui répondre.
//
// Les données, elles, ne passent pas par ici : le pilote déclare une carte réseau
// ordinaire (wlan0, voir net/net.h) et traduit les trames avec net/wifi_data.c.
#include "net/wifi.h"

#include "error_codes.h"
#include "lib/memory.h"
#include "net/net.h"
#include "sched/scheduler.h"
#include "sync/mutex.h"
#include "sync/spinlock.h"

static struct wifi_device device;
static int present;
static struct mutex lock;               // une seule recherche ou association à la fois
static const char *last_problem;        // de la dernière demande ; 0 si elle a marché

// La borne qui nous a acceptés
static volatile int associated;
static int joined;                      // le pilote s'est associé et n'a pas encore quitté
static struct wifi_network network;
static uint16_t number;                 // notre numéro chez elle
static int connected;                   // la carte a reçu les clés
static volatile int activity;           // WIFI_IDLE, ou la demande en cours

// Les messages de clé arrivés de la borne, que la commande wifi n'a pas encore lus
#define MAILBOX 4
static struct {
    uint8_t message[WIFI_KEY_MESSAGE_MAX];
    uint32_t size;
} mailbox[MAILBOX];
static int mail_first, mail_count;
static struct spinlock mail_lock;
static struct thread_queue mail_waiting;    // qui attend un message (WIFI_RECEIVE)
static int generation;                  // change à chaque association, sous mail_lock

void wifi_register(const struct wifi_device *d)
{
    if (present)
        return;
    device = *d;
    present = 1;
}

void wifi_key_frame(const uint8_t *message, uint32_t size)
{
    uint64_t flags = spin_lock(&mail_lock);
    // Boîte pleine ou message trop long : on le perd, la borne le répétera
    if (size && size <= WIFI_KEY_MESSAGE_MAX && mail_count < MAILBOX) {
        int at = (mail_first + mail_count++) % MAILBOX;
        memcpy(mailbox[at].message, message, size);
        mailbox[at].size = size;
        wake_all(&mail_waiting);
    }
    spin_unlock(&mail_lock, flags);
}

// Vide la boîte et réveille qui attendait un message : l'association a changé
static void empty_mail(void)
{
    uint64_t flags = spin_lock(&mail_lock);
    mail_first = mail_count = 0;
    generation++;
    wake_all(&mail_waiting);
    spin_unlock(&mail_lock, flags);
}

void wifi_left(uint16_t code)
{
    last_problem = code == WIFI_LEFT_CARD ? "the card stopped working" : wifi_leave_text(code);
    uint64_t flags = spin_lock(&mail_lock);
    associated = 0;
    wake_all(&mail_waiting);
    spin_unlock(&mail_lock, flags);
}

static void get(struct wifi_info *info)
{
    memset(info, 0, sizeof(*info));
    memcpy(info->driver, device.driver, sizeof(info->driver));
    memcpy(info->mac, device.mac, sizeof(info->mac));
    info->associated = (uint8_t)associated;
    info->connected = (uint8_t)(associated && connected);
    info->activity = (uint8_t)activity;
    info->network = network;
    info->number = number;
    if (device.counts)
        device.counts(device.card, info);
    const char *problem = last_problem;
    for (unsigned i = 0; problem && problem[i] && i < sizeof(info->problem) - 1; i++)
        info->problem[i] = problem[i];
}

static int64_t connect(const struct wifi_connect *request)
{
    struct wifi_network wanted;
    if (!device.join || request->elements_size > WIFI_ELEMENTS_MAX)
        return ERROR_INVALID;
    if (joined)
        return ERROR_CONNECTED;         // quitter d'abord (WIFI_DISCONNECT)
    if (!wifi_scan_find(request->bssid, &wanted))
        return ERROR_NOT_FOUND;         // pas dans la dernière recherche
    empty_mail();
    connected = 0;
    last_problem = device.join(device.card, &wanted, request->elements, request->elements_size,
                               &number);
    if (last_problem)
        return ERROR_IO;
    network = wanted;
    // Les messages de clé arrivés pendant l'association sont gardés ; qui attendait
    // ceux de l'association d'avant est renvoyé (generation)
    uint64_t flags = spin_lock(&mail_lock);
    generation++;
    associated = joined = 1;
    wake_all(&mail_waiting);
    spin_unlock(&mail_lock, flags);
    return 0;
}

// Le prochain message de clé de la borne, en attendant `ms` millisecondes au plus.
// Renvoie sa taille, ou 0 si rien n'est venu. Sans le verrou des demandes : celui
// qui attend ici ne doit pas empêcher un autre programme de quitter la borne.
static int64_t receive(uint8_t *message, uint32_t ms)
{
    if (ms > 60000)
        ms = 60000;
    uint64_t end = net_ticks_ms() + ms;
    int64_t result = 0;
    uint64_t flags = spin_lock(&mail_lock);
    int mine = generation;
    for (;;) {
        if (!joined || generation != mine) {
            result = ERROR_NOT_CONNECTED;
            break;
        }
        if (mail_count) {               // le plus ancien d'abord
            result = mailbox[mail_first].size;
            memcpy(message, mailbox[mail_first].message, (size_t)result);
            mail_first = (mail_first + 1) % MAILBOX;
            mail_count--;
            break;
        }
        if (!associated) {
            result = ERROR_CONNECTION_RESET;    // la borne nous a renvoyés : voir problem
            break;
        }
        uint64_t now = net_ticks_ms();
        if (now >= end)
            break;
        if (wait_or_interrupt_ms(&mail_waiting, &mail_lock, (uint32_t)(end - now))) {
            result = ERROR_INTERRUPTED;
            break;
        }
    }
    spin_unlock(&mail_lock, flags);
    return result;
}

static int64_t test_call(int action, uint64_t count, void *data);

int64_t wifi_call(int action, uint64_t count, void *data)
{
    if (action == WIFI_GET) {
        if (present)
            get(data);
        return present;
    }
    if (!present)
        return ERROR_NO_DEVICE;
    if (action == WIFI_NETWORKS)
        return wifi_scan_results(data, (int)count);
    if (action >= WIFI_TEST_GIVE)
        return test_call(action, count, data);
    if (action < WIFI_SCAN || action > WIFI_SLOW)
        return ERROR_INVALID;
    if (action == WIFI_RECEIVE)
        return receive(data, (uint32_t)count);

    // Deux programmes qui demandent en même temps : le second attend le premier
    int64_t result = 0;
    mutex_lock(&lock);
    switch (action) {
    case WIFI_SCAN:
        if (joined) {                   // chercher ferait quitter le canal de la borne
            result = ERROR_BUSY;
            break;
        }
        activity = WIFI_SEARCHING;
        last_problem = device.scan(device.card);
        activity = WIFI_IDLE;
        result = last_problem ? ERROR_IO : wifi_scan_count();
        break;
    case WIFI_CONNECT:
        activity = WIFI_JOINING;
        result = connect(data);
        activity = WIFI_IDLE;
        break;
    case WIFI_DISCONNECT:
        // Même si la borne nous a déjà renvoyés : le pilote a encore à ranger
        if (joined && device.leave)
            device.leave(device.card);
        joined = connected = 0;
        associated = 0;
        empty_mail();
        break;
    case WIFI_SLOW:
        if (device.set_slow)
            device.set_slow(device.card, count != 0);
        break;
    case WIFI_SEND:
        if (!associated || !device.send_key_message) {
            result = ERROR_NOT_CONNECTED;
            break;
        }
        last_problem = device.send_key_message(device.card, data, (uint32_t)count);
        result = last_problem ? ERROR_IO : 0;
        break;
    case WIFI_SET_KEYS:
        if (!associated || !device.set_keys) {
            result = ERROR_NOT_CONNECTED;
            break;
        }
        last_problem = device.set_keys(device.card, data);
        result = last_problem ? ERROR_IO : 0;
        connected = !last_problem;
        break;
    }
    mutex_unlock(&lock);
    return result;
}

// ── Le test ──
// Une fausse carte : sa recherche « entend » les réseaux de wifi_scan_fake, et la
// borne « denyx-box » accepte qu'on s'associe ; les autres refusent. Pour l'échange
// des clés, c'est le programme de test qui joue la borne : il dépose ses messages
// par WIFI_TEST_GIVE et lit les nôtres par WIFI_TEST_TAKE.
static int fake;                        // la carte est la fausse
static uint8_t fake_out[WIFI_KEY_MESSAGE_MAX];  // le dernier message de clé « émis »
static uint32_t fake_out_size;
static struct wifi_keys fake_keys;

// Sa carte réseau : rien n'y passe, mais elle « a du réseau » dès que les clés
// sont là, avec une adresse fixe pour que la commande wifi n'attende pas DHCP
static int fake_net_send(struct net_device *d, const void *frame, int length)
{
    (void)d;
    (void)frame;
    (void)length;
    return 0;
}

static struct net_device fake_net = { .name = "wlan0", .driver = "test", .quiet = 1,
                                      .send = fake_net_send };

static void fake_link(int up)
{
    mutex_lock(&net_lock);
    fake_net.address = up ? IP(192, 168, 77, 2) : 0;
    fake_net.netmask = up ? IP(255, 255, 255, 0) : 0;
    mutex_unlock(&net_lock);
    net_link_changed(&fake_net, up);
}

static const char *fake_send(void *card, const uint8_t *message, uint32_t size)
{
    (void)card;
    uint64_t flags = spin_lock(&mail_lock);
    memcpy(fake_out, message, size);
    fake_out_size = size;
    spin_unlock(&mail_lock, flags);
    return 0;
}

static const char *fake_set_keys(void *card, const struct wifi_keys *keys)
{
    (void)card;
    if (keys->set_pairwise) {
        memcpy(fake_keys.pairwise, keys->pairwise, 16);
        fake_keys.set_pairwise = 1;
        fake_link(1);
    }
    if (keys->set_group) {
        memcpy(fake_keys.group, keys->group, 16);
        fake_keys.set_group = 1;
        fake_keys.group_index = keys->group_index;
    }
    return 0;
}

// Les actions WIFI_TEST_... : sans le verrou, pour que « la borne » puisse parler
// pendant que la commande wifi attend dans WIFI_RECEIVE
static int64_t test_call(int action, uint64_t count, void *data)
{
    if (!fake)
        return ERROR_INVALID;
    if (action == WIFI_TEST_GIVE) {
        wifi_key_frame(data, (uint32_t)count);
        return 0;
    }
    if (action == WIFI_TEST_KEYS) {
        memcpy(data, &fake_keys, sizeof(fake_keys));
        return 0;
    }
    if (action != WIFI_TEST_TAKE)
        return ERROR_INVALID;
    uint64_t flags = spin_lock(&mail_lock);
    uint32_t size = fake_out_size;
    memcpy(data, fake_out, size);
    fake_out_size = 0;
    spin_unlock(&mail_lock, flags);
    return size;
}

static const char *fake_scan(void *card)
{
    (void)card;
    wifi_scan_start();
    return wifi_scan_fake() ? 0 : "a test frame was not read as expected";
}

static uint32_t fake_sent;

static const char *fake_join(void *card, const struct wifi_network *n, const uint8_t *more,
                             uint32_t more_size, uint16_t *aid)
{
    (void)card;
    static uint8_t f[WIFI_FRAME_MAX];
    fake_sent = 2;
    if (n->ssid[0] != 'd' || !wifi_assoc_request(f, device.mac, n, more, more_size))
        return wifi_refusal_text(17);
    *aid = 5;
    return 0;
}

static void fake_leave(void *card)
{
    (void)card;
    memset(&fake_keys, 0, sizeof(fake_keys));
    fake_link(0);
}

static void fake_counts(void *card, struct wifi_info *info)
{
    (void)card;
    info->frames_sent = info->send_reports = fake_sent;
    info->frames_heard = info->key_messages = fake_sent / 2;
}

void wifi_test_device(void)
{
    struct wifi_device card = {
        .driver = "test", .mac = { 0x02, 0, 0, 0, 0, 0x99 }, .scan = fake_scan,
        .join = fake_join, .leave = fake_leave, .counts = fake_counts,
        .send_key_message = fake_send, .set_keys = fake_set_keys,
    };
    fake = !present;
    if (fake) {
        memcpy(fake_net.mac, card.mac, 6);
        net_add(&fake_net);
    }
    wifi_register(&card);
}
