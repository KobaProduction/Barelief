#pragma once

#include <signal_contracts/data_frame.h>
#include <signal_contracts/numeric_policy.h>
#include <span>

namespace dsp_kernels {

enum class ArrayPadding { Constant, Edge };

struct ArraySelection {
    std::size_t axis=0,first=0,length=0,before=0,after=0,output_length=0;
    ArrayPadding padding=ArrayPadding::Constant;
    bool preserve_empty=false;
    // Explicit indices supersede first/length. Negative entries count from the end.
    std::span<const float> indices;
};

std::size_t array_selected_count(const ArraySelection&,std::size_t actual) noexcept;
bool array_selection_length(const ArraySelection&,std::size_t actual,std::size_t& output) noexcept;

// Encode a numeric padding constant using the destination's storage rules.
signal_contracts::Status array_constant_bits(const signal_contracts::NumericContract&,
    const signal_contracts::NumericLiteral&,std::uint64_t& bits) noexcept;

// Copies logical elements, preserving their bits across native layouts and
// circular input rows. Caller provides disjoint and correctly described views
// with the same dtype and channel count. Geometry and values only are processed.
// Coordinates and clocks remain owned by the caller. Output is valid on success.
signal_contracts::Status copy_numeric_array(const signal_contracts::NumericView&,
    signal_contracts::MutableNumericView&,bool transpose=false) noexcept;
signal_contracts::Status extract_numeric_array(const signal_contracts::NumericView&,
    signal_contracts::MutableNumericView&,const ArraySelection&,std::uint64_t constant_bits) noexcept;

enum class RowCenter { Mean, Midrange, ManualOffset };
// Same-shaped, single-plane Float32 matrices. All input values and manual
// offsets or window coefficients must be finite. Output is valid on success.
signal_contracts::Status center_float32_rows(const signal_contracts::NumericView&,
    signal_contracts::MutableNumericView&,RowCenter,float manual_offset=0) noexcept;
signal_contracts::Status window_float32_rows(const signal_contracts::NumericView&,
    signal_contracts::MutableNumericView&,std::span<const float> coefficients) noexcept;

}
