// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cbor.h>
#include <cstdint>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace mir_reference_cli {
using Bytes = std::vector<std::uint8_t>;
constexpr std::size_t max_document_bytes = 256u << 20;
struct RequestError : std::runtime_error { using std::runtime_error::runtime_error; };
struct OutputError : std::runtime_error { using std::runtime_error::runtime_error; };

void require(bool condition, const char* message);
void check_read(CborError);
void check_write(CborError);

class Reader {
public:
    Reader() = default;
    Reader(CborValue cursor, const std::uint8_t* end) : cursor_(cursor), end_(end) {}
    std::string_view text();
    bool boolean();
    float float32();
    double float64();
    void null();
    bool at_end() const noexcept { return cbor_value_at_end(&cursor_); }
    bool is_null() const noexcept { return cbor_value_is_null(&cursor_); }

    template<class T> T integer() {
        if constexpr (std::is_signed_v<T>) {
            const auto value = signed_integer();
            require(std::in_range<T>(value), "signed integer out of range");
            return static_cast<T>(value);
        } else {
            const auto value = unsigned_integer();
            require(std::in_range<T>(value), "unsigned integer out of range");
            return static_cast<T>(value);
        }
    }

    template<class Decode> auto array(Decode decode) {
        const auto count = array_size();
        CborValue child{};
        check_read(cbor_value_enter_container(&cursor_, &child));
        Reader body(child, end_);
        auto result = decode(body, count);
        require(cbor_value_at_end(&body.cursor_), "unexpected trailing array items");
        check_read(cbor_value_leave_container(&cursor_, &body.cursor_));
        return result;
    }

    template<class Decode> auto record(std::size_t size, Decode decode) {
        return array([&](Reader& body, std::size_t count) {
            require(count == size, "wrong CBOR record length");
            return decode(body);
        });
    }

private:
    std::size_t array_size() const;
    std::int64_t signed_integer();
    std::uint64_t unsigned_integer();
    CborValue cursor_{};
    const std::uint8_t* end_{};
};

class DocumentReader {
public:
    explicit DocumentReader(std::span<const std::uint8_t> bytes);
    DocumentReader(const DocumentReader&) = delete;
    DocumentReader& operator=(const DocumentReader&) = delete;
    Reader& root() noexcept { return root_; }
private:
    CborParser parser_{};
    Reader root_;
};

class Writer {
public:
    explicit Writer(CborEncoder* encoder) : encoder_(encoder) {}
    void text(std::string_view);
    void boolean(bool);
    void float32(float);
    void float64(double);
    void null();
    void signed_integer(std::int64_t);
    void unsigned_integer(std::uint64_t);

    template<class Encode> void array(std::size_t size, Encode encode) {
        CborEncoder child{};
        check_write(cbor_encoder_create_array(encoder_, &child, size));
        Writer body(&child);
        encode(body);
        check_write(cbor_encoder_close_container(encoder_, &child));
    }
private:
    CborEncoder* encoder_;
};

class DocumentWriter {
public:
    DocumentWriter();
    DocumentWriter(const DocumentWriter&) = delete;
    DocumentWriter& operator=(const DocumentWriter&) = delete;
    Writer root() noexcept { return Writer(&root_); }
    Bytes finish();
private:
    static CborError append(void*, const void*, std::size_t, CborEncoderAppendType) noexcept;
    CborEncoder root_{};
    Bytes bytes_;
    CborError error_ = CborNoError;
};

Bytes read_binary(const std::filesystem::path&);
void write_binary(const std::filesystem::path&, std::span<const std::uint8_t>);
}
