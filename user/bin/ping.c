// ping : un autre ordinateur répond-il, et en combien de temps ?
//   ping [-c COUNT] [-i MS] HOST     COUNT échos (sans fin si absent), un toutes les MS
//
// On lui envoie un « écho » ICMP, et il nous le renvoie. Chaque écho porte un numéro
// d'ordre et l'heure de son départ, pour mesurer le temps à son retour. Ctrl+C arrête
// et donne le bilan.
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <denyx/network.h>
#include <denyx/system.h>
#include <denyx/text.h>

#define ECHO 8
#define ECHO_REPLY 0
#define DATA 56                         // octets après l'en-tête de 8, comme Linux

static volatile int stop;

static void on_interrupt(int number)
{
    (void)number;
    stop = 1;
}

int main(int argc, char **argv)
{
    long count = -1, interval = 1000;
    int option;
    while ((option = getopt(argc, argv, "c:i:")) != -1) {
        long *value = option == 'c' ? &count : option == 'i' ? &interval : 0;
        if (!value || !parse_number(optarg, value) || *value < 1) {
            fprintf(stderr, "usage: ping [-c COUNT] [-i MS] HOST\n");
            return 2;
        }
    }
    if (optind != argc - 1) {
        fprintf(stderr, "usage: ping [-c COUNT] [-i MS] HOST\n");
        return 2;
    }
    const char *host = argv[optind];
    struct in_addr address;
    if (resolve(host, &address) < 0)
        return complain("ping", host, errno);
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP);
    if (fd < 0)
        return complain("ping", "socket", errno);
    signal(SIGINT, on_interrupt);
    printf("PING %s (%s): %d data bytes\n", host, inet_ntoa(address), DATA);

    struct sockaddr_in to = make_address(address.s_addr, 0), from;
    long sent = 0, received = 0, total_us = 0, best = -1, worst = 0;
    for (long sequence = 1; !stop && (count < 0 || sequence <= count); sequence++) {
        uint8_t message[8 + DATA], reply[8 + DATA + 64];
        memset(message, 0, sizeof(message));
        message[0] = ECHO;
        message[6] = (uint8_t)(sequence >> 8);
        message[7] = (uint8_t)sequence;
        long start = clock_us();
        memcpy(message + 8, &start, sizeof(start));
        for (int i = 8 + (int)sizeof(start); i < 8 + DATA; i++)
            message[i] = (uint8_t)i;
        ssize_t n = sendto(fd, message, sizeof(message), 0, (struct sockaddr *)&to, sizeof(to));
        if (n < 0) {
            complain("ping", host, errno);
            if (errno == EINTR)
                break;
        } else
            sent++;
        // Les réponses, jusqu'au prochain envoi
        long deadline = start + interval * 1000;
        while (!stop) {
            long left = (deadline - clock_us()) / 1000;
            if (left <= 0)
                break;
            set_timeout(fd, left);
            socklen_t length = sizeof(from);
            n = recvfrom(fd, reply, sizeof(reply), 0, (struct sockaddr *)&from, &length);
            if (n < 0)
                break;
            if (n < 8 + (long)sizeof(start) || reply[0] != ECHO_REPLY)
                continue;
            long when;
            memcpy(&when, reply + 8, sizeof(when));
            long us = clock_us() - when, number = reply[6] << 8 | reply[7];
            received++;
            total_us += us;
            if (best < 0 || us < best)
                best = us;
            if (us > worst)
                worst = us;
            printf("%ld bytes from %s: seq=%ld time=%ld.%ld ms\n", n, inet_ntoa(from.sin_addr),
                   number, us / 1000, us / 100 % 10);
            if (count > 0 && sequence == count)
                break;                  // le dernier est revenu : inutile d'attendre
        }
    }
    printf("--- %s ping statistics ---\n%ld sent, %ld received, %ld%% lost", host, sent, received,
           sent ? (sent - received) * 100 / sent : 0);
    if (received)
        printf(", time min/avg/max %ld.%ld/%ld.%ld/%ld.%ld ms", best / 1000, best / 100 % 10,
               total_us / received / 1000, total_us / received / 100 % 10, worst / 1000,
               worst / 100 % 10);
    printf("\n");
    return received ? 0 : 1;
}
