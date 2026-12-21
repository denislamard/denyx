// host : l'adresse IP d'un nom, comme « example.com »
//   host NAME...
//
// Le travail est fait par resolve, dans la libc : /etc/hosts, puis le serveur DNS.
#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <denyx/network.h>
#include <denyx/text.h>

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: host NAME...\n");
        return 2;
    }
    int failed = 0;
    for (int i = 1; i < argc; i++) {
        struct in_addr address;
        if (resolve(argv[i], &address) < 0)
            failed |= complain("host", argv[i], errno);
        else
            printf("%s has address %s\n", argv[i], inet_ntoa(address));
    }
    return failed;
}
