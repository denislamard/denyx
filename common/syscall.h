// common/syscall.h : ce que le noyau et les programmes doivent savoir tous deux
//
// Un programme demande quelque chose au noyau avec l'instruction « syscall » :
//   RAX            le numéro de la demande ; au retour, le résultat
//   RDI, RSI, RDX, R10, R8, R9      jusqu'à six arguments
//   RCX, R11       abîmés par l'instruction elle-même
// Un résultat négatif est une erreur (error_codes.h).
#ifndef SYSCALL_H
#define SYSCALL_H

#include <stdint.h>

// Les numéros de Linux, quand la demande est la même que chez lui
enum {
    SYS_READ = 0, SYS_WRITE = 1, SYS_CLOSE = 3, SYS_SEEK = 8,
    SYS_POLL = 7,                   // tableau de struct poll_entry, leur nombre, millisecondes
    SYS_OPEN = 2,                   // chemin, OPEN_..., droits s'il le crée (0644...)
    SYS_FILE_INFO = 5,              // fichier ouvert, struct file_info
    SYS_MMAP = 9, SYS_MPROTECT = 10, SYS_MUNMAP = 11, SYS_MSYNC = 26,       // voir MAP_...
    SYS_BRK = 12,                   // où finit le tas ; 0 = seulement demander
    SYS_ACCESS = 21,                // chemin, RIGHT_... : ai-je ces droits ?
    SYS_PIPE = 22, SYS_DUP2 = 33, SYS_GETPID = 39,
    SYS_FORK = 57, SYS_EXEC = 59, SYS_EXIT = 60, SYS_WAIT = 61, SYS_KILL = 62,
    SYS_GETCWD = 79, SYS_CHDIR = 80, SYS_RENAME = 82, SYS_RMDIR = 84, SYS_UNLINK = 87,
    SYS_MKDIR = 83,                 // chemin, droits (0755...)
    SYS_LINK = 86,                  // donne un deuxième nom à un fichier
    // Les utilisateurs et leurs droits
    SYS_CHMOD = 90, SYS_CHOWN = 92, SYS_UMASK = 95,
    SYS_GETUID = 102, SYS_GETGID = 104, SYS_SETUID = 105, SYS_SETGID = 106,
    SYS_GETEUID = 107, SYS_GETEGID = 108, SYS_GETGROUPS = 115, SYS_SETGROUPS = 116,
    SYS_GETPPID = 110, SYS_GETGROUP = 121, SYS_SYNC = 162, SYS_TIME = 201,
    SYS_SETGROUP = 109,             // processus (0 = moi), groupe (0 = son numéro)
    // Le réseau : voir plus bas
    SYS_SOCKET = 41, SYS_CONNECT = 42, SYS_ACCEPT = 43, SYS_SEND_TO = 44,
    SYS_RECEIVE_FROM = 45, SYS_SHUTDOWN = 48, SYS_BIND = 49, SYS_LISTEN = 50,
    SYS_SOCKET_NAME = 51, SYS_PEER_NAME = 52, SYS_SET_OPTION = 54,
    // Les nôtres
    SYS_SIGNAL = 1000,              // signal, SIGNAL_DEFAULT, SIGNAL_IGNORE ou l'adresse
                                    //     d'une fonction, puis l'adresse où elle revient
    SYS_LIST,                       // dossier ouvert, struct directory_entry
    SYS_INFO,                       // chemin, struct file_info
    SYS_TYPE,                       // fichier ouvert : enum node_type
    SYS_SAME,                       // deux chemins : 1 si c'est le même fichier
    SYS_SLEEP,                      // millisecondes
    SYS_FOREGROUND,                 // groupe qui a le clavier ; 0 = le demander
    SYS_READ_KEY,                   // une touche, sans attendre Entrée (KEY_...) ;
                                    //     READ_KEY_..., millisecondes (0 = sans fin)
    SYS_CONSOLE_SIZE,               // d'un fichier ouvert : colonnes + 65536 × lignes ; ou,
                                    //     avec CONSOLE_SIZE_CELL, les pixels d'une case :
                                    //     largeur + 65536 × hauteur
    SYS_SET_TIME,                   // chemin, secondes depuis 1970 ; 0 = maintenant
    SYS_DISK_INFO,                  // chemin, struct disk_info
    SYS_CONSOLE,                    // CONSOLE_USE ou CONSOLE_SHOW, numéro de 1 à 6
    SYS_POWER,                      // POWER_OFF ou POWER_REBOOT : ne revient pas
    SYS_KERNEL,                     // une commande de la console du noyau
    SYS_SIGNAL_RETURN,              // à la fin d'une fonction appelée par un signal
    SYS_SIGNAL_BLOCK,               // signaux à garder pour plus tard (1 bit chacun), et 1,
                                    //     ou 0 pour seulement demander ; renvoie les anciens
    SYS_SIGNAL_WAIT,                // dort jusqu'à un signal, en ne bloquant que ceux-là
    SYS_ALARM,                      // SIGNAL_ALARM dans tant de ms ; 0 = annuler
    SYS_NETWORK,                    // NETWORK_..., numéro ou struct interface_info
    SYS_CLOCK,                      // microsecondes depuis le démarrage, pour mesurer
    SYS_CONSOLE_IMAGE,              // une image à la place du curseur : fichier ouvert,
                                    //     pixels, largeur, hauteur ; voir plus bas
    SYS_WIFI,                       // WIFI_..., nombre, struct wifi_info ou liste de
                                    //     struct wifi_network
    SYS_CONSOLE_CAPTURE,            // une capture d'écran : console de 1 à 6 (0 = la
                                    //     mienne), pixels, taille ; voir plus bas
};

