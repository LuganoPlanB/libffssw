#pragma once

#include "windows/ntfs/inventory.h"

#include <algorithm>
#include <charconv>
#include <limits>
#include <stdexcept>

namespace ffssw::test {
class IngestionFixture : public ntfs::DirectoryIo {
public:
    static constexpr std::wstring_view root = L"synthetic-root";
    static constexpr std::uint64_t volume = 42;
    static constexpr std::uint64_t root_object = 1;
    static constexpr std::uint64_t group_entries = 16384;
    const std::uint64_t count;
    std::size_t lists{};
    void (*after_list)(IngestionFixture&) {};
    void* context{};

    explicit IngestionFixture(std::uint64_t entries) : count(entries) {
        if (!count || count >= std::numeric_limits<EntryId>::max())
            throw std::invalid_argument("fixture entry count");
    }

    ntfs::Inventory inventory() const {
        ntfs::Inventory result{volume, {7}, {}};
        result.records.reserve(static_cast<std::size_t>(count));
        for (std::uint64_t group = 0; group < groups(); ++group) {
            const auto directory = group * group_entries + 2;
            result.records.push_back({directory, root_object, {}, FILE_ATTRIBUTE_DIRECTORY,
                                      group_name(group)});
            for (auto object = directory + 1; object < group_end(group); ++object)
                result.records.push_back({object, directory, {}, 0, file_name(object)});
        }
        return result;
    }

    std::expected<ObjectKey, ntfs::Error> identity(const std::wstring& path) override {
        if (path == root)
            return ObjectKey{volume, root_object};
        return std::unexpected(ntfs::Error{ntfs::Code::malformed});
    }

    std::expected<ntfs::DirectoryPage, ntfs::Error> list(const std::wstring& path,
        ntfs::CancellationProbe, void*) override {
        ntfs::DirectoryPage page;
        if (path == root) {
            page.entries.reserve(static_cast<std::size_t>(groups()));
            for (std::uint64_t group = 0; group < groups(); ++group)
                page.entries.push_back({group_name(group), {volume, group * group_entries + 2},
                                        EntryKind::directory});
        } else {
            const auto suffix = path.substr(root.size() + 1);
            if (suffix.size() != 13 || !suffix.starts_with(L"group"))
                return std::unexpected(ntfs::Error{ntfs::Code::malformed});
            char digits[8];
            std::ranges::transform(suffix.substr(5), digits, [](wchar_t unit) {
                return static_cast<char>(unit);
            });
            std::uint64_t group{};
            const auto [end, error] = std::from_chars(digits, digits + 8, group, 16);
            if (error != std::errc{} || end != digits + 8 || group >= groups())
                return std::unexpected(ntfs::Error{ntfs::Code::malformed});
            const auto first = group * group_entries + 3;
            page.entries.reserve(static_cast<std::size_t>(group_end(group) - first));
            for (auto object = first; object < group_end(group); ++object)
                page.entries.push_back({file_name(object), {volume, object}, EntryKind::file});
        }
        ++lists;
        if (after_list)
            after_list(*this);
        return page;
    }

private:
    std::uint64_t groups() const { return (count - 1) / group_entries + 1; }
    std::uint64_t group_end(std::uint64_t group) const {
        return std::min(count + 2, (group + 1) * group_entries + 2);
    }
    static void append_hex(std::u16string& text, std::uint64_t value) {
        for (int shift = 28; shift >= 0; shift -= 4)
            text.push_back(u"0123456789abcdef"[(value >> shift) & 15]);
    }
    static std::u16string group_name(std::uint64_t group) {
        std::u16string text = u"group";
        append_hex(text, group);
        return text;
    }
    static std::u16string file_name(std::uint64_t object) {
        std::u16string text = u"fixture-file-";
        append_hex(text, object);
        text += u".txt";
        return text;
    }
};
}
