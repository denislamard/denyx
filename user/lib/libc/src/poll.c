// libc/src/poll.c : attendre plusieurs fichiers ouverts à la fois
#include "libc.h"
#include <poll.h>

// struct pollfd est faite comme struct poll_entry du noyau, et POLLIN vaut POLL_READ :
// ce sont les valeurs de Linux des deux côtés. Si l'une change, la compilation échoue.
_Static_assert(sizeof(struct pollfd) == sizeof(struct poll_entry)
               && POLLIN == POLL_READ && POLLOUT == POLL_WRITE && POLLERR == POLL_ERROR
               && POLLHUP == POLL_HANGUP && POLLNVAL == POLL_INVALID,
               "poll.h and denyx/syscall.h disagree");

int poll(struct pollfd *list, nfds_t count, int ms)
{
    libc_flush_before_waiting();
    return (int)libc_result(syscall(SYS_POLL, (long)list, (long)count, ms));
}