// ── Les fichiers ──
// Comment ouvrir : les valeurs de Linux
enum {
    OPEN_READ = 0, OPEN_WRITE = 1, OPEN_READ_WRITE = 2,
    OPEN_CREATE = 0x40,             // le créer s'il n'existe pas
    OPEN_NEW = 0x80,                // avec OPEN_CREATE : échouer s'il existe déjà
    OPEN_TRUNCATE = 0x200,          // le vider
    OPEN_APPEND = 0x400,            // toujours écrire à la fin
};

enum { SEEK_FROM_START = 0, SEEK_FROM_HERE = 1, SEEK_FROM_END = 2 };

// SYS_POLL attend plusieurs fichiers ouverts à la fois, par exemple le clavier et une
// socket : il revient dès que l'un d'eux a ce qu'on lui demande, et dit lesquels.
// Millisecondes : 0 = ne pas attendre, négatif = sans limite. Renvoie combien d'entrées
// ont un résultat, 0 si rien n'est venu à temps. Les valeurs sont celles de Linux.
enum {
    POLL_READ = 1,                  // lire ne ferait pas attendre (ou donnerait la fin)
    POLL_WRITE = 4,                 // écrire non plus
    // Ceux-ci sont toujours signalés, sans avoir à les demander
    POLL_ERROR = 8,                 // la connexion s'est mal finie
    POLL_HANGUP = 16,               // l'autre bout est fermé
    POLL_INVALID = 32,              // ce numéro n'est pas un fichier ouvert
};
// La console : POLL_READ dit qu'une touche a été tapée, à prendre avec SYS_READ_KEY.
// SYS_READ, lui, attendrait encore la fin de la ligne.
struct poll_entry {
    int32_t fd;                     // négatif : entrée ignorée
    int16_t events;                 // ce qu'on attend : POLL_READ, POLL_WRITE
    int16_t result;                 // ce qui est vrai, rempli par le noyau
};

#define NAME_SIZE 256               // nom d'un fichier, 0 final compris
#define PATH_SIZE 512               // un chemin entier

enum node_type { NODE_FILE, NODE_DIRECTORY, NODE_DEVICE, NODE_PIPE, NODE_SOCKET };

struct directory_entry {
    char name[NAME_SIZE];
    enum node_type type;
    uint64_t size;
};

