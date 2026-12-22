// libc/src/errno.c : errno et le texte des erreurs
#include "libc.h"

int errno;

// Les numéros d'errno.h sont l'opposé de ceux du noyau : on le vérifie ici
#define SAME(name, value, text) _Static_assert(-(value) > 0, "error codes are negative");
ERROR_LIST(SAME)
_Static_assert(ENOENT == -ERROR_NOT_FOUND && EINTR == -ERROR_INTERRUPTED
               && ETIMEDOUT == -ERROR_TIMED_OUT && EUNKNOWNHOST == -ERROR_UNKNOWN_HOST
               && ENOTTY == -ERROR_NOT_CONSOLE && ERANGE == -ERROR_OUT_OF_RANGE
               && EHOSTUNREACH == -ERROR_HOST_UNREACHABLE && ENOTEMPTY == -ERROR_NOT_EMPTY,
               "errno.h and error_codes.h differ");

char *strerror(int error)
{
#define ERROR_CASE(name, value, text) case -(value): return text;
    switch (error) {
        ERROR_LIST(ERROR_CASE)
    case 0: return "no error";
    case EDOM: return "argument out of domain";         // ces deux-là ne viennent
    case EILSEQ: return "invalid character";            // pas du noyau
    default: return "unknown error";
    }
}
