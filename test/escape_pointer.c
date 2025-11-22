#include <stdio.h>

void store_out(int **pp)
{
    // store pointer into unknown location (simulate escape)
    *pp = (int *)0x1234;
}

void pointer_escape()
{
    int x;
    int *p = &x;

    x = 7;         // should NOT be removed because pointer escapes
    store_out(&p); // p may be changed / escapes
    *p = 8;        // unknown effect - pass should be conservative
    volatile int v = x;
    (void)v;
}

int main()
{
    pointer_escape();
    return 0;
}
