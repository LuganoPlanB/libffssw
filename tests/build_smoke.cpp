#include "build_probe.h"

int main()
{
    if (winsearch::detail::build_probe(false) != 6) {
        return 1;
    }
    if (winsearch::detail::build_probe(true) != -1) {
        return 2;
    }
    return 0;
}
