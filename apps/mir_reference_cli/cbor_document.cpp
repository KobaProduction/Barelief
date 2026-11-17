// SPDX-License-Identifier: AGPL-3.0-or-later
#include "cbor_document.h"
#include <cstdio>
#include <fstream>
#include <new>
#include <random>
#include <system_error>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace mir_reference_cli {
void require(bool condition, const char* message) {
    if (!condition) throw RequestError(message);
}

void check_read(CborError error) {
    if (error != CborNoError) throw RequestError(cbor_error_string(error));
}

void check_write(CborError error) {
    if (error == CborErrorOutOfMemory) throw std::bad_alloc();
    if (error == CborErrorDataTooLarge) throw OutputError("encoded result exceeds the byte limit");
    if (error != CborNoError) throw OutputError(cbor_error_string(error));
}

DocumentReader::DocumentReader(std::span<const std::uint8_t> bytes) {
    require(!bytes.empty(), "empty CBOR document");
    CborValue cursor{};
    check_read(cbor_parser_init(bytes.data(), bytes.size(), 0, &parser_, &cursor));
    check_read(cbor_value_validate(&cursor, CborValidateUtf8 | CborValidateNoIndeterminateLength |
        static_cast<std::uint32_t>(CborValidateCompleteData)));
    root_ = Reader(cursor, bytes.data() + bytes.size());
}

std::size_t Reader::array_size() const {
    require(cbor_value_is_array(&cursor_), "expected a CBOR array");
    std::size_t count = 0;
    check_read(cbor_value_get_array_length(&cursor_, &count));
    const auto remaining = static_cast<std::size_t>(end_ - cbor_value_get_next_byte(&cursor_));
    require(count < remaining, "CBOR array length exceeds the remaining bytes");
    return count;
}

std::string_view Reader::text() {
    require(cbor_value_is_text_string(&cursor_), "expected UTF-8 text");
    const char* data = nullptr;
    std::size_t size = 0;
    CborValue next{};
    check_read(cbor_value_begin_string_iteration(&cursor_));
    check_read(cbor_value_get_text_string_chunk(&cursor_, &data, &size, &next));
    check_read(cbor_value_finish_string_iteration(&next));
    cursor_ = next;
    return {data, size};
}

bool Reader::boolean() {
    require(cbor_value_is_boolean(&cursor_), "expected a CBOR boolean");
    bool value = false;
    check_read(cbor_value_get_boolean(&cursor_, &value));
    check_read(cbor_value_advance_fixed(&cursor_));
    return value;
}

float Reader::float32() {
    require(cbor_value_is_float(&cursor_), "expected a CBOR Float32");
    float value{};
    check_read(cbor_value_get_float(&cursor_, &value));
    check_read(cbor_value_advance_fixed(&cursor_));
    return value;
}

double Reader::float64() {
    require(cbor_value_is_double(&cursor_), "expected a CBOR Float64");
    double value{};
    check_read(cbor_value_get_double(&cursor_, &value));
    check_read(cbor_value_advance_fixed(&cursor_));
    return value;
}

void Reader::null() {
    require(is_null(), "expected CBOR null");
    check_read(cbor_value_advance_fixed(&cursor_));
}

std::int64_t Reader::signed_integer() {
    require(cbor_value_is_integer(&cursor_), "expected a CBOR integer");
    std::int64_t value{};
    check_read(cbor_value_get_int64_checked(&cursor_, &value));
    check_read(cbor_value_advance_fixed(&cursor_));
    return value;
}

std::uint64_t Reader::unsigned_integer() {
    require(cbor_value_is_unsigned_integer(&cursor_), "expected an unsigned CBOR integer");
    std::uint64_t value{};
    check_read(cbor_value_get_uint64(&cursor_, &value));
    check_read(cbor_value_advance_fixed(&cursor_));
    return value;
}

void Writer::text(std::string_view value) {
    check_write(cbor_encode_text_string(encoder_, value.empty() ? "" : value.data(), value.size()));
}
void Writer::boolean(bool value) { check_write(cbor_encode_boolean(encoder_, value)); }
void Writer::float32(float value) { check_write(cbor_encode_float(encoder_, value)); }
void Writer::float64(double value) { check_write(cbor_encode_double(encoder_, value)); }
void Writer::null() { check_write(cbor_encode_null(encoder_)); }
void Writer::signed_integer(std::int64_t value) { check_write(cbor_encode_int(encoder_, value)); }
void Writer::unsigned_integer(std::uint64_t value) { check_write(cbor_encode_uint(encoder_, value)); }

