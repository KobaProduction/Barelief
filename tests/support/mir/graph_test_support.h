// Strict support for the actual prepared B graph lifecycle/typed-output tests.
#pragma once
#include <dataflow_runtime/numeric_operation_binding.h>
#include <mir_classical_graph/factory.h>
#include <mir_classical_bindings/factories.h>
#include <mir_graph_adapters/profile.h>
#include <mir_native_binding_support/typed_io.h>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
namespace mir_classical_test {
using namespace dataflow_runtime;using namespace signal_contracts;namespace native=mir_native_runtime;
inline void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
inline NumericRuntimeProfile profile(){
    NumericRuntimeProfile p;p.admission={64,64,32,32,100000,1000000,{1,1024,100000,100000,4096,4096}};
    p.resources.maximum={10000000,10000000,10000000,100000};p.resources.max_peak_bytes=100000000;return p;
}
inline NumericContract contract(native::ValueType type,std::size_t count){
    static constexpr std::uint32_t channels[]{1};NumericContract c;c.channel_order=channels;
    c.dtype=type==native::ValueType::UInt32?DType::UInt32:DType::Float32;
    c.shape.rank=type==native::ValueType::Float32Vector?Rank::Vector:Rank::Scalar;
    c.shape.axes={c.shape.rank==Rank::Vector?Axis::Bin:Axis::None,Axis::None};
    c.shape.extents={ExtentBounds{count,count},ExtentBounds{1,1}};return c;
}
inline domain::ProcessingPort port(domain::PortId id,bool input,const NumericContract& c,const FrameLimits& limits){
    domain::ProcessingPort p;p.id=id;p.direction=input?domain::PortDirection::Input:domain::PortDirection::Output;
    check(domain::own_processing_contract(c,limits,100000,p.contract)==Status::ok,"own graph contract");return p;
}
struct AubioGeometry {
    std::uint32_t frame=64,hop=16,rate=48000;
    std::size_t bins() const noexcept {return frame/2+1;}
};
inline native::Settings settings(AubioGeometry g={}){
    return {{"frame_size",g.frame},{"hop_size",g.hop},{"sample_rate",g.rate}};
}
inline void input_ports(domain::ConfiguredProcessingNode& n,const native::MethodDescription& d,
                         const NumericRuntimeProfile& p,AubioGeometry g){
    for(std::size_t i=0;i<d.inputs.size();++i){
        const auto type=d.inputs[i].type;
        const auto count=type==native::ValueType::Float32?std::size_t{1}:d.inputs[i].name=="pcm"?g.hop:g.bins();
        n.inputs.push_back(port(domain::PortId(i),true,contract(type,count),p.admission.frame));
    }
}
inline void output_ports(domain::ConfiguredProcessingNode& n,const native::MethodDescription& d,
                          const NumericRuntimeProfile& p,AubioGeometry g){
    for(std::size_t i=0;i<d.outputs.size();++i){
        const auto type=d.outputs[i].type;
        n.outputs.push_back(port(domain::PortId(i),false,contract(type,type==native::ValueType::Float32Vector?g.bins():1),p.admission.frame));
    }
}
inline domain::ConfiguredProcessingNode node(const native::MethodDescription& d,const NumericRuntimeProfile& p,
                                           AubioGeometry g={}){
    domain::ConfiguredProcessingNode n;n.id=1;n.kind=d.kind;domain::TransformProcessingParameters values;
    for(auto item:{std::pair{"frame_size",g.frame},{"hop_size",g.hop},{"sample_rate",g.rate}})
        values.values.push_back({item.first,NumericLiteral(std::uint64_t(item.second))});
    n.parameters=std::move(values);input_ports(n,d,p,g);output_ports(n,d,p,g);return n;
}
struct Buffers {
    std::vector<NumericBufferContract> inputs,outputs;std::vector<std::vector<float>> in_data;std::vector<std::vector<std::byte>> out_data;
    std::vector<std::array<PlaneLayout,1>> in_planes,out_planes;std::vector<NumericOperationInput> in;std::vector<NumericOperationOutput> out;
    explicit Buffers(const domain::ConfiguredProcessingNode& n){
        const auto factory_node=numeric_operation_node(n);
        for(const auto& port:factory_node.inputs)inputs.push_back(port.contract);
        for(const auto& port:factory_node.outputs)outputs.push_back(port.contract);
        for(const auto& c:inputs){in_data.emplace_back(c.shape.extents[0].minimum,.1f);in_planes.push_back({{{0,{sizeof(float),0}}}});}
        for(const auto& c:outputs){out_data.emplace_back(c.shape.extents[0].minimum*4);out_planes.push_back({{{0,{4,0}}}});}
        bind();
    }
    void bind(){
        for(std::size_t i=0;i<inputs.size();++i){NumericOperationInput x;x.port=domain::PortId(i);x.value={&inputs[i],std::as_bytes(std::span(in_data[i])),in_planes[i],{in_data[i].size(),1}};x.status=Status::ok;in.push_back(x);}
        for(std::size_t i=0;i<outputs.size();++i){NumericOperationOutput x;x.port=domain::PortId(i);x.value={&outputs[i],out_data[i],out_planes[i],{outputs[i].shape.extents[0].minimum,1}};out.push_back(x);}
    }
    std::vector<native::NamedValue> values(const native::MethodDescription& d) const {
        std::vector<native::NamedValue> out;
        for(std::size_t i=0;i<in_data.size();++i)out.push_back({d.inputs[i].name,d.inputs[i].type==native::ValueType::Float32?native::Value(in_data[i][0]):native::Value(in_data[i])});return out;
    }
    void signal(std::size_t frame){
        for(std::size_t input=0;input<in_data.size();++input)for(std::size_t i=0;i<in_data[input].size();++i)in_data[input][i]=float(.15*std::sin(.17*double(frame*16+i))+.03*double(i%3));
    }
};
inline void compare_float(const NumericOperationOutput& output,float expected,std::size_t row){
    float actual=0;check(load_element(output.value.view(),{0,row,0},actual)==Status::ok && (actual==expected || (std::isnan(actual) && std::isnan(expected))),"prepared Float32 matches cold source");
}
inline void compare_one(const native::Value& expected,const NumericOperationOutput& output){
    if(auto* value=std::get_if<std::uint32_t>(&expected)){std::uint32_t actual=0;check(load_element(output.value.view(),{0,0,0},actual)==Status::ok && actual==*value,"UInt32 getter exact");}
    else if(auto* value=std::get_if<float>(&expected))compare_float(output,*value,0);
    else if(auto* values=std::get_if<std::vector<float>>(&expected)){for(std::size_t j=0;j<values->size();++j)compare_float(output,(*values)[j],j);}
    else check(false,"unexpected B graph output type");
}
inline void compare(const std::vector<native::Output>& expected,const Buffers& b){
    check(expected.size()==b.out.size(),"complete graph/cold output set");
    for(std::size_t i=0;i<expected.size();++i){check(b.out[i].status==Status::ok,"prepared output available");compare_one(expected[i].value,b.out[i]);}
}
}
