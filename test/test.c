#include <stdio.h>

void test_dead_store()
{
    int x;
    x = 1; // dead: overwritten before any load
    x = 2;
    printf("%d\n", x); // prints 2
}

void test_live_store()
{
    int y;
    y = 5; // live: read before any overwrite
    printf("%d\n", y);
}

int main()
{
    test_dead_store();
    test_live_store();
    return 0;
}
