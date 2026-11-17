// SPDX-License-Identifier: AGPL-3.0-or-later
// Generic counterparts of rhythm private helpers are centralized here pending
// its owning handover and forwarding migration; see migration_manifest.json.
#include <mir_native_binding_support/support.h>
#include <algorithm>
#include <functional>
namespace mir_native_binding_support {
using namespace signal_contracts;using namespace dataflow_runtime;
const domain::ProcessingParameterValue* parameter(const dataflow_runtime::NumericOperationNodeView& node,std::string_view key) noexcept {
    const auto* values=node.parameters?std::get_if<domain::TransformProcessingParameters>(node.parameters):nullptr;
    if(!values)return nullptr;for(const auto& item:values->values)if(item.key==key)return &item.value;return nullptr;
}
namespace {
template<class Integer> bool read_integer(const dataflow_runtime::NumericOperationNodeView& node,std::string_view key,Integer fallback,Integer& out) noexcept {
    const auto* found=parameter(node,key);if(!found){out=fallback;return true;}
    const auto* literal=std::get_if<NumericLiteral>(found);if(!literal)return false;
    return std::visit([&](auto number){using T=decltype(number);if constexpr(!std::is_integral_v<T>)return false;
        else{if(!std::in_range<Integer>(number))return false;out=Integer(number);return true;}},*literal);
}
}
bool integer_parameter(const dataflow_runtime::NumericOperationNodeView& node,std::string_view key,std::size_t fallback,std::size_t& out) noexcept {return read_integer(node,key,fallback,out);}
bool signed_integer_parameter(const dataflow_runtime::NumericOperationNodeView& node,std::string_view key,std::int64_t fallback,std::int64_t& out) noexcept {return read_integer(node,key,fallback,out);}
bool boolean_parameter(const dataflow_runtime::NumericOperationNodeView& node,std::string_view key,bool fallback,bool& out) noexcept {
    const auto* found=parameter(node,key);if(!found){out=fallback;return true;}auto* value=std::get_if<bool>(found);if(!value)return false;out=*value;return true;
}
bool string_parameter(const dataflow_runtime::NumericOperationNodeView& node,std::string_view key,std::string_view fallback,std::string_view& out) noexcept {
    const auto* found=parameter(node,key);if(!found){out=fallback;return true;}auto* value=std::get_if<std::string>(found);if(!value)return false;out=*value;return true;
}
bool numeric_port(const dataflow_runtime::NumericOperationNodeView& node,bool input,domain::PortId id,NumericBufferContract& out) noexcept {
    for(auto port:input?node.inputs:node.outputs){if(port.id==id){out=port.contract;return true;}}return false;
}
const NumericOperationInput* input_at(std::span<const NumericOperationInput> inputs,domain::PortId port) noexcept {for(const auto& input:inputs)if(input.port==port)return &input;return nullptr;}
NumericOperationOutput* output_at(std::span<NumericOperationOutput> outputs,domain::PortId port) noexcept {for(auto& output:outputs)if(output.port==port)return &output;return nullptr;}
void invalidate_outputs(std::span<NumericOperationOutput> outputs) noexcept {for(auto& output:outputs){output.status=Status::unavailable;output.origin={};}}
NumericOperationOrigin frame_origin(const NumericOperationInput* input,bool enabled) noexcept {
    return input?numeric_operation_origin(input->origin,enabled?NumericOperationPublication::Frame:
        NumericOperationPublication::DisabledFrame):NumericOperationOrigin{};
}
bool fixed_mono_shape(const NumericBufferContract& c,DType dtype,Rank rank,std::size_t rows,std::size_t columns) noexcept {
    return c.dtype==dtype && c.shape.rank==rank && c.plane_count==1 && c.representation.encoding==StorageEncoding::Native &&
        c.representation.layout==ChannelLayout::Planar && !c.representation.valid_bits && c.shape.extents[0]==ExtentBounds{rows,rows} && c.shape.extents[1]==ExtentBounds{columns,columns};
}
namespace {
bool overlaps(std::span<const std::byte> a,std::span<const std::byte> b) noexcept {
    if(a.empty() || b.empty())return false;std::less<const std::byte*> before;
    return before(a.data(),b.data()+b.size()) && before(b.data(),a.data()+a.size());
}
}
bool disjoint_operation_buffers(std::span<const NumericOperationInput> inputs,std::span<const NumericOperationOutput> outputs) noexcept {
    for(std::size_t i=0;i<outputs.size();++i){for(const auto& input:inputs)if(overlaps(input.value.storage,outputs[i].value.storage))return false;
        for(std::size_t j=0;j<i;++j)if(overlaps(outputs[i].value.storage,outputs[j].value.storage))return false;}
    return true;
}
bool equal_frame_identity(const NumericOperationInput& a,const NumericOperationInput& b) noexcept {
    return numeric_operation_same_step(a.origin,b.origin) && numeric_operation_same_coordinates(a.origin,b.origin);
}
}
