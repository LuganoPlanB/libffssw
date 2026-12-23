#include <libffssw.hpp>

#include <cstdio>
#include <cstdlib>
#include <type_traits>

namespace {

template<class T>
constexpr bool move_only = std::is_nothrow_move_constructible_v<T> &&
    std::is_nothrow_move_assignable_v<T> && !std::is_copy_constructible_v<T> &&
    !std::is_copy_assignable_v<T>;

static_assert(move_only<ffssw::index>);
static_assert(move_only<ffssw::query>);
static_assert(move_only<ffssw::update>);

void check(bool value, const char *expression, int line) {
    if (!value) {
        std::fprintf(stderr, "line %d: %s\n", line, expression);
        std::exit(1);
    }
}

#define CHECK(expression) check(static_cast<bool>(expression), #expression, __LINE__)

int indices_opened{}, indices_released{}, queries_opened{}, queries_released{};
int shutdowns{};
ffssw_status open_status = FFSSW_OK;
constexpr uint16_t root[]{'C', ':', '\\'};

} // namespace

struct ffssw_index { bool shutdown{}; };
struct ffssw_query {};

extern "C" ffssw_status ffssw_open_folder(const uint16_t *, size_t,
    ffssw_scan_cancel cancel, void *context, ffssw_index **out, uint64_t *skipped) {
    *out = nullptr;
    if (cancel && cancel(context))
        return FFSSW_CANCELLED;
    if (open_status == FFSSW_OK || open_status == FFSSW_PARTIAL) {
        *out = new ffssw_index;
        ++indices_opened;
        *skipped = open_status == FFSSW_PARTIAL ? 3 : 0;
    }
    return open_status;
}

extern "C" ffssw_status ffssw_open_volume(ffssw_root, ffssw_scan_cancel cancel,
    void *context, ffssw_index **out, uint64_t *skipped, ffssw_volume_cursor *cursor) {
    *cursor = {1, 2, 3};
    return ffssw_open_folder(nullptr, 0, cancel, context, out, skipped);
}

extern "C" ffssw_status ffssw_query_create(const ffssw_index *index,
    const uint16_t *, size_t, uint32_t mode, ffssw_query **out) {
    *out = nullptr;
    if (!index || mode > FFSSW_MATCH_IGNORE_CASE)
        return FFSSW_INVALID_ARGUMENT;
    *out = new ffssw_query;
    ++queries_opened;
    return FFSSW_OK;
}

extern "C" ffssw_status ffssw_refresh(ffssw_index *index,
    ffssw_scan_cancel cancel, void *context) {
    if (index->shutdown)
        return FFSSW_SHUTDOWN;
    return (cancel && cancel(context)) ? FFSSW_CANCELLED : FFSSW_PARTIAL;
}

extern "C" ffssw_status ffssw_rebuild(ffssw_index *index,
    ffssw_scan_cancel cancel, void *context) {
    const auto status = ffssw_refresh(index, cancel, context);
    return status == FFSSW_PARTIAL ? FFSSW_OK : status;
}

extern "C" ffssw_status ffssw_shutdown(ffssw_index *index) {
    index->shutdown = true;
    ++shutdowns;
    return FFSSW_OK;
}

extern "C" void ffssw_index_release(ffssw_index *index) {
    ++indices_released;
    delete index;
}

extern "C" void ffssw_query_release(ffssw_query *query) {
    ++queries_released;
    delete query;
}

namespace {

ffssw_status early_return() {
    auto index = ffssw::index::open_folder(root);
    CHECK(index);
    auto query = index->search();
    CHECK(query);
    const auto invalid = index->search({}, 42);
    CHECK(!invalid);
    return invalid.error();
}

void moves_and_shutdown() {
    open_status = FFSSW_PARTIAL;
    auto opened = ffssw::index::open_volume(ffssw::drive_letter('D'));
    CHECK(opened && opened->opening().status == FFSSW_PARTIAL);
    CHECK(opened->opening().skipped == 3 && opened->opening().cursor.next_usn == 3);
    auto index = std::move(*opened);
    auto replacement = ffssw::index::open_folder(root);
    CHECK(replacement);
    *replacement = std::move(index);
    CHECK(indices_released == 2);

    auto opened_query = replacement->search();
    CHECK(opened_query);
    auto query = std::move(*opened_query);
    auto replacement_query = replacement->search();
    CHECK(replacement_query);
    *replacement_query = std::move(query);
    CHECK(queries_released == 2);

    auto first = ffssw::update::create();
    auto second = ffssw::update::create();
    CHECK(first && second);
    auto update = std::move(*first);
    *second = std::move(update);
    const auto token = second->token();
    CHECK(replacement->refresh() == ffssw::coverage::partial);
    CHECK(replacement->rebuild() == ffssw::coverage::complete);
    CHECK(second->request_stop() && token.stop_requested());
    const auto cancelled_refresh = replacement->refresh(token);
    CHECK(!cancelled_refresh && cancelled_refresh.error() == FFSSW_CANCELLED);
    const auto cancelled_open = ffssw::index::open_folder(root, token);
    CHECK(!cancelled_open && cancelled_open.error() == FFSSW_CANCELLED);
    CHECK(replacement->shutdown());
    const auto stopped = replacement->refresh();
    CHECK(!stopped && stopped.error() == FFSSW_SHUTDOWN);
    CHECK(shutdowns == 1);
}

} // namespace

int main() {
    open_status = FFSSW_OUT_OF_MEMORY;
    const auto failure = ffssw::index::open_folder(root);
    CHECK(!failure && failure.error() == FFSSW_OUT_OF_MEMORY);
    CHECK(indices_opened == 0 && indices_released == 0);
    open_status = FFSSW_OK;
    CHECK(early_return() == FFSSW_INVALID_ARGUMENT);
    CHECK(indices_opened == 1 && indices_released == 1);
    CHECK(queries_opened == 1 && queries_released == 1);
    moves_and_shutdown();
    CHECK(indices_opened == 3 && indices_released == 3);
    CHECK(queries_opened == 3 && queries_released == 3);
}
