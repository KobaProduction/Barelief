#include <core_app/numeric_shared_rhythm_frontend.h>
#include <dsp_kernels/window_math.h>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <type_traits>

namespace rhythm_frontend {
namespace {
using namespace domain;
using namespace signal_contracts;
using examples::Builder;
using examples::transform;
void connect(Builder& b,Port from,NodeId to,PortId input=0) {
    b.connect(from.node,to,from.port,input);
}
void converter(Builder& b,NodeId id,Port from,bool integer) {
    b.chain(id,"Converter",from.node,{},from.port);
    auto data=b.output(from.node,from.port).view();auto output=std::get<NumericContract>(data);
    output.dtype=integer?DType::Int16:DType::Float32;
    output.representation.normalization=integer?Normalization::SignedUnit:Normalization::FloatUnit;
    output.representation.alignment=integer?alignof(std::int16_t):alignof(float);
    auto& policy=std::get<ConverterProcessingParameters>(b.node(id).parameters).policy;
    policy.scaling.mode=integer?ScaleMode::PcmDenormalize:ScaleMode::PcmNormalize;
    policy.precision_loss=PrecisionLoss::AllowDeclared;policy.overflow=Overflow::Saturate;
    if(own_processing_contract(output,b.limits.frame,b.limits.max_owned_metadata_bytes,b.node(id).outputs[0].contract)!=Status::ok)
        throw std::runtime_error("Shared frontend PCM conversion contract");
    b.derive(id);
}
Port q15_input(Builder& b,NodeId id,Port pcm) {
    const auto data=b.output(pcm.node,pcm.port).view();const auto* c=std::get_if<NumericContract>(&data);
    if(!c || c->channel_order.size()!=1 || c->shape.rank!=Rank::Vector || c->shape.axes[0]!=Axis::Sample ||
       (c->dtype!=DType::Float32 && c->dtype!=DType::Int16))throw std::invalid_argument("Shared frontend requires mono PCM");
    if(c->dtype==DType::Int16)return pcm;
    converter(b,id,pcm,true);return {id,0};
}
void framing(Builder& b,Port pcm,Port fs,const Profile& p,NodeId id) {
    const auto q15=q15_input(b,id,pcm);
    b.chain(id+1,"PcmResampler",q15.node,transform({{"mode",std::string{"speex_q15"}},
        {"output_rate",NumericLiteral{std::uint64_t(p.sample_rate)}},{"quality",NumericLiteral{std::uint64_t{5}}}}),q15.port);
    connect(b,fs,id+1,input_sample_rate_input);
    b.chain(id+2,"FrameBuffer",id+1,transform({{"size",NumericLiteral{std::uint64_t(p.fft_size)}},
        {"hop_samples",NumericLiteral{std::uint64_t(p.hop_samples)}}}));
    converter(b,id+3,{id+2,0},false);
    b.chain(id+4,"ArrayLength",id+2);
    b.chain(id+5,"WindowFunction",id+4,transform({{"size",NumericLiteral{std::uint64_t(p.fft_size)}},
        {"function",p.window_function},{"periodic",p.periodic}}));
    b.add(id+6,"ArrayMultiply");b.connect(id+3,id+6);b.connect(id+5,id+6,0,1);b.derive(id+6);
}
void polar(Builder& b,NodeId id,NodeId fft,NodeId size,NodeId coefficients,NodeId fs,
    std::uint32_t sample_rate,std::string representation,bool normalize) {
    b.add(id,"AmplitudePhase",transform({{"include_dc",true},
        {"representation",std::move(representation)},{"normalize",normalize},{"real_endpoints",true},
        {"sample_rate",NumericLiteral{std::uint64_t(sample_rate)}}}));
    b.connect(fft,id);b.connect(fft,id,1,1);
    b.connect(size,id,0,window_size_input);b.connect(coefficients,id,0,window_coefficients_input);
    b.connect(fs,id,sample_rate_output,target_sample_rate_input);
    b.derive(id);
}
void spectra(Builder& b,NodeId id,const Profile& p) {
    b.chain(id+7,"RealFourier",id+6,transform({{"fft_size",NumericLiteral{std::uint64_t(p.fft_size)}}}));
    b.connect(id+4,id+7,0,window_size_input);
    polar(b,id+8,id+7,id+4,id+5,id+1,p.sample_rate,"magnitude",false);
    polar(b,id+9,id+7,id+4,id+5,id+1,p.sample_rate,"power",false);
    polar(b,id+10,id+7,id+4,id+5,id+1,p.sample_rate,"peak_amplitude",true);
}
void controls(Builder& b,NodeId id,const Profile& p) {
    b.add(id+12,"UInt32Constant",EndpointProcessingParameters{{{"value",NumericLiteral{std::uint64_t(p.hop_samples)}}}});
    b.number(id+13,double(p.sample_rate)/p.hop_samples,NumericUnit::Hertz);
    examples::add_frequency_step(b,id+1,id+4,id+14);
}
Port useful(Builder& b,NodeId id,Port source,const Profile& p) {
    b.chain(id,"IndexExtract",source.node,transform({
        {"mode",NumericLiteral{std::uint64_t{1}}},{"first",NumericLiteral{std::uint64_t{1}}},
        {"length",NumericLiteral{std::uint64_t(p.fft_size/2)}},{"preserve_bin_grid",true}}),source.port);
    return {id,0};
}
Ports ports(Builder& b,NodeId id,const Profile& p) {
    const auto out=endpoints(id);
    useful(b,out.useful_real.node,out.real,p);useful(b,out.useful_imaginary.node,out.imaginary,p);
    useful(b,out.useful_magnitude.node,out.magnitude,p);useful(b,out.useful_power.node,out.power,p);
    useful(b,out.useful_phase.node,out.phase,p);useful(b,out.useful_calibrated_amplitude.node,out.calibrated_amplitude,p);
    return out;
}
bool physical_profile_valid(const Profile& p) noexcept {
    dsp_kernels::WindowFunction window;
    return p.sample_rate>=8000 && p.sample_rate<=192000 && p.fft_size>=8 && p.fft_size<=65536 &&
        !(p.fft_size&(p.fft_size-1)) && p.hop_samples>0 && p.hop_samples<=p.fft_size &&
        dsp_kernels::parse_window_function(p.window_function,window);
}
bool same_port(Port a,Port b) noexcept {return a.node==b.node && a.port==b.port;}
const ProcessingParameterValue* profile_parameter(const ConfiguredProcessingNode& node,std::string_view key) noexcept {
    std::span<const ProcessingParameter> values;
    if(const auto* p=std::get_if<TransformProcessingParameters>(&node.parameters))values=p->values;
    else if(const auto* p=std::get_if<EndpointProcessingParameters>(&node.parameters))values=p->values;
    const ProcessingParameterValue* result=nullptr;
    for(const auto& p:values)if(p.key==key){if(result)return nullptr;result=&p.value;}
    return result;
}
bool profile_number(const ConfiguredProcessingNode& node,std::string_view key,double expected) noexcept {
    const auto* value=profile_parameter(node,key);const auto* literal=value?std::get_if<NumericLiteral>(value):nullptr;
    return literal && std::visit([&](auto x){
        if constexpr(std::is_floating_point_v<decltype(x)>)return std::isfinite(x) && x==decltype(x)(expected);
        else return double(x)==expected;
    },*literal);
}
bool profile_flag(const ConfiguredProcessingNode& node,std::string_view key,bool expected) noexcept {
    const auto* value=profile_parameter(node,key);const auto* flag=value?std::get_if<bool>(value):nullptr;return flag && *flag==expected;
}
std::string_view profile_text(const ConfiguredProcessingNode& node,std::string_view key) noexcept {
    const auto* value=profile_parameter(node,key);const auto* text=value?std::get_if<std::string>(value):nullptr;return text?std::string_view(*text):std::string_view{};
}
struct ProfileGraph {
    const NumericProcessingGraph& graph;
    const ConfiguredProcessingNode* node(NodeId id,std::string_view kind={}) const noexcept {
        if(id<0)return nullptr;const ConfiguredProcessingNode* result=nullptr;
        for(const auto& n:graph.nodes)if(n.id==id){if(result)return nullptr;result=&n;}
        return result && result->enabled && (kind.empty() || result->kind==kind)?result:nullptr;
    }
    std::optional<NumericContract> output(Port port) const noexcept {
        const auto* n=node(port.node);if(!n)return {};
        const ProcessingPort* result=nullptr;
        for(const auto& p:n->outputs)if(p.id==port.port){if(result)return {};result=&p;}
        if(!result || result->direction!=PortDirection::Output)return {};
        const auto view=result->contract.view();const auto* numeric=std::get_if<NumericContract>(&view);return numeric?std::optional<NumericContract>{*numeric}:std::nullopt;
    }
    std::optional<Port> input(NodeId id,PortId input) const noexcept {
        std::optional<Port> result;
        for(const auto& e:graph.edges)if(e.to==id && e.input_port==input){if(result)return {};result=Port{e.from,e.output_port};}
        return result && output(*result)?result:std::nullopt;
    }
    bool connected(NodeId id,PortId input,Port from) const noexcept {
        const auto source=this->input(id,input);return source && same_port(*source,from);
    }
    bool arity(NodeId id,std::size_t count) const noexcept {
        return std::count_if(graph.edges.begin(),graph.edges.end(),[&](const auto& e){return e.to==id;})==std::ptrdiff_t(count);
    }
    bool vector(Port port,std::size_t size,std::uint32_t rate=0) const noexcept {
        const auto c=output(port);return c && c->shape.rank==Rank::Vector && c->shape.extents[0].maximum==size && c->shape.extents[0].minimum<=size &&
            c->channel_order.size()==1 && (!rate || c->clock.sample_rate==rate);
    }
    bool scalar(Port port) const noexcept {
        const auto c=output(port);return c && c->shape.rank==Rank::Scalar && c->channel_order.size()==1;
    }
};
bool window_matches(const ConfiguredProcessingNode& node,const Profile& p) noexcept {
    dsp_kernels::WindowFunction actual,expected;const auto* value=profile_parameter(node,"periodic");
    const auto* periodic=value?std::get_if<bool>(value):nullptr;
    if(!periodic || !dsp_kernels::parse_window_function(profile_text(node,"function"),actual) || !dsp_kernels::parse_window_function(p.window_function,expected))return false;
    if(actual==expected && *periodic==p.periodic)return true;
    for(std::size_t i=0;i<p.fft_size;++i)
        if(dsp_kernels::window_coefficient(i,p.fft_size,actual,*periodic)!=dsp_kernels::window_coefficient(i,p.fft_size,expected,p.periodic))return false;
    return true;
}
struct ProfileMatch {
    ProfileGraph g;const Ports& o;const Profile& p;
    bool bound() const noexcept {
        const std::array ports{o.pcm,o.unwindowed_pcm,o.windowed_pcm,o.coefficients,o.sample_rate,o.fft_size,o.hop_samples,o.frame_rate,o.bin_hz,
            o.real,o.imaginary,o.dc,o.magnitude,o.power,o.phase,o.useful_real,o.useful_imaginary,o.useful_magnitude,o.useful_power,o.useful_phase,o.calibrated_amplitude,o.useful_calibrated_amplitude};
        return std::all_of(ports.begin(),ports.end(),[&](Port x){return g.output(x).has_value();});
    }
    bool sampling() const noexcept {
        const auto* rs=g.node(o.pcm.node,"PcmResampler");const auto c=g.output(o.pcm);
        return rs && o.pcm.port==0 && same_port(o.sample_rate,{rs->id,sample_rate_output}) && g.scalar(o.sample_rate) &&
            c && c->shape.rank==Rank::Vector && c->clock.sample_rate==p.sample_rate && c->dtype==DType::Int16 &&
            profile_number(*rs,"output_rate",p.sample_rate) && profile_number(*rs,"quality",5) && profile_text(*rs,"mode")=="speex_q15" &&
            g.arity(rs->id,2) && g.input(rs->id,0) && g.input(rs->id,input_sample_rate_input);
    }
    const ConfiguredProcessingNode* frame() const noexcept {
        const auto* converted=g.node(o.unwindowed_pcm.node,"Converter");
        if(!converted || o.unwindowed_pcm.port || !g.arity(converted->id,1) || !g.vector(o.unwindowed_pcm,p.fft_size,p.sample_rate))return nullptr;
        const auto source=g.input(converted->id,0);if(!source || source->port)return nullptr;
        const auto* frame=g.node(source->node,"FrameBuffer");if(!frame)return nullptr;
        return g.arity(frame->id,1) && g.connected(frame->id,0,o.pcm) && g.vector(*source,p.fft_size,p.sample_rate) &&
            profile_number(*frame,"size",p.fft_size) && profile_number(*frame,"hop_samples",p.hop_samples)?frame:nullptr;
    }
    bool window(const ConfiguredProcessingNode& frame) const noexcept {
        const auto* length=g.node(o.fft_size.node,"ArrayLength");const auto* window=g.node(o.coefficients.node,"WindowFunction");
        const auto* product=g.node(o.windowed_pcm.node,"ArrayMultiply");
        return length && o.fft_size.port==0 && g.scalar(o.fft_size) && g.arity(length->id,1) && g.connected(length->id,0,{frame.id,0}) &&
            window && o.coefficients.port==0 && g.arity(window->id,1) && g.connected(window->id,0,o.fft_size) &&
            profile_number(*window,"size",p.fft_size) && window_matches(*window,p) && g.vector(o.coefficients,p.fft_size) &&
            product && o.windowed_pcm.port==0 && g.arity(product->id,2) && g.connected(product->id,0,o.unwindowed_pcm) &&
            g.connected(product->id,1,o.coefficients) && g.vector(o.windowed_pcm,p.fft_size,p.sample_rate);
    }
    bool transform() const noexcept {
        const auto* fft=g.node(o.real.node,"RealFourier");
        return fft && o.real.port==0 && same_port(o.imaginary,{fft->id,1}) &&
            g.arity(fft->id,2) && g.connected(fft->id,0,o.windowed_pcm) && g.connected(fft->id,window_size_input,o.fft_size) &&
            profile_number(*fft,"fft_size",p.fft_size) &&
            g.vector(o.real,p.fft_size/2+1) && g.vector(o.imaginary,p.fft_size/2+1);
    }
    bool polar(Port output,std::string_view representation,bool normalize) const noexcept {
        const auto* node=g.node(output.node,"AmplitudePhase");
        return node && output.port==0 && g.arity(node->id,5) && g.connected(node->id,0,o.real) && g.connected(node->id,1,o.imaginary) &&
            g.connected(node->id,window_size_input,o.fft_size) && g.connected(node->id,window_coefficients_input,o.coefficients) &&
            g.connected(node->id,target_sample_rate_input,o.sample_rate) && profile_number(*node,"sample_rate",p.sample_rate) &&
            profile_flag(*node,"include_dc",true) && profile_text(*node,"representation")==representation &&
            profile_flag(*node,"normalize",normalize) && profile_flag(*node,"real_endpoints",true) && g.vector(output,p.fft_size/2+1);
    }
    bool metadata() const noexcept {
        const auto* hop=g.node(o.hop_samples.node,"UInt32Constant");const auto* rate=g.node(o.frame_rate.node,"Number");
        const auto* bin=g.node(o.bin_hz.node,"FrequencyStep");
        return hop && !o.hop_samples.port && g.arity(hop->id,0) && g.scalar(o.hop_samples) && profile_number(*hop,"value",p.hop_samples) &&
            rate && !o.frame_rate.port && g.arity(rate->id,0) && g.scalar(o.frame_rate) && profile_number(*rate,"value",double(p.sample_rate)/p.hop_samples) &&
            bin && !o.bin_hz.port && g.scalar(o.bin_hz) && g.arity(bin->id,2) && g.connected(bin->id,0,o.sample_rate) && g.connected(bin->id,window_size_input,o.fft_size);
    }
    bool useful(Port output,Port full) const noexcept {
        const auto* node=g.node(output.node,"IndexExtract");
        return node && !output.port && g.arity(node->id,1) && g.connected(node->id,0,full) &&
            profile_number(*node,"mode",1) && profile_number(*node,"first",1) &&
            profile_number(*node,"length",p.fft_size/2) && profile_flag(*node,"preserve_bin_grid",true) &&
            g.vector(output,p.fft_size/2);
    }
    bool projections() const noexcept {
        return same_port(o.dc,{o.magnitude.node,2}) && g.scalar(o.dc) &&
            same_port(o.phase,{o.magnitude.node,1}) && polar(o.magnitude,"magnitude",false) && polar(o.power,"power",false) &&
            polar(o.calibrated_amplitude,"peak_amplitude",true) && useful(o.useful_real,o.real) && useful(o.useful_imaginary,o.imaginary) &&
            useful(o.useful_magnitude,o.magnitude) && useful(o.useful_power,o.power) && useful(o.useful_phase,o.phase) &&
            useful(o.useful_calibrated_amplitude,o.calibrated_amplitude);
    }
};

void reserve_ids(Builder& b,NodeId id) {
    if(id<0 || id>INT32_MAX-31)throw std::invalid_argument("Shared frontend node ID range");
    for(const auto& node:b.graph.nodes)if(node.id>=id && node.id<=id+31)
        throw std::invalid_argument("Shared frontend node IDs overlap existing graph");
}
}
bool matches_profile(const examples::Builder& b,const Ports& ports,const Profile& p) noexcept {
    if(!physical_profile_valid(p))return false;
    const ProfileMatch match{{b.graph},ports,p};if(!match.bound() || !match.sampling())return false;
    const auto* frame=match.frame();return frame && match.window(*frame) && match.transform() && match.metadata() && match.projections();
}

bool valid_profile(const Profile& p) noexcept {
    return physical_profile_valid(p) && std::isfinite(p.grid_refresh_seconds) && p.grid_refresh_seconds>0;
}
std::uint32_t frames_for_seconds(double seconds,const Profile& p) noexcept {
    if(!valid_profile(p) || !std::isfinite(seconds) || seconds<=0)return 0;
    const auto frames=std::ceil(seconds*double(p.sample_rate)/p.hop_samples);
    return frames>=1 && frames<=UINT32_MAX?std::uint32_t(frames):0;
}
std::uint32_t grid_refresh_frames(const Profile& p) noexcept {return frames_for_seconds(p.grid_refresh_seconds,p);}
Ports endpoints(NodeId id) noexcept {
    if(id<0 || id>INT32_MAX-31)return {};
    return {{id+1,0},{id+3,0},{id+6,0},{id+5,0},
        {id+1,sample_rate_output},{id+4,0},{id+12,0},{id+13,0},{id+14,0},
        {id+7,0},{id+7,1},{id+8,2},{id+8,0},{id+9,0},{id+8,1},
        {id+15,0},{id+16,0},{id+17,0},{id+18,0},{id+19,0},{id+10,0},{id+20,0}};
}
Ports append(examples::Builder& b,Port pcm,Port fs,const Profile& p,NodeId id) {
    if(!valid_profile(p) || !grid_refresh_frames(p))throw std::invalid_argument("Invalid shared frontend profile");
    reserve_ids(b,id);framing(b,pcm,fs,p,id);spectra(b,id,p);controls(b,id,p);
    return ports(b,id,p);
}
examples::Builder make(const Profile& p,std::uint32_t source_rate,std::uint32_t packet_samples) {
    if(!valid_profile(p) || !packet_samples)throw std::invalid_argument("Invalid shared frontend source profile");
    Builder b({source_rate,p.fft_size,packet_samples,512});
    const auto divisor=std::gcd(p.hop_samples,p.sample_rate);
    b.graph.graph_id="shared-rhythm-frontend";b.graph.execution_interval={p.hop_samples/divisor,p.sample_rate/divisor};
    b.add(1,"AudioSource",EndpointProcessingParameters{{{"output_count",NumericLiteral{std::uint64_t{1}}}}});
    const auto pcm=b.output(1).view();auto c=std::get<NumericContract>(pcm);
    c.unit=NumericUnit::NormalizedAmplitude;c.representation.normalization=Normalization::FloatUnit;c.shape.extents[0].minimum=1;
    if(own_processing_contract(c,b.limits.frame,b.limits.max_owned_metadata_bytes,b.node(1).outputs[0].contract)!=Status::ok)
        throw std::invalid_argument("Shared frontend source contract");
    append(b,{1,0},{1,sample_rate_output},p);return b;
}
NumericExampleGraph example(const Profile& p) {
    auto b=make(p);const auto frontend=endpoints();
    b.chain(12000,"VectorLineView",frontend.useful_magnitude.node);
    NumericExampleGraph out{"shared-rhythm-frontend","Shared rhythm frontend",b.finish()};
    out.node_names={{12000,"Raw useful spectrum"}};return out;
}
}
