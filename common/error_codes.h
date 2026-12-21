// common/error_codes.h : les erreurs, communes au noyau et aux programmes
//
// Une fonction qui échoue renvoie un de ces nombres négatifs. Les valeurs sont
// celles de Linux (ENOENT = 2...).
#ifndef ERROR_CODES_H
#define ERROR_CODES_H

// Une ligne par erreur : son nom, sa valeur, son texte. La liste sert deux fois,
// ici pour les noms et dans error_text pour les textes : ils vont toujours ensemble.
#define ERROR_LIST(X) \
    X(NOT_PERMITTED,   -1, "not permitted") \
    X(NOT_FOUND,       -2, "no such file or directory") \
    X(NO_PROCESS,      -3, "no such process") \
    X(INTERRUPTED,     -4, "interrupted") \
    X(IO,              -5, "input/output error") \
    X(TOO_BIG,         -7, "too many arguments") \
    X(NOT_PROGRAM,     -8, "not a program") \
    X(BAD_FD,          -9, "bad file descriptor") \
    X(NO_CHILD,       -10, "no child process") \
    X(TRY_AGAIN,      -11, "too many processes") \
    X(NO_MEMORY,      -12, "out of memory") \
    X(DENIED,         -13, "permission denied") \
    X(BAD_ADDRESS,    -14, "bad address") \
    X(BUSY,           -16, "in use") \
    X(EXISTS,         -17, "already exists") \
    X(OTHER_DISK,     -18, "not on the same disk") \
    X(NO_DEVICE,      -19, "the device is gone") \
    X(NOT_DIRECTORY,  -20, "not a directory") \
    X(IS_DIRECTORY,   -21, "is a directory") \
    X(INVALID,        -22, "not possible here") \
    X(TOO_MANY_FILES, -24, "too many open files") \
    X(NOT_CONSOLE,    -25, "not a console") \
    X(NO_SPACE,       -28, "no space left") \
    X(NOT_SEEKABLE,   -29, "has no position") \
    X(READ_ONLY,      -30, "read-only") \
    X(BROKEN_PIPE,    -32, "nobody reads this pipe") \
    X(OUT_OF_RANGE,   -34, "result out of range") \
    X(NAME_TOO_LONG,  -36, "name too long") \
    X(NO_CALL,        -38, "unknown system call") \
    X(NOT_EMPTY,      -39, "directory not empty") \
    X(NOT_SOCKET,     -88, "not a socket") \
    X(MESSAGE_TOO_BIG, -90, "message too long") \
    X(NO_PROTOCOL,    -93, "protocol not supported") \
    X(NO_FAMILY,      -97, "address family not supported") \
    X(ADDRESS_IN_USE, -98, "address already in use") \
    X(NO_ADDRESS,     -99, "address not available") \
    X(NETWORK_DOWN,  -100, "network is down") \
    X(NETWORK_UNREACHABLE, -101, "network is unreachable") \
    X(CONNECTION_RESET, -104, "connection reset by peer") \
    X(CONNECTED,     -106, "already connected") \
    X(NOT_CONNECTED, -107, "not connected") \
    X(TIMED_OUT,     -110, "nothing came in time") \
    X(CONNECTION_REFUSED, -111, "connection refused") \
    X(HOST_UNREACHABLE, -113, "no route to host") \
    X(UNKNOWN_HOST,  -200, "unknown host name")

#define ERROR_ENUM(name, value, text) ERROR_##name = value,
enum { ERROR_LIST(ERROR_ENUM) };

#endif