struct file_info {
    enum node_type type;
    uint32_t mode;                  // droits (0755...) et MODE_...
    uint32_t uid, gid;              // propriétaire et groupe
    uint64_t size, used;            // octets du contenu, et pris sur le disque
    uint64_t number;                // le même pour deux noms du même fichier
    uint32_t links;                 // combien de noms il a
    uint32_t modify_time, change_time;      // secondes depuis 1970, 0 = inconnue
};

// Ce qu'on veut faire d'un fichier ; les mêmes nombres que dans ses droits
enum { RIGHT_EXECUTE = 1, RIGHT_WRITE = 2, RIGHT_READ = 4 };
// Au-dessus des droits, dans mode
enum {
    MODE_SET_USER = 04000,          // lancé, il agit au nom de son propriétaire (su)
    MODE_SET_GROUP = 02000,         // ... et de son groupe
    MODE_STICKY = 01000,            // dossier où chacun n'efface que ce qui est à lui
};
#define KEEP_OWNER 0xFFFFFFFFu      // pour SYS_CHOWN : ne pas changer celui-là
#define MAX_GROUPS 16               // en plus du groupe principal

struct disk_info {
    char device[32];                // « usb0p2 »
    uint64_t total, free;           // en octets
    uint64_t files, free_files;     // combien il peut en contenir, et encore
};

// ── La mémoire ──
// SYS_MMAP donne une zone de mémoire neuve, remplie de zéros ou du contenu d'un
// fichier : adresse (0 = au choix du noyau), taille, MEMORY_..., MAP_..., fichier
// ouvert, position dans ce fichier. Renvoie l'adresse. Les valeurs sont celles de Linux.
enum { MEMORY_NONE = 0, MEMORY_READ = 1, MEMORY_WRITE = 2, MEMORY_EXECUTE = 4 };
// Des #define, et non un enum : <sys/mman.h> les donne aussi, à l'identique, ce que
// le C permet
#define MAP_SHARED 1                // ce qu'on écrit est vu par les autres, et le fichier
#define MAP_PRIVATE 2               // on écrit dans sa propre copie
#define MAP_FIXED 0x10              // à cette adresse exactement
#define MAP_ANONYMOUS 0x20          // sans fichier

// ── Les processus ──
// Un signal termine le programme qui le reçoit, sauf s'il a demandé à l'ignorer ou
// choisi une fonction pour lui. Trois d'entre eux le suspendent seulement, jusqu'à
// SIGNAL_CONTINUE, et SIGNAL_CHILD ne fait rien.
enum {
    SIGNAL_HANGUP = 1,              // suspendu, et son parent est parti
    SIGNAL_INTERRUPT = 2,           // Ctrl+C
    SIGNAL_QUIT = 3,
    SIGNAL_ILLEGAL = 4,             // instruction invalide
    SIGNAL_TRAP = 5,
    SIGNAL_ABORT = 6,
    SIGNAL_BUS = 7,                 // après la fin d'un fichier de SYS_MMAP
    SIGNAL_MATH = 8,                // division par zéro
    SIGNAL_KILL = 9,                // ne peut pas être ignoré
    SIGNAL_USER1 = 10,              // ces deux-là n'ont pas de sens particulier
    SIGNAL_MEMORY = 11,             // adresse interdite
    SIGNAL_USER2 = 12,
    SIGNAL_PIPE = 13,               // écrire dans un tube que personne ne lit
    SIGNAL_ALARM = 14,              // celle de SYS_ALARM
    SIGNAL_TERMINATE = 15,
    SIGNAL_CHILD = 17,              // un enfant est fini ou suspendu
    SIGNAL_CONTINUE = 18,           // reprend ; sans effet s'il n'est pas suspendu
    SIGNAL_STOP = 19,               // suspend, et ne peut pas être ignoré
    SIGNAL_STOP_KEY = 20,           // Ctrl+Z
    SIGNAL_STOP_READ = 21,          // en arrière-plan, il veut lire le clavier
    SIGNAL_COUNT = 32,
};
enum { SIGNAL_DEFAULT = 0, SIGNAL_IGNORE = 1 };

