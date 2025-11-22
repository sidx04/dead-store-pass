#include <stdio.h>

void pointer_opt()
{
    int x;
    int *p = &x; // p points to x

    x = 10; // <-- this store is dead (overwritten later)

    int *q;
    q = p; // record pointer p into local pointer-container alloca q

    *q = 20; // write via loaded pointer (overwrites x)

    volatile int y = x; // force a read so behaviour is observable
    (void)y;
}

int main()
{
    pointer_opt();
    return 0;
}
