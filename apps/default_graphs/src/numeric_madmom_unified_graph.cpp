#include <core_app/numeric_madmom_unified_graph.h>
#include <dsp_kernels/log_frequency_filter_bank.h>
#include <dsp_kernels/onset_strength.h>
#include <dsp_kernels/interval_histogram.h>
#include <dsp_kernels/window_math.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace madmom_unified {
namespace {
using namespace domain;using namespace signal_contracts;
using rhythm_frontend::Port;using rhythm_frontend::Profile;using examples::Builder;using examples::transform;
void link(Builder& b,Port from,NodeId to,PortId port=0) {b.connect(from.node,to,from.port,port);}
void chain(Builder& b,NodeId id,std::string_view kind,Port from,ProcessingParameters p=TransformProcessingParameters{}) {
    b.chain(id,kind,from.node,std::move(p),from.port);
}
NumericArray array(std::span<const float> v) {return {std::vector<float>(v.begin(),v.end())};}
std::size_t frames(double seconds,const Profile& p) {
    const auto count=rhythm_frontend::frames_for_seconds(seconds,p);
    if(!count || count>65536)throw std::invalid_argument("madmom duration exceeds prepared frame bound");
    return count;
}
std::size_t smooth_bins(double seconds,const Profile& p) {
    if(!std::isfinite(seconds) || seconds<0 || seconds>3600)throw std::invalid_argument("madmom histogram smoothing duration");
    return std::max<std::size_t>(1,std::size_t(std::llround(seconds*double(p.sample_rate)/p.hop_samples)));
}
void validate_smoothing(const Config& c) {
    if(!std::isfinite(c.activation_smoothing_seconds) || c.activation_smoothing_seconds<0 || c.activation_smoothing_seconds>3600 ||
       !std::isfinite(c.crf_smoothing_seconds) || c.crf_smoothing_seconds<0 || c.crf_smoothing_seconds>3600)
        throw std::invalid_argument("madmom activation smoothing duration");
}
void validate(const Config& c,const Profile& p) {
    validate_smoothing(c);
    if(!std::isfinite(c.minimum_history_seconds) || c.minimum_history_seconds<0 || c.minimum_history_seconds>c.history_seconds)
        throw std::invalid_argument("madmom minimum context");
    if(!rhythm_frontend::valid_profile(p) || !frames(c.history_seconds,p) || !c.crf_candidates || c.crf_candidates>65536)
        throw std::invalid_argument("madmom profile");
    if(!std::isfinite(c.minimum_hz) || c.minimum_hz<=0 || !std::isfinite(c.maximum_hz) || c.maximum_hz<=c.minimum_hz ||
       !std::isfinite(c.bands_per_octave) || c.bands_per_octave<=0 || c.bands_per_octave>48)
        throw std::invalid_argument("madmom logarithmic filter geometry");
}
dsp_kernels::IntervalHistogramConfig histogram(const Config& c,const Profile& p,bool crf) {
    dsp_kernels::IntervalHistogramConfig h;
    if(!dsp_kernels::interval_histogram_parameters(float(p.sample_rate)/p.hop_samples,crf?c.crf_minimum_bpm:c.minimum_bpm,
        crf?c.crf_maximum_bpm:c.maximum_bpm,float(c.history_seconds),h))throw std::invalid_argument("madmom tempo interval grid");
    return h;
}
std::size_t bins(const Config& c,const Profile& p,bool crf=false) {
    const auto h=histogram(c,p,crf);return h.maximum_interval-h.minimum_interval+1;
}
void output(Builder& b,NodeId id,PortId port,Port source,std::size_t count,DType type=DType::Float32,
            std::size_t columns=1,bool matrix=false) {
    auto c=std::get<NumericContract>(b.output(source.node,source.port).view());
    c.dtype=type;c.semantic=Semantic::Numeric;c.quantity=Quantity::Unspecified;c.unit=NumericUnit::Values;c.clock={};c.coordinates={};
    c.history_element=Semantic::Numeric;c.representation={};
    c.representation.alignment=type==DType::UInt64?alignof(std::uint64_t):type==DType::Int64?alignof(std::int64_t):alignof(float);
    c.shape={matrix?Rank::Matrix:Rank::Vector,{Axis::Declared,matrix?Axis::Component:Axis::None},{{{0,count},{columns,columns}}}};
    OwnedProcessingContract owned;
    if(own_processing_contract(c,b.limits.frame,b.limits.max_owned_metadata_bytes,owned)!=Status::ok)throw std::invalid_argument("madmom output bound");
    b.node(id).outputs.push_back({port,PortDirection::Output,std::move(owned)});
}
void scalar_output(Builder& b,NodeId id,PortId port,Port source) {
    output(b,id,port,source,1,DType::Int64);
    auto c=std::get<NumericContract>(b.node(id).outputs.back().contract.view());c.shape.rank=Rank::Scalar;c.shape.axes={Axis::None,Axis::None};c.shape.extents[0]={1,1};
    if(own_processing_contract(c,b.limits.frame,b.limits.max_owned_metadata_bytes,b.node(id).outputs.back().contract)!=Status::ok)
        throw std::invalid_argument("madmom scalar diagnostic");
}
dsp_kernels::LogFrequencyFilterBank bank(const Config& c,const Profile& p) {
    std::vector<float> hz(p.fft_size/2);
    for(std::size_t i=0;i<hz.size();++i)hz[i]=float((i+1)*double(p.sample_rate)/p.fft_size);
    dsp_kernels::LogFrequencyFilterBank filters;
    const float high=std::min(c.maximum_hz,float(p.sample_rate)/2);
    if(high<=c.minimum_hz || !filters.prepare(hz,{c.bands_per_octave,c.minimum_hz,high,440,true,true}))
        throw std::invalid_argument("madmom logarithmic filters");
    return filters;
}
void projection_group(Builder& b,NodeId id,Port magnitude,const dsp_kernels::LogFrequencyFilterBank& filters,std::size_t width,std::size_t group,std::size_t group_size) {
    const auto first=group_size*group,count=std::min(group_size,filters.bands()-first);
    chain(b,id,"FilterMatrixProjection",magnitude,transform({{"weights",array(filters.weights().subspan(first*width,count*width))},
        {"centers_hz",array(filters.centers_hz().subspan(first,count))},{"compensated",false},{"square_input",false}}));
}
Port concatenate(Builder& b,NodeId id,Port left,Port right) {
    b.add(id,"ArrayConcat");link(b,left,id);link(b,right,id,1);b.derive(id);return {id,0};
}
Port project(Builder& b,Port magnitude,const dsp_kernels::LogFrequencyFilterBank& filters,const Profile& p,NodeId id) {
    const std::size_t width=p.fft_size/2,group_size=std::min<std::size_t>(32,max_numeric_array_values/width);
    const auto groups=(filters.bands()+group_size-1)/group_size;
    if(!groups || groups>64)throw std::invalid_argument("madmom filter group bound");
    Port previous;
    for(std::size_t i=0;i<groups;++i){
        const auto node=NodeId(id+100+i);projection_group(b,node,magnitude,filters,width,i,group_size);
        if(!i){previous={node,0};continue;}
        previous=concatenate(b,NodeId(id+163+i),previous,{node,0});
    }
    return previous;
}
std::size_t lag(const Profile& p) {
    dsp_kernels::WindowFunction function;dsp_kernels::parse_window_function(p.window_function,function);
    std::vector<float> window(p.fft_size);std::size_t result=0;
    for(std::size_t i=0;i<window.size();++i)window[i]=dsp_kernels::window_coefficient(i,p.fft_size,function,p.periodic);
    if(!dsp_kernels::spectral_difference_lag(window,float(p.hop_samples),.5f,result))throw std::invalid_argument("madmom overlap lag");
    return result;
}
TransformProcessingParameters tempo_parameters(const Config& c,const Profile& p,bool crf=false,std::size_t method=1) {
    return transform({{"method",NumericLiteral{std::uint64_t(method)}},{"frame_rate",NumericLiteral{float(p.sample_rate)/p.hop_samples}},
        {"minimum_bpm",NumericLiteral{crf?c.crf_minimum_bpm:c.minimum_bpm}},{"maximum_bpm",NumericLiteral{crf?c.crf_maximum_bpm:c.maximum_bpm}},
        {"history_seconds",NumericLiteral{float(c.history_seconds)}},{"minimum_history_seconds",NumericLiteral{float(c.minimum_history_seconds)}},{"alpha",NumericLiteral{c.alpha}},
        {"activation_smoothing_seconds",NumericLiteral{crf?c.crf_smoothing_seconds:c.activation_smoothing_seconds}},
        {"histogram_smoothing",NumericLiteral{std::uint64_t(smooth_bins(crf?c.crf_histogram_smoothing_seconds:c.histogram_smoothing_seconds,p))}}});
}
Port snapshot(Builder& b,Port source,NodeId history,NodeId stride,const Config& c,const Profile& p,bool matrix) {
    chain(b,history,matrix?"Spectrogram":"NumberAccumulator",source,HistoryProcessingParameters{frames(c.history_seconds,p),true});
    chain(b,stride,"FrameStride",{history,0},transform({{"every_n",NumericLiteral{std::uint64_t(rhythm_frontend::grid_refresh_frames(p))}},{"materialize",true}}));
    return {stride,0};
}
void analysis(Builder& b,NodeId id,Port source,const Config& c,const Profile& p,std::size_t method) {
    auto parameters=tempo_parameters(c,p,false,method);parameters.values.push_back({"interpolate",false});
    b.add(id,"TempoAnalysis",parameters);b.node(id).inputs.clear();b.node(id).outputs.clear();
    output(b,id,0,source,bins(c,p),DType::Float32,2,true);
    for(PortId i=1;i<4;++i)output(b,id,i,source,bins(c,p));link(b,source,id);
}
void tracker(Builder& b,NodeId id,Port source,const Config& c,const Profile& p,bool local) {
    auto parameters=tempo_parameters(c,p);parameters.values.push_back({"variable_tempo",local});
    parameters.values.push_back({"look_aside",NumericLiteral{c.look_aside}});parameters.values.push_back({"look_ahead_seconds",NumericLiteral{c.look_ahead_seconds}});
    b.add(id,"AdaptedBeatTrackingSequence",parameters);b.node(id).inputs.clear();b.node(id).outputs.clear();
    const auto count=std::max(frames(c.history_seconds,p),std::size_t(c.activation_smoothing_seconds*float(p.sample_rate)/p.hop_samples))+1;
    output(b,id,0,source,count);output(b,id,1,source,count,DType::UInt64);output(b,id,2,source,bins(c,p));link(b,source,id);
}
void crf(Builder& b,NodeId id,Port source,const Config& c,const Profile& p) {
    auto parameters=tempo_parameters(c,p,true);parameters.values.push_back({"interpolate",false});
    parameters.values.push_back({"interval_sigma",NumericLiteral{c.interval_sigma}});parameters.values.push_back({"num_candidates",NumericLiteral{std::uint64_t(c.crf_candidates)}});
    b.add(id,"AdaptedCrfBeatSequence",parameters);b.node(id).inputs.clear();b.node(id).outputs.clear();
    const auto effective=std::max(frames(c.history_seconds,p),std::size_t(c.crf_smoothing_seconds*float(p.sample_rate)/p.hop_samples));
    const auto count=std::max<std::size_t>(1,effective/histogram(c,p,true).minimum_interval);
    output(b,id,0,source,count);output(b,id,1,source,count,DType::UInt64);output(b,id,2,source,c.crf_candidates,DType::UInt64);
    output(b,id,3,source,c.crf_candidates);output(b,id,4,source,bins(c,p,true),DType::Float32,2,true);link(b,source,id);
}
void peaks(Builder& b,NodeId id,Port source,const Config& c,const Profile& p) {
    b.add(id,"ActivationPeakMatrix",transform({{"frame_rate",NumericLiteral{float(p.sample_rate)/p.hop_samples}},
        {"threshold",NumericLiteral{c.peak_threshold}},{"pre_maximum",NumericLiteral{std::uint64_t(frames(c.peak_pre_seconds,p))}},
        {"post_maximum",NumericLiteral{std::uint64_t(frames(c.peak_post_seconds,p))}}}));
    b.node(id).inputs.clear();b.node(id).outputs.clear();
    output(b,id,0,source,frames(c.history_seconds,p),DType::UInt64);output(b,id,1,source,frames(c.history_seconds,p),DType::UInt64);link(b,source,id);
}
void activation_history(Builder& b,Ports& out,const Config& c,const Profile& p,NodeId id) {
    const auto matrix=snapshot(b,out.superflux,id+18,id+19,c,p,true);out.history={id+18,0};
    chain(b,id+20,"MatrixTranspose",matrix);chain(b,id+21,"MatrixRow",{id+20,0},transform({{"row",NumericLiteral{std::uint64_t{0}}}}));
    out.snapshot={id+21,0};peaks(b,id+22,matrix,c,p);out.activation_peaks={id+22,0};
}

void phase_supports(TransformProcessingParameters& parameters,const dsp_kernels::LogFrequencyFilterBank& filters) {
    NumericArray first,count;
    for(const auto support:filters.supports()){first.values.push_back(float(support.first+1));count.values.push_back(float(support.count));}
    parameters.values.push_back({"support_first",std::move(first)});parameters.values.push_back({"support_count",std::move(count)});
}
void novelty(Builder& b,NodeId id,Port source,Port phase,const Config& c,const Profile& p,std::size_t method,
             const dsp_kernels::LogFrequencyFilterBank& filters) {
    const auto features=std::get<NumericContract>(b.output(source.node).view()).shape.extents[1].maximum;
    auto parameters=transform({{"frame_rate",NumericLiteral{float(p.sample_rate)/p.hop_samples}},
        {"method",NumericLiteral{std::uint64_t(method)}},{"lag",NumericLiteral{std::uint64_t(lag(p))}},
        {"phase_step",NumericLiteral{3.14159265358979323846f}},{"temporal_maximum",NumericLiteral{std::uint64_t(frames(c.phase_mask_seconds,p))}}});
    if(method==4)phase_supports(parameters,filters);
    b.add(id,"SpectralNovelty",parameters);b.node(id).inputs.clear();b.node(id).outputs.clear();
    output(b,id,0,source,frames(c.history_seconds,p),DType::Float32,method==11?features:1,true);
    output(b,id,1,source,features);output(b,id,2,source,(method==4 || (method>=6 && method<=10))?p.fft_size/2+1:features);output(b,id,3,source,3);scalar_output(b,id,4,source);
    link(b,source,id);if(method==4 || (method>=6 && method<=10))link(b,phase,id,1);
}
void variants(Builder& b,const rhythm_frontend::Ports& f,Ports& result,const Config& c,const Profile& p,NodeId id,
              const dsp_kernels::LogFrequencyFilterBank& filters) {
    const auto raw=snapshot(b,f.magnitude,id+28,id+29,c,p,true),phase=snapshot(b,f.phase,id+30,id+31,c,p,true);
    const auto bands=snapshot(b,result.log_bands,id+32,id+33,c,p,true);
    for(std::size_t method=0;method<12;++method){
        const auto node=NodeId(id+40+method);const bool filtered=(method>=1 && method<=5) || method==11;
        novelty(b,node,filtered?bands:raw,phase,c,p,method,filters);result.spectral_novelty[method]={node,0};
    }
}
void decoders(Builder& b,Ports& out,const Config& c,const Profile& p,NodeId id) {
    tracker(b,id+23,out.snapshot,c,p,false);tracker(b,id+24,out.snapshot,c,p,true);crf(b,id+25,out.snapshot,c,p);
    analysis(b,id+26,out.snapshot,c,p,1);analysis(b,id+27,out.snapshot,c,p,0);
    out.fixed={id+23,0};out.local={id+24,0};out.crf={id+25,0};out.comb_tempo={id+26,0};out.acf_tempo={id+27,0};
}
void reserve(Builder& b,NodeId id) {
    if(id<0 || id>INT32_MAX-255)throw std::invalid_argument("madmom node ID range");
    for(const auto& node:b.graph.nodes)if(node.id>=id && node.id<=id+255)throw std::invalid_argument("madmom node IDs overlap");
}
}
Ports append(Builder& b,const rhythm_frontend::Ports& f,const Profile& p,const Config& c,NodeId id) {
    validate(c,p);
    if(!rhythm_frontend::matches_profile(b,f,p))throw std::invalid_argument("madmom shared frontend profile mismatch");
    reserve(b,id);const auto filters=bank(c,p);Ports out;
    out.bands=project(b,f.useful_magnitude,filters,p,id);
    chain(b,id+15,"LogCompression",out.bands,transform({{"multiply",NumericLiteral{1.f}},{"add",NumericLiteral{1.f}},{"base",NumericLiteral{std::uint64_t{0}}}}));out.log_bands={id+15,0};
    chain(b,id+16,"OnsetStrength",out.log_bands,transform({{"lag",NumericLiteral{std::uint64_t(lag(p))}},{"max_size",NumericLiteral{std::uint64_t{3}}},{"center",false},{"detrend",false},{"aggregate",std::string{"none"}}}));
    chain(b,id+17,"FeatureAggregate",{id+16,0},transform({{"method",NumericLiteral{std::uint64_t{3}}}}));out.superflux={id+17,0};
    activation_history(b,out,c,p,id);
    decoders(b,out,c,p,id);
    if(c.spectral_variants)variants(b,f,out,c,p,id,filters);return out;
}
examples::Builder make(const Profile& p,const Config& c,std::uint32_t source_rate,std::uint32_t packet_samples) {
    auto b=rhythm_frontend::make(p,source_rate,packet_samples);b.graph.graph_id="madmom-unified-classical";
    append(b,rhythm_frontend::endpoints(),p,c);return b;
}
NumericExampleGraph example(const Profile& p,const Config& c) {
    auto b=rhythm_frontend::make(p);const auto out=append(b,rhythm_frontend::endpoints(),p,c);
    chain(b,21000,"VectorLineView",out.snapshot);chain(b,21001,"VectorPointView",out.fixed);
    chain(b,21002,"VectorPointView",out.local);chain(b,21003,"VectorPointView",out.crf);
    chain(b,21004,"MatrixImageView",out.comb_tempo);chain(b,21005,"MatrixImageView",out.acf_tempo);
    return {"madmom-unified-classical","madmom classical / shared frontend",b.finish()};
}
}
