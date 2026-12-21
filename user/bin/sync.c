// sync : envoie tout de suite aux disques ce qui attend en mémoire
#include <errno.h>
#include <unistd.h>
#include <denyx/text.h>

int main(void)
{
    sync();
    return 0;
}
