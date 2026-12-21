// whoami : le nom de l'utilisateur au nom de qui on agit
#include <stdio.h>
#include <unistd.h>
#include <denyx/users.h>

int main(void)
{
    printf("%s\n", user_name(geteuid()));
    return 0;
}
