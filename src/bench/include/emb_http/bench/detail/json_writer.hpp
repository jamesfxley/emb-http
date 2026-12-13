// SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <system_error>

/// \file json_writer.hpp
/// Fixed-buffer JSON object writer for the bench routes (AR-14). It allocates
/// nothing and includes no platform header.

namespace emb_http::bench::detail {

/// Writes nested JSON objects of unsigned integers, booleans and strings into
/// caller-owned storage. A write that does not fit marks the writer failed
/// and every later write is ignored, so a failed document is never mistaken
/// for a short one.
class JsonWriter {
   public:
    /// Writes into buffer, which must outlive the writer.
    explicit JsonWriter(std::span<char> buffer) noexcept : buffer_(buffer) {}

    /// Open the document's outermost object.
    void begin_object() noexcept { open(std::string_view{}); }

    /// Open a nested object named key.
    void begin_object(std::string_view key) noexcept { open(key); }

    /// Close the innermost open object.
    void end_object() noexcept {
        put('}');
        separate_ = true;
    }

    /// Write key with an unsigned integer value.
    void number(std::string_view key, std::uint64_t value) noexcept {
        name(key);
        put_number(value);
    }

    /// Write key with a boolean value.
    void flag(std::string_view key, bool value) noexcept {
        name(key);
        put_raw(value ? "true" : "false");
    }

    /// Write key with a string value, escaping quotes, backslashes and
    /// control characters.
    void text(std::string_view key, std::string_view value) noexcept {
        name(key);
        put('"');
        for (const char ch : value) {
            escape(ch);
        }
        put('"');
    }

    /// Whether every write so far fitted.
    [[nodiscard]] bool ok() const noexcept { return !failed_; }

    /// The document written so far. Meaningful only while ok().
    [[nodiscard]] std::string_view view() const noexcept {
        return {buffer_.data(), length_};
    }

   private:
    // Characters below the space are control characters (RFC 8259 §7).
    static constexpr unsigned char FIRST_PRINTABLE = ' ';
    static constexpr unsigned HEX_BASE = 16;
    static constexpr std::size_t NUMBER_CAPACITY = 20;

    void put(char ch) noexcept {
        if (failed_ || length_ >= buffer_.size()) {
            failed_ = true;
            return;
        }
        buffer_[length_] = ch;
        ++length_;
    }

    void put_raw(std::string_view raw) noexcept {
        for (const char ch : raw) {
            put(ch);
        }
    }

    void put_number(std::uint64_t value) noexcept {
        std::array<char, NUMBER_CAPACITY> digits{};
        const auto result =
            std::to_chars(digits.data(), digits.data() + digits.size(), value);
        if (result.ec != std::errc{}) {
            failed_ = true;
            return;
        }
        put_raw(std::string_view(
            digits.data(),
            static_cast<std::size_t>(result.ptr - digits.data())));
    }

    // Bytes from 0x80 up pass through, so UTF-8 stays UTF-8 whether or not
    // char is signed.
    void escape(char ch) noexcept {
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

    static char hex_digit(unsigned value) noexcept {
        constexpr std::string_view DIGITS = "0123456789abcdef";
        return DIGITS[value];
    }

    // The comma between siblings and the quoted name; an empty key is the
    // outermost object, which has neither.
    void name(std::string_view key) noexcept {
        if (separate_) {
            put(',');
        }
        put('"');
        for (const char ch : key) {
            escape(ch);
        }
        put('"');
        put(':');
        separate_ = true;
    }

    void open(std::string_view key) noexcept {
        if (!key.empty()) {
            name(key);
        } else if (separate_) {
            put(',');
        }
        put('{');
        separate_ = false;
    }

    std::span<char> buffer_;
    std::size_t length_ = 0;
    bool failed_ = false;
    bool separate_ = false;
};

}  // namespace emb_http::bench::detail
