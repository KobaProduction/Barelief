#pragma once

#include <graph_core/frame.h>

#include <memory>

namespace graph_core::frames {
struct ByteRow {
    std::span<const std::byte> values;
    std::size_t stride=0;
    std::optional<std::uint8_t> silence;
};
class ByteRows {
public:
    ByteRows();
    ByteRows(ByteRows&&) noexcept;
    ByteRows& operator=(ByteRows&&) noexcept;
    ~ByteRows();
    Status prepare(const OwnedFrame&);
    explicit operator bool() const noexcept {return bool(reader_);}
    Status read(std::size_t row,std::size_t plane,ByteRow&) const noexcept;
private:
    struct Reader;
    std::unique_ptr<Reader> reader_;
};
}