DocumentWriter::DocumentWriter() { cbor_encoder_init_writer(&root_, append, this); }

CborError DocumentWriter::append(void* context, const void* data, std::size_t count, CborEncoderAppendType) noexcept {
    auto& document = *static_cast<DocumentWriter*>(context);
    if (document.error_ != CborNoError) return document.error_;
    auto& bytes = document.bytes_;
    if (count > max_document_bytes - bytes.size()) return document.error_ = CborErrorDataTooLarge;
    if (count == 0) return CborNoError;
    const auto* first = static_cast<const std::uint8_t*>(data);
    try {
        bytes.insert(bytes.end(), first, first + count);
        return CborNoError;
    } catch (...) {
        return document.error_ = CborErrorOutOfMemory;
    }
}

Bytes DocumentWriter::finish() {
    check_write(error_);
    CborParser parser{};
    CborValue cursor{};
    check_write(cbor_parser_init(bytes_.data(), bytes_.size(), 0, &parser, &cursor));
    check_write(cbor_value_validate(&cursor, CborValidateUtf8 | static_cast<std::uint32_t>(CborValidateCompleteData)));
    return std::move(bytes_);
}

Bytes read_binary(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    require(bool(stream), "cannot open request file");
    const auto end = stream.tellg();
    require(end > 0 && end <= static_cast<std::streamoff>(max_document_bytes), "request file size out of range");
    Bytes bytes(static_cast<std::size_t>(end));
    stream.seekg(0);
    stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    require(bool(stream), "request file read failed");
    return bytes;
}

namespace {
void write_stdout(std::span<const std::uint8_t> bytes) {
#ifdef _WIN32
    if (_setmode(_fileno(stdout), _O_BINARY) == -1) throw OutputError("cannot switch stdout to binary");
#endif
    if (std::fwrite(bytes.data(), 1, bytes.size(), stdout) != bytes.size() || std::fflush(stdout) != 0)
        throw OutputError("result stdout write failed");
}
std::filesystem::path temporary_result_directory(const std::filesystem::path& destination) {
    std::random_device random;
    for (unsigned attempt = 0; attempt < 16; ++attempt) {
        const auto path = destination.parent_path() / (".mir-reference-" + std::to_string(random()));
        std::error_code error;
        if (std::filesystem::create_directory(path, error)) return path;
        if (error && error != std::errc::file_exists)
            throw OutputError("cannot stage result: " + error.message());
    }
    throw OutputError("cannot reserve temporary result directory");
}

class StagedResult {
public:
    explicit StagedResult(const std::filesystem::path& destination)
        : directory_(temporary_result_directory(destination)) {}
    StagedResult(const StagedResult&) = delete;
    StagedResult& operator=(const StagedResult&) = delete;

    ~StagedResult() {
        // Only the directory successfully reserved by this object and its one file are ours.
        std::error_code ignored;
        if (!file_.empty()) std::filesystem::remove(file_, ignored);
        std::filesystem::remove(directory_, ignored);
    }

    void write(std::span<const std::uint8_t> bytes) {
        file_ = directory_ / "result.cbor";
        std::ofstream stream(file_, std::ios::binary | std::ios::trunc);
        if (!stream) throw OutputError("cannot open temporary result file");
        stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        stream.close();
        if (!stream) throw OutputError("temporary result write or close failed");
    }

    void replace(const std::filesystem::path& destination) const {
        std::error_code error;
        std::filesystem::rename(file_, destination, error);
        if (error) throw OutputError("result file replace failed: " + error.message());
    }
private:
    std::filesystem::path directory_;
    std::filesystem::path file_;
};
}

void write_binary(const std::filesystem::path& path, std::span<const std::uint8_t> bytes) {
    if (path.empty()) {
        write_stdout(bytes);
        return;
    }
    StagedResult staged(path);
    staged.write(bytes);
    staged.replace(path);
}
}
