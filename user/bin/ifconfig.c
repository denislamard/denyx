// ifconfig : les cartes réseau et leurs adresses
//   ifconfig                              toutes les cartes
//   ifconfig eth0 dhcp                    demander une adresse au réseau (root)
//   ifconfig eth0 10.0.2.20/24 [gw 10.0.2.2] [dns 10.0.2.3]     une adresse fixe (root)
#include <arpa/inet.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <denyx/network.h>
#include <denyx/text.h>

// Une adresse de struct interface_info, en texte
static const char *ip_text(uint32_t address, char text[INET_ADDRSTRLEN])
{
    return inet_ntop(AF_INET, &address, text, INET_ADDRSTRLEN);
}

// « 10.0.2.20 » dans un champ de struct interface_info
static int parse_ip(const char *text, uint32_t *address)
{
    struct in_addr a;
    if (!inet_aton(text, &a))
        return 0;
    *address = a.s_addr;
    return 1;
}

static void show(const struct interface_info *i)
{
    char a[INET_ADDRSTRLEN], b[INET_ADDRSTRLEN];
    printf("%s: %s%s\n", i->name, i->link ? "up" : "down (no cable)", i->dhcp ? ", dhcp" : "");
    if (i->mac[0] | i->mac[1] | i->mac[2] | i->mac[3] | i->mac[4] | i->mac[5])
        printf("    ether %02x:%02x:%02x:%02x:%02x:%02x  driver %s\n", i->mac[0], i->mac[1],
               i->mac[2], i->mac[3], i->mac[4], i->mac[5], i->driver);
    if (i->address) {
        int prefix = 0;
        for (uint32_t m = ntohl(i->netmask); m; m <<= 1)
            prefix++;
        printf("    inet %s/%d  netmask %s\n", ip_text(i->address, a), prefix,
               ip_text(i->netmask, b));
    } else if (i->link)
        printf("    no address yet\n");
    if (i->gateway)
        printf("    gateway %s\n", ip_text(i->gateway, a));
    if (i->dns)
        printf("    dns %s\n", ip_text(i->dns, a));
    char received[16], sent[16];
    size_text(received, sizeof(received), i->received_bytes);
    size_text(sent, sizeof(sent), i->sent_bytes);
    printf("    received %lu packets (%s), sent %lu packets (%s)", (unsigned long)i->received,
           received, (unsigned long)i->sent, sent);
    if (i->dropped)
        printf(", %lu dropped", (unsigned long)i->dropped);
    printf("\n");
}

static int find(const char *name, struct interface_info *info)
{
    for (int i = 0; network(NETWORK_GET, i, info) == 1; i++)
        if (!strcmp(info->name, name))
            return 1;
    return 0;
}

static int usage(void)
{
    fprintf(stderr, "usage: ifconfig [NAME [dhcp | ADDRESS/BITS [gw GATEWAY] [dns SERVER]]]\n");
    return 2;
}

int main(int argc, char **argv)
{
    struct interface_info info;
    if (argc == 1) {
        for (int i = 0; network(NETWORK_GET, i, &info) == 1; i++) {
            if (i)
                printf("\n");
            show(&info);
        }
        return 0;
    }
    if (!find(argv[1], &info)) {
        fprintf(stderr, "ifconfig: %s: no such network card\n", argv[1]);
        return 1;
    }
    if (argc == 2) {
        show(&info);
        return 0;
    }
    int result;
    if (!strcmp(argv[2], "dhcp")) {
        if (argc != 3)
            return usage();
        result = network(NETWORK_DHCP, 0, &info);
    } else {
        // « 10.0.2.20/24 » : l'adresse, et combien de bits forment le réseau
        char text[32];
        size_t length = strlen(argv[2]);
        const char *slash = strchr(argv[2], '/');
        long bits = 24;
        if (length >= sizeof(text))
            return usage();
        memcpy(text, argv[2], length + 1);
        if (slash) {
            text[slash - argv[2]] = 0;
            if (!parse_number(slash + 1, &bits) || bits < 1 || bits > 32)
                return usage();
        }
        if (!parse_ip(text, &info.address))
            return usage();
        info.netmask = htonl(bits == 32 ? 0xFFFFFFFFu : ~(0xFFFFFFFFu >> bits));
        info.gateway = info.dns = 0;
        for (int i = 3; i < argc; i += 2) {
            if (i + 1 >= argc)
                return usage();
            uint32_t *field = !strcmp(argv[i], "gw") ? &info.gateway
                            : !strcmp(argv[i], "dns") ? &info.dns : 0;
            if (!field || !parse_ip(argv[i + 1], field))
                return usage();
        }
        result = network(NETWORK_SET, 0, &info);
    }
    if (result < 0)
        return complain("ifconfig", argv[1], errno);
    return 0;
}
