// SPDX-License-Identifier: AGPL-3.0-or-later
#include "essentia_schema.h"
#include <mir_reference_ports/source_catalogue.h>
#include <array>
#include <type_traits>
namespace mir_native_execution::essentia_detail {
namespace {
es::Parameter parameter(const rt::Value& value) {
    return std::visit([](const auto& item)->es::Parameter {
        using T=std::decay_t<decltype(item)>;
        if constexpr(std::is_constructible_v<es::Parameter,T>)return es::Parameter(item);
        else throw rt::SourceError("ParameterType","unsupported exact Essentia parameter type");
    },value);
}
rt::ValueType type(es::PortType source) {
    constexpr std::array types{rt::ValueType::Float32,rt::ValueType::Int32,rt::ValueType::Bool,
        rt::ValueType::Utf8,rt::ValueType::Float32Vector,rt::ValueType::Float32Matrix,
        rt::ValueType::Int32Vector,rt::ValueType::Utf8Vector,rt::ValueType::Complex32Vector};
    if(static_cast<std::size_t>(source)>=types.size())throw rt::SourceError("SourceSchema","unknown native port type");
    return types[static_cast<std::size_t>(source)];
}
}
es::Parameters parameters(const rt::Settings& settings) {
    es::Parameters result;
    for(const auto& [name,value]:settings)result.emplace(name,parameter(value));
    return result;
}
es::Value input_value(const rt::Value& value) {
    return std::visit([](const auto& item)->es::Value {
        using T=std::decay_t<decltype(item)>;
        if constexpr(std::is_constructible_v<es::Value,T>)return es::Value(item);
        else throw rt::SourceError("InputType","unsupported exact Essentia input type");
    },value);
}
rt::MethodDescription describe(const Method& method,const es::Parameters& parameters,const es::ExecutionOptions& options) {
    const auto source=es::make_processor(method.source,parameters,options)->description();
    rt::MethodDescription result;
    result.kind=method.kind;result.source_name=method.source;result.library="essentia";
    result.revision=mir_reference_ports::source_pin(mir_reference_ports::SourceLibrary::Essentia)->revision;
    result.mode=method.mode;result.native_reset=rt::NativeReset::DelegateOnly;
    for(const auto& port:source.typed_inputs)result.inputs.push_back({port.name,type(port.type)});
    for(const auto& port:source.typed_outputs)result.outputs.push_back({port.name,type(port.type)});
    return result;
}
}
