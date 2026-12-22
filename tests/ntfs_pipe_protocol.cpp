#include "support/ntfs_pipe_protocol.h"
#include <iostream>
using namespace winsearch::test_pipe;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::cerr << __LINE__ << '\n';                                                         \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)
int main() {
    Request r;
    r.operation = Operation::volume;
    CHECK(valid(r));
    r.tag = 0;
    CHECK(!valid(r));
    r.tag = magic;
    r.version = 2;
    CHECK(!valid(r));
    r.version = 1;
    r.reserved = 1;
    CHECK(!valid(r));
    r.reserved = 0;
    r.operation = static_cast<Operation>(0x900bb);
    CHECK(!valid(r));
    r.operation = Operation::volume;
    r.cursor = 1;
    CHECK(!valid(r));
    r.operation = Operation::enumerate;
    CHECK(valid(r));
    r.journal_id = 1;
    CHECK(!valid(r));
    r.operation = Operation::read;
    CHECK(valid(r));
    r.cursor = UINT64_MAX;
    CHECK(!valid(r));
    r.cursor = 0;
    r.journal_id = 0;
    CHECK(!valid(r));
    r.operation = Operation::stop;
    CHECK(valid(r));
    r.journal_id = 1;
    CHECK(!valid(r));
}
