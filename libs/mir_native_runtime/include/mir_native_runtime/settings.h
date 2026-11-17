// SPDX-License-Identifier: MIT
#pragma once
#include <mir_native_runtime/value.h>
#include <optional>
namespace mir_native_runtime {
// Cold lookup: linear comparison avoids allocating a temporary string and keeps
// the established Settings map ABI. Missing and wrong type remain distinct.
const Value* find_setting(const Settings&,std::string_view) noexcept;
template<class T> const T* setting_if(const Settings& settings,std::string_view name) noexcept {
    const auto* value=find_setting(settings,name);
    return value?std::get_if<T>(value):nullptr;
}
// Explicit native scalar conversions. Bool/UInt32/containers are not silently
// admitted; range/default/source rejection policies remain with the family.
// Failure leaves the destination unchanged. IEEE Float32/64 is preserved.
bool scalar_as_double(const Value&,double&) noexcept;
bool signed_integer(const Value&,std::int64_t&) noexcept;
bool optional_scalar_as_double(const Value&,std::optional<double>&) noexcept;
}
