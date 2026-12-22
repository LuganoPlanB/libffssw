#include "build_probe.h"

int main()
{
    if (ffssw::detail::build_probe(false) != 6) {
        return 1;
    }
    if (ffssw::detail::build_probe(true) != -1) {
        return 2;
    }
    return 0;
}
