// make test-wifi-command : l'appel système SYS_WIFI et la commande wifi, avec la
// fausse carte du noyau (net/wifi.c), dont la recherche « entend » six réseaux
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <denyx/network.h>

static int failures;

static void check(int ok, const char *what)
{
    if (!ok) {
        printf("  wifi: FAILED: %s\n", what);
        failures++;
    }
}

int main(void)
{
    static struct wifi_network list[WIFI_NETWORKS_MAX];
    struct wifi_info info;
    check(wifi(WIFI_GET, 0, &info) == 1 && !strcmp(info.driver, "test") && info.mac[5] == 0x99
          && !info.problem[0], "the card");
    check(wifi(WIFI_NETWORKS, WIFI_NETWORKS_MAX, list) == 0, "no network before a search");
    check(wifi(WIFI_SCAN, 0, 0) == 6, "search");
    check(wifi(WIFI_NETWORKS, WIFI_NETWORKS_MAX, list) == 6, "the list");
    check(!strcmp(list[0].ssid, "denyx-box") && list[0].signal == -40 && list[0].channel == 6
          && list[0].security == (WIFI_SECURITY_WPA2 | WIFI_SECURITY_WPA3), "the strongest network");
    check(!list[1].ssid[0] && list[1].band == 5, "the hidden network");
    check(wifi(WIFI_NETWORKS, 2, list) == 2, "only two places");
    check(wifi(WIFI_NETWORKS, 6, (void *)8) < 0, "a bad address");
    check(wifi(99, 0, 0) < 0, "an unknown action");
    check(system("wifi") == 0, "wifi");
    check(system("wifi scan") == 0, "wifi scan");
    check(system("wifi connect") != 0, "wifi connect without a name");

    // S'associer : le test tourne en root. La fausse borne « denyx-box » accepte.
    struct wifi_connect request;
    memset(&request, 0, sizeof(request));
    memcpy(request.bssid, list[0].bssid, 6);
    check(wifi(WIFI_NETWORKS, WIFI_NETWORKS_MAX, list) == 6, "the list again");
    memcpy(request.bssid, list[0].bssid, 6);
    check(wifi(WIFI_CONNECT, 0, &request) == 0, "join");
    check(wifi(WIFI_GET, 0, &info) == 1 && info.associated && info.number == 5
          && !strcmp(info.network.ssid, "denyx-box") && info.frames_sent == 2
          && info.key_messages == 1, "associated");
    check(wifi(WIFI_CONNECT, 0, &request) < 0, "join twice");
    check(wifi(WIFI_SCAN, 0, 0) < 0, "no search while associated");
    check(wifi(WIFI_DISCONNECT, 0, 0) == 0, "leave");
    check(wifi(WIFI_GET, 0, &info) == 1 && !info.associated, "not associated any more");
    // Une borne qui refuse, une borne inconnue, des éléments trop longs
    memcpy(request.bssid, list[2].bssid, 6);
    check(wifi(WIFI_CONNECT, 0, &request) < 0 && wifi(WIFI_GET, 0, &info) == 1
          && !info.associated && !strcmp(info.problem, "the access point is full"),
          "an access point that refuses");
    request.bssid[5] = 0x77;
    check(wifi(WIFI_CONNECT, 0, &request) < 0, "an unknown access point");
    memcpy(request.bssid, list[0].bssid, 6);
    request.elements_size = WIFI_ELEMENTS_MAX + 1;
    check(wifi(WIFI_CONNECT, 0, &request) < 0, "too many elements");
    // La commande : le réseau « mixed » est en WPA2, mais sa fausse borne refuse ;
    // « cafe » est ouvert, « nowhere » n'existe pas
    check(system("wifi connect denyx-box") == 0, "wifi connect");
    check(system("wifi connect mixed") != 0, "wifi connect, refused");
    check(system("wifi connect cafe") != 0, "wifi connect to an open network");
    check(system("wifi connect nowhere") != 0, "wifi connect to an unknown network");
    check(system("wifi disconnect") == 0 && system("wifi") == 0, "wifi disconnect");
    // Par numéro, dans la dernière liste : 1 est denyx-box, 2 cache son nom,
    // 3 est ouvert, 7 n'existe pas
    check(system("wifi scan") == 0 && system("wifi connect 1") == 0, "wifi connect by number");
    check(system("wifi connect 2") != 0, "wifi connect to a hidden network");
    check(system("wifi connect 3") != 0, "wifi connect by number to an open network");
    check(system("wifi connect 7") != 0 && system("wifi connect 0") != 0,
          "wifi connect with a number out of the list");
    if (failures)
        printf("wifi command test FAILED (%d)\n", failures);
    else
        printf("wifi command test passed\n");
    return failures != 0;
}
