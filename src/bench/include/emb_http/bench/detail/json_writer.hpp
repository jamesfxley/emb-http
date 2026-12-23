// SPDX-License-Identifier: MIT
#pragma once

/// \file json_writer.hpp
/// Fixed-buffer JSON object writer for the bench routes (AR-14). It allocates
/// nothing and includes no platform header.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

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
    void begin_object() noexcept;

    /// Open a nested object named key.
    void begin_object(std::string_view key) noexcept;

    /// Close the innermost open object.
    void end_object() noexcept;

    /// Write key with an unsigned integer value.
    void number(std::string_view key, std::uint64_t value) noexcept;

    /// Write key with a boolean value.
    void flag(std::string_view key, bool value) noexcept;

    /// Write key with a string value, escaping quotes, backslashes and
    /// control characters.
    void text(std::string_view key, std::string_view value) noexcept;

    /// Whether every write so far fitted.
    [[nodiscard]] bool ok() const noexcept { return !failed_; }

    /// The document written so far. Meaningful only while ok().
    [[nodiscard]] std::string_view view() const noexcept {
        return {buffer_.data(), length_};
    }

   private:
    void put(char ch) noexcept;
    void put_raw(std::string_view raw) noexcept;
    void put_number(std::uint64_t value) noexcept;
    void put_escaped(std::string_view value) noexcept;
    void name(std::string_view key) noexcept;
    void open(std::string_view key) noexcept;

    std::span<char> buffer_;
    std::size_t length_ = 0;
    bool failed_ = false;
    bool separate_ = false;
};

}  // namespace emb_http::bench::detail
