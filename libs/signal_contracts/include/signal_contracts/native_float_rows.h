#pragma once

#include <signal_contracts/data_frame.h>
#include <optional>

namespace signal_contracts {
// Copy logical rows between disjoint, native floating-point matrix views.
// Source rows may wrap or represent silence. False selects the general copy.
bool try_copy_native_float_matrix(const NumericView&,MutableNumericView&) noexcept;

// Copy a packed native Float32/Float64 vector into one physical matrix row.
// The destination is an unringed view; row metadata remains with the caller.
bool try_copy_native_float_vector_to_row(const NumericView&,MutableNumericView&,std::size_t row) noexcept;

// Transfer a complete native Float32 row or vector (row zero), preserving bits.
// Matrix reads respect logical row order and silence. Other layouts fall back.
bool try_read_native_float32_row(const NumericView&,std::size_t row,std::span<float>) noexcept;
bool try_read_native_float32_row(const NumericBufferView&,std::size_t row,std::span<float>) noexcept;
bool try_write_native_float32_row(MutableNumericView&,std::size_t row,
    std::span<const float> samples,std::size_t stride=1) noexcept;

// Write a row or vector in a checked native Float32 buffer from strided samples.
// False selects the general element writer for other layouts.
bool try_write_native_float32_row(MutableNumericBufferView&,std::size_t row,
    std::span<const float> samples,std::size_t stride=1) noexcept;

// Borrow the storage of a complete packed native Float32 vector.
// Other layouts and virtual silence return an empty span.
std::span<const std::byte> packed_native_float32_vector_bytes(const NumericView&) noexcept;
std::span<std::byte> packed_native_float32_vector_bytes(MutableNumericView&) noexcept;

// Compare the exact bits in a packed native Float32 vector. Other layouts,
// including virtual silence, need the logical element comparison.
std::optional<bool> match_native_float32_vector(const NumericBufferView&,std::span<const float>) noexcept;
}
