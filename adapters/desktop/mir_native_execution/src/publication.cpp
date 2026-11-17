// SPDX-License-Identifier: AGPL-3.0-or-later
#include <mir_native_execution/publication.h>
#include <mir_native_binding_support/typed_io.h>
#include <algorithm>
#include <type_traits>
namespace mir_native_execution {
namespace {
using signal_contracts::Status;
namespace rt=mir_native_runtime;
Status coordinate_axis(std::span<const double> values,dataflow_runtime::NumericOperationOutput& output,std::size_t axis,std::size_t count) {
    if(!output.coordinates.available(axis))return values.empty()?Status::ok:Status::incompatible_contract;
    if(values.size()!=count)return Status::incompatible_contract;
    auto status=dataflow_runtime::numeric_operation_axis(output,axis,count);if(status!=Status::ok)return status;
    for(std::size_t i=0;i<values.size();++i){status=dataflow_runtime::numeric_operation_coordinate(output,axis,i,values[i]);if(status!=Status::ok)return status;}
    return Status::ok;
}
Status coordinates(const rt::Output& source,dataflow_runtime::NumericOperationOutput& destination,std::size_t rows,std::size_t columns) {
    if(source.axes.size()>2 || !destination.value.contract)return Status::incompatible_contract;
    const std::array counts{rows,columns};
    for(std::size_t axis=0;axis<2;++axis){
        const std::span<const double> values=axis<source.axes.size()?std::span<const double>(source.axes[axis].coordinates):std::span<const double>{};
        const auto status=coordinate_axis(values,destination,axis,counts[axis]);if(status!=Status::ok)return status;
    }
    return Status::ok;
}
template<class T> Status write(const rt::Output& source,std::span<const T> values,std::size_t rows,std::size_t columns,signal_contracts::Rank rank,
    const dataflow_runtime::NumericOperationOrigin& origin,dataflow_runtime::NumericOperationOutput& destination,const signal_contracts::FrameLimits& limits,signal_contracts::ValueDomain domain) {
    const auto* c=destination.value.contract;
    if(!c || c->dtype!=signal_contracts::dtype_of<T>() || c->shape.rank!=rank)return Status::incompatible_contract;
    destination.value.actual={rows,columns};
    auto status=coordinates(source,destination,rows,columns);if(status!=Status::ok)return status;
    return mir_native_binding_support::write_values(destination,values,rows,columns,origin,limits,domain);
}
template<class T> Status publish(const rt::Output& source,const T& value,const dataflow_runtime::NumericOperationOrigin& origin,dataflow_runtime::NumericOperationOutput& output,
    const signal_contracts::FrameLimits& limits,signal_contracts::ValueDomain domain) {
    if constexpr(std::is_arithmetic_v<T> && !std::is_same_v<T,bool>)return write(source,std::span<const T>(&value,1),1,1,signal_contracts::Rank::Scalar,origin,output,limits,domain);
    else if constexpr(std::is_same_v<T,rt::Float32Vector> || std::is_same_v<T,rt::Float64Vector> || std::is_same_v<T,rt::Int32Vector> || std::is_same_v<T,rt::UInt32Vector>)
        return write(source,std::span(value),value.size(),1,signal_contracts::Rank::Vector,origin,output,limits,domain);
    else return Status::incompatible_contract;
}
Status matrix(const rt::Output& source,const rt::Float32Matrix& value,const dataflow_runtime::NumericOperationOrigin& origin,dataflow_runtime::NumericOperationOutput& output,
    const signal_contracts::FrameLimits& limits,signal_contracts::ValueDomain domain) {
    const auto columns=value.empty()?0:value.front().size();std::vector<float> flat;
    for(const auto& row:value){if(row.size()!=columns)return Status::incompatible_contract;flat.insert(flat.end(),row.begin(),row.end());}
    return write(source,std::span<const float>(flat),value.size(),columns,signal_contracts::Rank::Matrix,origin,output,limits,domain);
}
Status complex(const rt::Output& source,const rt::Complex32Vector& value,const dataflow_runtime::NumericOperationOrigin& origin,dataflow_runtime::NumericOperationOutput& output,
    const signal_contracts::FrameLimits& limits,signal_contracts::ValueDomain domain) {
    if(!output.value.contract || output.value.contract->shape.extents[1]!=signal_contracts::ExtentBounds{2,2})return Status::incompatible_contract;
    std::vector<float> flat;for(const auto& item:value){flat.push_back(item.real());flat.push_back(item.imag());}
    return write(source,std::span<const float>(flat),value.size(),2,signal_contracts::Rank::Matrix,origin,output,limits,domain);
}
}
Status publish_numeric(const rt::Output& source,dataflow_runtime::NumericOperationOrigin origin,dataflow_runtime::NumericOperationOutput& output,
    const signal_contracts::FrameLimits& limits,signal_contracts::ValueDomain domain) {
    output.status=Status::unavailable;output.origin={};
    auto status=std::visit([&](const auto& value){
        using T=std::decay_t<decltype(value)>;
        if constexpr(std::is_same_v<T,rt::Float32Matrix>)return matrix(source,value,origin,output,limits,domain);
        else if constexpr(std::is_same_v<T,rt::Complex32Vector>)return complex(source,value,origin,output,limits,domain);
        else return publish(source,value,origin,output,limits,domain);
    },source.value);
    if(status!=Status::ok){output.status=Status::unavailable;output.origin={};}
    return status;
}
}
