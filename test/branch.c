void branch_test(int condition)
{
    int x;

    x = 10; // <--- Is this dead?

    if (condition)
    {
        x = 20; // Overwritten here
    }
    else
    {
        // x is NOT overwritten here!
        // If we go this path, 'x' still holds 10.
    }

    // To ensure 'x' isn't optimized away completely by Clang
    volatile int y = x;
}