// La fin d'un processus, telle que SYS_WAIT la donne
#define EXIT_SIGNAL(status) ((status) & 0x7F)       // 0 = terminé de lui-même
#define EXIT_CODE(status)   ((status) >> 8 & 0xFF)
// Ou bien il n'est que suspendu, par le signal STOP_SIGNAL
#define IS_STOPPED(status)  (((status) & 0xFF) == 0x7F)
#define STOP_SIGNAL(status) EXIT_CODE(status)
enum {                              // 3e argument
    WAIT_NO_HANG = 1,               // ne pas attendre
    WAIT_STOPPED = 2,               // signaler aussi ceux qui sont suspendus
};

// Les groupes. Une commande comme « ls | wc » forme un groupe, dont le numéro est
// celui de son premier processus. Un seul groupe est au premier plan : lui seul
// reçoit Ctrl+C et Ctrl+Z et peut lire le clavier. kill(-groupe) vise tout un groupe.

// Les consoles. Un programme est sur une seule, héritée de son parent : c'est là que
// /dev/console lit et écrit. Chacune a son propre groupe au premier plan.
enum {
    CONSOLE_USE = 0,                // y passer (0 = seulement demander) : son numéro
    CONSOLE_SHOW = 1,               // l'afficher, comme Alt+F1 à Alt+F6
    CONSOLE_HANG_UP = 2,            // y arrêter tous les programmes, sauf ceux de root
};

// SYS_CONSOLE_SIZE, 2e argument : ce qu'on veut mesurer
enum { CONSOLE_SIZE_TEXT = 0, CONSOLE_SIZE_CELL = 1 };

// SYS_CONSOLE_IMAGE dessine une image dans le texte. Son coin en haut à gauche va sur
// la case du curseur, qui ne bouge pas ; elle occupe ensuite ses cases comme le ferait
// du texte, et défile avec lui. Les pixels font 4 octets chacun, dans l'ordre rouge,
// vert, bleu, puis un octet libre, ligne après ligne en partant du haut. L'image ne
// fait pas défiler l'écran et ne peut pas être plus grande que lui : au programme de
// faire la place avant (des lignes vides) et de la réduire. Le noyau garde une copie
// des pixels ; quand il y a trop d'images, les plus anciennes s'effacent.

// SYS_CONSOLE_CAPTURE copie ce que montre une console, ou ce qu'elle montrerait si elle
// était affichée : tout l'écran, texte, images et curseur. Les pixels sont rangés comme
// ceux de SYS_CONSOLE_IMAGE. Le 3e argument est la taille de la mémoire offerte, en
// octets : 4 × largeur × hauteur au moins, ou 0 pour seulement demander la taille de
// l'écran. Renvoie largeur + 65536 × hauteur, en pixels. Une autre console que la
// sienne : root seulement, on y lirait ce que fait quelqu'un d'autre.

// ── L'alimentation ──
// De grands nombres, pour qu'un appel raté n'éteigne pas le PC par hasard
enum { POWER_OFF = 0x4F464621, POWER_REBOOT = 0x52455321 };

// ── Le clavier ──
// SYS_READ_KEY donne un caractère Unicode (Échap vaut 27), ou une de ces touches
enum {
    KEY_UP = 0x110000, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_HOME, KEY_END, KEY_DELETE,
    KEY_PAGE_UP, KEY_PAGE_DOWN,
    KEY_RESUMED,                    // pas une touche : on a été suspendu, puis repris
};
enum { READ_KEY_WAIT = 0, READ_KEY_CTRL_C = 1 };    // 1 : Ctrl+C a-t-il été tapé ?


// ── Le réseau ──
// Une « socket » est un bout de conversation avec un autre ordinateur, ou avec un
// autre programme du même. Elle s'ouvre comme un fichier, et read, write et close
// marchent dessus. Les valeurs sont celles de Linux.
//   SOCKET_STREAM   TCP : un flot d'octets, dans l'ordre, sans perte
//   SOCKET_DATAGRAM UDP : des messages séparés, qui peuvent se perdre ; avec
//                   PROTOCOL_ICMP, des « échos » pour ping (le premier octet est le type)
enum { FAMILY_INET = 2 };
enum { SOCKET_STREAM = 1, SOCKET_DATAGRAM = 2 };
enum { PROTOCOL_ANY = 0, PROTOCOL_ICMP = 1, PROTOCOL_TCP = 6, PROTOCOL_UDP = 17 };

