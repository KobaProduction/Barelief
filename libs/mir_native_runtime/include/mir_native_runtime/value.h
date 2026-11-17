// SPDX-License-Identifier: MIT
#pragma once
#include <mir_native_runtime/tensor.h>
#include <mir_native_runtime/events.h>
#include <complex>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <type_traits>
#include <utility>
#include <vector>
namespace mir_native_runtime {
// Native source types, including ragged rows; no implicit flattening or cast.
using Float32Vector=std::vector<float>;
using Float64Vector=std::vector<double>;
using Int32Vector=std::vector<std::int32_t>;
using UInt32Vector=std::vector<std::uint32_t>;
using Utf8Vector=std::vector<std::string>;
using Float32Matrix=std::vector<Float32Vector>;
using Complex32Vector=std::vector<std::complex<float>>;
using Complex64Vector=std::vector<std::complex<double>>;
using Float64Matrix=std::vector<Float64Vector>;
using Int64Vector=std::vector<std::int64_t>;
using Int64Matrix=std::vector<Int64Vector>;
using Int32Matrix=std::vector<Int32Vector>;
namespace detail {
using ValueStorage=std::variant<float,double,std::int32_t,bool,std::string,
    Float32Vector,Float64Vector,Int32Vector,Utf8Vector,Float32Matrix,Complex32Vector,std::uint32_t,UInt32Vector,
    None,Float64Matrix,Int64Vector,Int64Matrix,Float32Tensor,Float64Tensor,Complex32Tensor,Complex64Tensor,
    BoolVector,BoolTensor,Int64Tensor,std::int64_t,Complex64Vector,Int32Tensor,Int32Matrix,EventGroups>;
}
class Value:public detail::ValueStorage {
    using Storage=detail::ValueStorage;
public:
    // Runtime values deliberately have non-constexpr construction. This also
    // avoids GCC13.1 PR109678 exponential evaluation of late variant members.
    Value():Storage(){}
    Value(const Value&)=default;
    Value(Value&&) noexcept=default;
    Value& operator=(const Value&)=default;
    Value& operator=(Value&&) noexcept=default;
    template<class T> requires (!std::is_same_v<std::remove_cvref_t<T>,Value> && std::is_constructible_v<Storage,T>)
    Value(T&& value):Storage(std::forward<T>(value)){}
    template<class T,class... Args>
    explicit Value(std::in_place_type_t<T> tag,Args&&... args):Storage(tag,std::forward<Args>(args)...){}
    template<std::size_t Index,class... Args>
    explicit Value(std::in_place_index_t<Index> tag,Args&&... args):Storage(tag,std::forward<Args>(args)...){}
    template<class T> requires (!std::is_same_v<std::remove_cvref_t<T>,Value> && std::is_assignable_v<Storage&,T>)
    Value& operator=(T&& value){static_cast<Storage&>(*this)=std::forward<T>(value);return *this;}
};
enum class ValueType {Float32,Float64,Int32,Bool,Utf8,Float32Vector,Float64Vector,
    Int32Vector,Utf8Vector,Float32Matrix,Complex32Vector,UInt32,UInt32Vector,
    None,Float64Matrix,Int64Vector,Int64Matrix,Float32Tensor,Float64Tensor,Complex32Tensor,Complex64Tensor,
    BoolVector,BoolTensor,Int64Tensor,Int64,Complex64Vector,Int32Tensor,Int32Matrix,EventGroups};
ValueType value_type(const Value&) noexcept;
std::string_view value_type_name(ValueType) noexcept;
// Counts logical scalars, complex values and UTF-8 bytes; transport bound only.
bool value_elements(const Value&,std::size_t&) noexcept;
// Cold shape introspection: ragged rows expose only the outer coordinate.
bool value_shape(const Value&,std::vector<std::size_t>&);
using Settings=std::map<std::string,Value>;
struct NamedValue {std::string name;Value value;};
struct Axis {std::string name,unit;std::vector<double> coordinates;};
struct Output {std::string name;Value value;std::vector<Axis> axes;};
}
