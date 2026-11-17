// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <mir_native_binding_support/support.h>
namespace mir_native_binding_support {
using signal_contracts::Status;
Status validate_input(const dataflow_runtime::NumericOperationInput&,const signal_contracts::NumericBufferContract&,
    const signal_contracts::FrameLimits&,signal_contracts::ValueDomain) noexcept;
Status validate_output(const dataflow_runtime::NumericOperationOutput&,const signal_contracts::FrameLimits&) noexcept;
namespace detail {
inline Status matrix_extent(std::size_t rows,std::size_t columns,std::size_t elements) noexcept {
    if(columns && rows>SIZE_MAX/columns)return Status::overflow;return elements==rows*columns?Status::ok:Status::invalid_argument;
}
template<class T> Status read_row(const signal_contracts::NumericBufferView& view,std::size_t row,std::span<T> values) noexcept {
    for(std::size_t column=0;column<values.size();++column){auto status=signal_contracts::load_element(view,{0,row,column},values[column]);if(status!=Status::ok)return status;}return Status::ok;
}
template<class T> Status read_matrix(const signal_contracts::NumericBufferView& view,std::span<T> values) noexcept {
    auto columns=view.actual[1];for(std::size_t row=0;row<view.actual[0];++row){auto status=read_row(view,row,values.subspan(row*columns,columns));if(status!=Status::ok)return status;}return Status::ok;
}
template<class T> Status write_row(signal_contracts::MutableNumericBufferView& view,std::size_t row,std::span<const T> values) noexcept {
    for(std::size_t column=0;column<values.size();++column){auto status=signal_contracts::store_element(view,{0,row,column},values[column]);if(status!=Status::ok)return status;}return Status::ok;
}
template<class T> Status write_matrix(signal_contracts::MutableNumericBufferView& view,std::span<const T> values) noexcept {
    auto columns=view.actual[1];for(std::size_t row=0;row<view.actual[0];++row){auto status=write_row(view,row,values.subspan(row*columns,columns));if(status!=Status::ok)return status;}return Status::ok;
}
template<class T> bool finite(std::span<const T> values) noexcept {for(T value:values)if(!std::isfinite(value))return false;return true;}
}
template<class T> Status read_values(const dataflow_runtime::NumericOperationInput& input,const signal_contracts::NumericBufferContract& expected,
    std::span<T> destination,const signal_contracts::FrameLimits& limits,signal_contracts::ValueDomain values) noexcept {
    auto status=validate_input(input,expected,limits,values);if(status!=Status::ok)return status;
    status=detail::matrix_extent(input.value.actual[0],input.value.actual[1],destination.size());if(status!=Status::ok)return status;
    return detail::read_matrix(input.value,destination);
}
template<class T> Status write_values(dataflow_runtime::NumericOperationOutput& output,std::span<const T> values,std::size_t rows,std::size_t columns,
    const dataflow_runtime::NumericOperationOrigin& origin,const signal_contracts::FrameLimits& limits,signal_contracts::ValueDomain domain) noexcept {
    auto status=detail::matrix_extent(rows,columns,values.size());if(status!=Status::ok)return status;
    output.value.actual={rows,columns};status=validate_output(output,limits);if(status!=Status::ok)return status;
    if(domain==signal_contracts::ValueDomain::FiniteOnly && !detail::finite(values))return Status::invalid_argument;
    status=detail::write_matrix(output.value,values);if(status!=Status::ok)return status;
    output.origin=origin;output.status=Status::ok;return Status::ok;
}
}
