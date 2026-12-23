// SPDX-License-Identifier: MIT
#include "emb_http/bench/detail/json_writer.hpp"

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <system_error>

// The writing members are defined here, not in the header, so each route's code
// calls one copy of the number and escaping logic instead of expanding it per
// field.

namespace emb_http::bench::detail {

namespace {

// Characters below the space are control characters (RFC 8259 §7).
constexpr unsigned char FIRST_PRINTABLE = ' ';
constexpr unsigned HEX_BASE = 16;
constexpr std::size_t NUMBER_CAPACITY = 20;

[[nodiscard]] char hex_digit(unsigned value) noexcept {
    constexpr std::string_view DIGITS = "0123456789abcdef";
    return DIGITS[value];
}

}  // namespace

void JsonWriter::begin_object() noexcept { open(std::string_view{}); }

void JsonWriter::begin_object(std::string_view key) noexcept { open(key); }

void JsonWriter::end_object() noexcept {
    put('}');
    separate_ = true;
}

void JsonWriter::number(std::string_view key, std::uint64_t value) noexcept {
    name(key);
    put_number(value);
}

void JsonWriter::flag(std::string_view key, bool value) noexcept {
    name(key);
    put_raw(value ? "true" : "false");
}

void JsonWriter::text(std::string_view key, std::string_view value) noexcept {
    name(key);
    put('"');
    put_escaped(value);
    put('"');
}

void JsonWriter::put(char ch) noexcept {
    if (failed_ || length_ >= buffer_.size()) {
        failed_ = true;
        return;
    }
    buffer_[length_] = ch;
    ++length_;
}

void JsonWriter::put_raw(std::string_view raw) noexcept {
    for (const char ch : raw) {
        put(ch);
    }
}

void JsonWriter::put_number(std::uint64_t value) noexcept {
    std::array<char, NUMBER_CAPACITY> digits{};
    const auto result =
        std::to_chars(digits.data(), digits.data() + digits.size(), value);
    if (result.ec != std::errc{}) {
        failed_ = true;
        return;
    }
    put_raw(std::string_view(
        digits.data(), static_cast<std::size_t>(result.ptr - digits.data())));
}

// Bytes from 0x80 up pass through, so UTF-8 stays UTF-8 whether or not char is
// signed.
void JsonWriter::put_escaped(std::string_view value) noexcept {
    for (const char ch : value) {
        const auto byte = static_cast<unsigned char>(ch);
        if (ch == '"' || ch == '\\') {
            put('\\');
            put(ch);
        } else if (byte < FIRST_PRINTABLE) {
            put_raw("\\u00");
            put(hex_digit(byte / HEX_BASE));
            put(hex_digit(byte % HEX_BASE));
        } else {
            put(ch);
        }
    }
}

// The comma between siblings and the quoted name; an empty key is the
// outermost object, which has neither.
void JsonWriter::name(std::string_view key) noexcept {
    if (separate_) {
        put(',');
    }
    put('"');
    put_escaped(key);
    put('"');
    put(':');
    separate_ = true;
}

void JsonWriter::open(std::string_view key) noexcept {
    if (!key.empty()) {
        name(key);
    } else if (separate_) {
        put(',');
    }
    put('{');
    separate_ = false;
}

}  // namespace emb_http::bench::detail
