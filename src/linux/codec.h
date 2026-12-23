#ifndef FFSSW_LINUX_CODEC_H
#define FFSSW_LINUX_CODEC_H

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

namespace ffssw::linux_names {
enum class NameForm { component, path };
enum class CodecError { invalid_name, too_large };

// Invalid UTF-8 bytes have a unique isolated low-surrogate spelling. No locale
// or Unicode normalization participates. Empty strings are useful query terms.
inline std::expected<std::u16string, CodecError> decode(
    std::string_view bytes, NameForm form = NameForm::component) {
    std::u16string result;
    if (bytes.size() > result.max_size())
        return std::unexpected(CodecError::too_large);
    result.reserve(bytes.size()); // UTF-16 never needs more units than UTF-8 bytes.
    for (std::size_t i = 0; i < bytes.size();) {
        const auto first = static_cast<unsigned char>(bytes[i]);
        if (first == 0 || (first == '/' && form == NameForm::component))
            return std::unexpected(CodecError::invalid_name);
        std::uint32_t value = first;
        std::size_t width = 1;
        std::uint32_t minimum = 0;
        if (first >= 0xc2 && first <= 0xdf) {
            value = first & 0x1f; width = 2; minimum = 0x80;
        } else if (first >= 0xe0 && first <= 0xef) {
            value = first & 0x0f; width = 3; minimum = 0x800;
        } else if (first >= 0xf0 && first <= 0xf4) {
            value = first & 7; width = 4; minimum = 0x10000;
        }
        bool valid = first < 0x80 || width > 1;
        if (width > bytes.size() - i) valid = false;
        if (valid) {
            for (std::size_t j = 1; j < width; ++j) {
                const auto next = static_cast<unsigned char>(bytes[i + j]);
                if ((next & 0xc0) != 0x80) { valid = false; break; }
                value = (value << 6) | (next & 0x3f);
            }
            valid = valid && value >= minimum && value <= 0x10ffff
                && !(value >= 0xd800 && value <= 0xdfff);
        }
        if (!valid) {
            result.push_back(static_cast<char16_t>(0xdc00 + first));
            ++i;
        } else {
            if (value <= 0xffff) result.push_back(static_cast<char16_t>(value));
            else {
                value -= 0x10000;
                result.push_back(static_cast<char16_t>(0xd800 + (value >> 10)));
                result.push_back(static_cast<char16_t>(0xdc00 + (value & 0x3ff)));
            }
            i += width;
        }
    }
    return result;
}

inline std::expected<std::string, CodecError> encode(
    std::u16string_view text, NameForm form = NameForm::component) {
    std::string result;
    for (std::size_t i = 0; i < text.size(); ++i) {
        std::uint32_t value = text[i];
        bool escaped = false;
        if (value >= 0xd800 && value <= 0xdbff) {
            if (i + 1 == text.size() || text[i + 1] < 0xdc00 || text[i + 1] > 0xdfff)
                return std::unexpected(CodecError::invalid_name);
            value = 0x10000 + ((value - 0xd800) << 10) + (text[++i] - 0xdc00);
        } else if (value >= 0xdc80 && value <= 0xdcff) {
            value -= 0xdc00; escaped = true;
        } else if (value >= 0xdc00 && value <= 0xdfff) {
            return std::unexpected(CodecError::invalid_name);
        }
        if (value == 0 || (value == '/' && form == NameForm::component))
            return std::unexpected(CodecError::invalid_name);
        const std::size_t width = escaped || value < 0x80 ? 1
            : value < 0x800 ? 2 : value < 0x10000 ? 3 : 4;
        if (width > result.max_size() - result.size())
            return std::unexpected(CodecError::too_large);
        if (width == 1) result.push_back(static_cast<char>(value));
        else {
            if (width == 2) result.push_back(static_cast<char>(0xc0 | (value >> 6)));
            else if (width == 3) result.push_back(static_cast<char>(0xe0 | (value >> 12)));
            else {
                result.push_back(static_cast<char>(0xf0 | (value >> 18)));
                result.push_back(static_cast<char>(0x80 | ((value >> 12) & 0x3f)));
            }
            if (width >= 3) result.push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3f)));
            result.push_back(static_cast<char>(0x80 | (value & 0x3f)));
        }
    }
    // Escapes spelling a valid UTF-8 sequence are aliases for ordinary UTF-16.
    const auto canonical = decode(result, form);
    if (!canonical || *canonical != text)
        return std::unexpected(CodecError::invalid_name);
    return result;
}
}
#endif
