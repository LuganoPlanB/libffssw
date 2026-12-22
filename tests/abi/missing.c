#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* The negative control fails if the client invokes an export. */
void unexpected_call(void)
{
    ExitProcess(3);
}