// Une adresse IPv4 et un port. Comme sur le réseau, l'octet de poids fort vient en
// premier (« big endian ») : 10.0.2.2 s'écrit 0x0202000A sur un PC. Voir htonl.
struct socket_address {
    uint16_t family;                // FAMILY_INET
    uint16_t port;
    uint32_t address;               // 0 : n'importe laquelle des nôtres
    uint8_t zero[8];
};

// SYS_SHUTDOWN : ne plus lire, ne plus écrire (l'autre voit la fin), ou les deux
enum { SHUTDOWN_READ = 0, SHUTDOWN_WRITE = 1, SHUTDOWN_BOTH = 2 };

// SYS_SET_OPTION : niveau OPTION_SOCKET, puis l'une de celles-ci
enum { OPTION_SOCKET = 1 };
enum {
    OPTION_REUSE_ADDRESS = 2,       // un entier ; sans effet ici
    OPTION_BROADCAST = 6,           // un entier ; sans effet ici
    OPTION_RECEIVE_TIMEOUT = 20,    // une struct time_value ; 0 = sans limite
    OPTION_SEND_TIMEOUT = 21,
};
struct time_value {
    long seconds, microseconds;
};

// SYS_NETWORK : voir ou régler une carte réseau
enum {
    NETWORK_GET = 0,                // numéro de 0 à ..., struct interface_info ; 0 après la dernière
    NETWORK_SET = 1,                // struct interface_info : adresse fixe (root)
    NETWORK_DHCP = 2,               // struct interface_info : demander une adresse (root)
};
struct interface_info {
    char name[8];                   // « eth0 », « usb0 », « lo »
    char driver[8];                 // « igb », « rndis »...
    uint8_t mac[6];                 // son adresse matérielle
    uint8_t link;                   // 1 : branchée
    uint8_t dhcp;                   // 1 : configurée par DHCP (ou en train de l'être)
    uint32_t address, netmask, gateway, dns;    // comme dans socket_address
    uint32_t mtu;
    uint64_t received, sent;        // paquets
    uint64_t received_bytes, sent_bytes, dropped;
};

// SYS_WIFI : la carte Wi-Fi et les réseaux qu'elle entend
enum {
    WIFI_GET = 0,                   // struct wifi_info ; 0 s'il n'y a pas de carte Wi-Fi
    WIFI_SCAN = 1,                  // chercher les réseaux (quelques secondes) : leur nombre
    WIFI_NETWORKS = 2,              // nombre de places, tableau de struct wifi_network :
                                    //     ceux de la dernière recherche, du plus fort au
                                    //     plus faible ; renvoie combien sont copiés
    WIFI_CONNECT = 3,               // struct wifi_connect : s'associer à une borne de la
                                    //     dernière recherche (root)
    WIFI_DISCONNECT = 4,            // la quitter (root)
    // L'échange des clés, que fait la commande wifi (root) :
    WIFI_RECEIVE = 5,               // millisecondes, tampon de WIFI_KEY_MESSAGE_MAX octets :
                                    //     le prochain message de clé de la borne ; renvoie
                                    //     sa taille, 0 si rien n'est venu à temps
    WIFI_SEND = 6,                  // taille, message : en envoyer un à la borne
    WIFI_SET_KEYS = 7,              // struct wifi_keys : donner les clés à la carte ; avec
                                    //     la clé de nos trames, wlan0 a du réseau
    WIFI_SLOW = 8,                  // 1 : émettre les données au débit le plus lent, le
                                    //     plus sûr ; 0 : au choix de la carte
    // Pour make test-wifi-command, avec la fausse carte seulement : le programme de
    // test y joue la borne
    WIFI_TEST_GIVE = 100,           // taille, message : « la borne » envoie un message de clé
    WIFI_TEST_TAKE = 101,           // tampon : le dernier message de clé émis ; sa taille
    WIFI_TEST_KEYS = 102,           // struct wifi_keys : les clés que la carte a reçues
};

