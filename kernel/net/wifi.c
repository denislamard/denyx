// kernel/net/wifi.c : la carte Wi-Fi, vue du reste du noyau et des programmes
//
// Le pilote (drivers/wifi/) sait parler à sa carte. Ici, on ne connaît que ce que
// toutes les cartes savent faire (struct wifi_device), et on le propose aux
// programmes par l'appel système SYS_WIFI : c'est ce que la commande wifi utilise.
//
// Pour l'instant : voir la carte, chercher les réseaux, s'associer à une borne et
// la quitter. L'échange des clés (WPA2) se fera dans la commande wifi ; il manque
// encore de quoi lui passer les messages.
#include "net/wifi.h"

#include "error_codes.h"
#include "lib/memory.h"
#include "sync/mutex.h"

static struct wifi_device device;
static int present;
static struct mutex lock;               // une seule recherche ou association à la fois
static const char *last_problem;        // de la dernière demande ; 0 si elle a marché

// La borne qui nous a acceptés
static volatile int associated;
static int joined;                      // le pilote s'est associé et n'a pas encore quitté
static struct wifi_network network;
static uint16_t number;                 // notre numéro chez elle

void wifi_register(const struct wifi_device *d)
{
    if (present)
        return;
    device = *d;
    present = 1;
}

void wifi_key_frame(const uint8_t *message, uint32_t size)
{
    // À faire : le garder pour la commande wifi, qui répondra. Le pilote les compte.
    (void)message;
    (void)size;
}

void wifi_left(uint16_t code)
{
    associated = 0;
    last_problem = wifi_leave_text(code);
}

static void get(struct wifi_info *info)
{
    memset(info, 0, sizeof(*info));
    memcpy(info->driver, device.driver, sizeof(info->driver));
    memcpy(info->mac, device.mac, sizeof(info->mac));
    info->associated = (uint8_t)associated;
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
    last_problem = device.join(device.card, &wanted, request->elements, request->elements_size,
                               &number);
    if (last_problem)
        return ERROR_IO;
    network = wanted;
    associated = joined = 1;
    return 0;
}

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
    if (action != WIFI_SCAN && action != WIFI_CONNECT && action != WIFI_DISCONNECT)
        return ERROR_INVALID;

    // Deux programmes qui demandent en même temps : le second attend le premier
    int64_t result = 0;
    mutex_lock(&lock);
    switch (action) {
    case WIFI_SCAN:
        if (joined) {                   // chercher ferait quitter le canal de la borne
            result = ERROR_BUSY;
            break;
        }
        last_problem = device.scan(device.card);
        result = last_problem ? ERROR_IO : wifi_scan_count();
        break;
    case WIFI_CONNECT:
        result = connect(data);
        break;
    case WIFI_DISCONNECT:
        // Même si la borne nous a déjà renvoyés : le pilote a encore à ranger
        if (joined && device.leave)
            device.leave(device.card);
        associated = joined = 0;
        break;
    }
    mutex_unlock(&lock);
    return result;
}

// ── Le test ──
// Une fausse carte : sa recherche « entend » les réseaux de wifi_scan_fake, et la
// borne « denyx-box » accepte qu'on s'associe ; les autres refusent.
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
}

static void fake_counts(void *card, struct wifi_info *info)
{
    (void)card;
    info->frames_sent = info->send_reports = fake_sent;
    info->frames_heard = info->key_messages = fake_sent / 2;
}

void wifi_test_device(void)
{
    struct wifi_device fake = {
        .driver = "test", .mac = { 0x02, 0, 0, 0, 0, 0x99 }, .scan = fake_scan,
        .join = fake_join, .leave = fake_leave, .counts = fake_counts,
    };
    wifi_register(&fake);
}