#define WIFI_KEY_MESSAGE_MAX 512

// Ce que la carte est en train de faire (struct wifi_info)
enum { WIFI_IDLE, WIFI_SEARCHING, WIFI_JOINING };

struct wifi_keys {
    uint8_t pairwise[16];           // la clé de nos trames avec la borne
    uint8_t group[16];              // celle des trames que la borne envoie à tout le monde
    uint8_t set_pairwise, set_group;    // lesquelles donner
    uint8_t group_index;            // le numéro de la clé de groupe, de 1 à 3
    uint8_t reserved;
};

#define WIFI_SSID_MAX       32
#define WIFI_NETWORKS_MAX   64

// La protection d'un réseau : plusieurs bits à la fois sont possibles (une box
// annonce souvent WPA2 et WPA3 ensemble)
#define WIFI_SECURITY_WEP        (1u << 0)  // l'ancêtre, cassé depuis longtemps
#define WIFI_SECURITY_WPA        (1u << 1)  // WPA 1 (TKIP)
#define WIFI_SECURITY_WPA2       (1u << 2)  // WPA2 avec un mot de passe
#define WIFI_SECURITY_WPA3       (1u << 3)  // WPA3 avec un mot de passe (SAE)
#define WIFI_SECURITY_ENTERPRISE (1u << 4)  // un compte par personne (802.1X)
#define WIFI_SECURITY_OWE        (1u << 5)  // chiffré sans mot de passe

struct wifi_network {
    uint8_t bssid[6];                   // l'adresse MAC de la borne
    char    ssid[WIFI_SSID_MAX + 1];    // le nom du réseau ; vide s'il est caché
    uint8_t band;                       // 2, 5 ou 6 (GHz)
    uint8_t channel;
    int8_t  signal;                     // en dBm : -40 très fort, -90 à peine audible
    uint8_t security;                   // WIFI_SECURITY_..., 0 = réseau ouvert
};

struct wifi_info {
    char driver[8];                 // « mt7902 »
    uint8_t mac[6];                 // l'adresse matérielle de la carte
    uint8_t associated;             // 1 : une borne nous a acceptés (pas encore de clés)
    uint8_t connected;              // 1 : et la carte a les clés
    struct wifi_network network;    // cette borne
    uint8_t slow;                   // 1 : les données partent au débit le plus lent
    uint16_t number;                // notre numéro chez elle
    uint8_t activity;               // WIFI_IDLE... : ce que la carte fait en ce moment
    uint8_t reserved[3];
    // La dernière association, réussie ou non, en chiffres
    uint32_t frames_sent;           // trames données à la carte
    uint32_t send_reports;          // comptes rendus d'émission reçus de la carte
    uint32_t send_errors;           // bit 0 : une trame n'a pas été acquittée par la borne
    uint32_t frames_heard;          // trames entendues de la borne
    uint32_t key_messages;          // messages de l'échange des clés reçus d'elle
    uint32_t frames_decrypted;      // trames chiffrées de la borne que la carte a su lire
    uint32_t frames_unreadable;     // et celles qu'elle n'a pas su lire
    // Les données, une fois connecté (wlan0)
    uint32_t data_sent;             // trames du réseau émises
    uint32_t data_received;         // trames de la borne montées dans le réseau
    uint32_t send_dropped;          // émissions abandonnées, la carte n'en voulant plus
    uint32_t buffers_reclaimed;     // tampons d'émission que la carte n'a jamais rendus
    char problem[64];               // pourquoi la dernière recherche ou association a
                                    //     échoué, ou pourquoi la borne nous a renvoyés
};

#define WIFI_ELEMENTS_MAX   64
struct wifi_connect {
    uint8_t bssid[6];               // la borne, telle que la recherche l'a donnée
    uint8_t reserved;
    uint8_t elements_size;
    // Ajoutés tels quels à la demande d'association : la protection voulue
    uint8_t elements[WIFI_ELEMENTS_MAX];
};

#endif
