#include <core_app/numeric_librosa_rhythm.h>
#include <graph_core/preset_graph.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace librosa_rhythm {
namespace {
using graph_core::preset_graph::literal;
using namespace domain;
using namespace graph_core::frames;

using examples::transform;
domain::ProcessingParameterValue integer(std::uint64_t n){return literal(n);}
void reserve_ids(const examples::Builder& b,NodeId id) {
    if(id<0 || id>INT32_MAX-15)throw std::invalid_argument("Invalid Librosa node ID range");
    for(const auto& n:b.graph.nodes)if(n.id>=id && n.id<=id+15)throw std::invalid_argument("Librosa node IDs already in use");
}
void setting(TransformProcessingParameters& parameters,std::string key,ProcessingParameterValue value) {
    auto found=std::find_if(parameters.values.begin(),parameters.values.end(),[&](const auto& p){return p.key==key;});
    if(found==parameters.values.end())parameters.values.push_back({std::move(key),std::move(value)});
    else found->value=std::move(value);
}
void edge(examples::Builder& b,Port source,NodeId target,PortId input=0){b.connect(source.node,target,source.port,input);}
void rate(examples::Builder& b,const rhythm_frontend::Ports& source,NodeId target) {
    edge(b,source.sample_rate,target,target_sample_rate_input);edge(b,source.hop_samples,target,hop_samples_input);
}
OwnedProcessingContract series(examples::Builder& b,Rank rank,std::size_t rows,std::size_t columns=1,DType type=DType::Float32) {
    static constexpr std::uint32_t mono=0;NumericContract c;c.channel_order={&mono,1};
    c.dtype=type;c.clock={};c.semantic=Semantic::Numeric;c.quantity=Quantity::Unspecified;c.unit=NumericUnit::Values;
    c.representation={};c.representation.alignment=type==DType::UInt8?1:type==DType::UInt64?8:4;
    c.shape={rank,{Axis::Declared,rank==Rank::Matrix?Axis::Declared:Axis::None},{ExtentBounds{0,rows},ExtentBounds{columns,columns}}};c.coordinates={};
    OwnedProcessingContract result;
    if(graph_core::preset_graph::own_contract(c,b.limits,result)!=Status::ok)throw std::invalid_argument("Librosa output exceeds frame limits");
    return result;
}
void output(examples::Builder& b,NodeId id,PortId port,Rank rank,std::size_t rows,std::size_t columns=1,DType type=DType::Float32) {
    b.node(id).outputs.push_back({port,PortDirection::Output,series(b,rank,rows,columns,type)});
}
void node(examples::Builder& b,NodeId id,std::string_view kind,TransformProcessingParameters parameters) {
    b.add(id,kind,std::move(parameters));b.node(id).inputs.clear();b.node(id).outputs.clear();
}
std::size_t groups(const Config& c){return c.groups.empty()?1:c.groups.size();}
bool valid_groups(const Config& c) noexcept {
    for(const auto& group:c.groups){
        if(group.empty() || group.size()>c.mel_bands)return false;
        for(auto k:group)if(k>=c.mel_bands)return false;
    }
    for(float value:c.ratio_factors.values)if(!std::isfinite(value) || value<=0)return false;
    return true;
}
bool valid_tempo(const Config& c) noexcept {
    return std::isfinite(c.start_bpm) && c.start_bpm>0 && std::isfinite(c.tempo_spread) && c.tempo_spread>0 &&
        std::isfinite(c.maximum_bpm) && c.maximum_bpm>30 && std::isfinite(c.tightness) && c.tightness>0 && !c.ratio_factors.values.empty();
}

bool valid_tempo_grid(const Config& c,const rhythm_frontend::Profile& p,std::size_t length) noexcept {
    // Match TempoEstimate's Float32 strict cutoff, while excluding DP's unsupported lag1.
    const float scale=60.f*(float(p.sample_rate)/float(p.hop_samples));
    return length>=3 && scale>=c.maximum_bpm && scale/float(length-1)<c.maximum_bpm;
}
TransformProcessingParameters strength(const Config& c,const rhythm_frontend::Profile& p) {
    auto parameters=transform({{"frame_rate",literal(double(p.sample_rate)/p.hop_samples)},{"lag",integer(c.lag)},
        {"max_size",integer(c.frequency_maximum)},{"n_fft",integer(p.fft_size)},{"hop_samples",integer(p.hop_samples)},
        {"center",c.onset_center},{"detrend",c.detrend},{"aggregate",integer(c.onset_aggregation)},{"aggregate_features",true}});
    NumericArray offsets,indices;offsets.values.push_back(0);
    for(const auto& group:c.groups){for(auto index:group)indices.values.push_back(float(index));offsets.values.push_back(float(indices.values.size()));}
    if(!c.groups.empty()){parameters.values.push_back({"group_offsets",std::move(offsets)});parameters.values.push_back({"group_indices",std::move(indices)});}
    return parameters;
}
void features(examples::Builder& b,const rhythm_frontend::Ports& f,const rhythm_frontend::Profile& p,const Config& c,NodeId id,std::size_t frames) {
    b.chain(id,"Mel",f.power.node,transform({{"bands",integer(c.mel_bands)},{"sample_rate",integer(p.sample_rate)},
        {"fft_size",integer(p.fft_size)},{"first_bin",integer(0)},{"scale",std::string{"slaney"}},{"norm",std::string{"slaney"}}}),f.power.port);
    edge(b,f.sample_rate,id,target_sample_rate_input);edge(b,f.fft_size,id,window_size_input);
    b.chain(id+1,"PowerToDb",id,transform({{"reference",literal(1.f)},{"top_db_enabled",false},{"input_representation",std::string{"power"}}}));
    b.chain(id+2,"Spectrogram",id+1,HistoryProcessingParameters{frames,true});
    b.chain(id+3,"FrameStride",id+2,transform({{"every_n",integer(rhythm_frontend::grid_refresh_frames(p))},{"materialize",true}}));
    node(b,id+4,"OnsetStrengthSequence",strength(c,p));edge(b,{id+3,0},id+4);output(b,id+4,0,Rank::Matrix,frames,groups(c));
    b.chain(id+5,"MatrixTranspose",id+4);
    b.chain(id+6,"MatrixRow",id+5,transform({{"row",integer(c.selected_group)}}));
}
void detection(examples::Builder& b,const rhythm_frontend::Profile& p,const Config& c,NodeId id,std::size_t frames) {
    auto settings=c.peak_settings;setting(settings,"sample_rate",integer(p.sample_rate));setting(settings,"hop_samples",integer(p.hop_samples));
    setting(settings,"sparse",true);setting(settings,"units",integer(0));setting(settings,"backtrack",false);
    if(!c.peak_settings.values.empty())setting(settings,"custom_peaks",true);
    node(b,id+7,"OnsetDetection",std::move(settings));edge(b,{id+6,0},id+7);output(b,id+7,0,Rank::Vector,frames,1,DType::UInt64);
    node(b,id+8,"OnsetBacktrack",{});edge(b,{id+7,0},id+8);edge(b,{id+6,0},id+8,1);output(b,id+8,0,Rank::Vector,frames,1,DType::UInt64);
}
void tempograms(examples::Builder& b,const rhythm_frontend::Profile& p,const Config& c,NodeId id,std::size_t length) {
    for(std::uint64_t method=0;method<2;++method){
        const auto target=id+9+NodeId(method);
        auto parameters=transform({{"window_length",integer(length)},{"hop",integer(1)},{"method",integer(method)},
            {"center",true},{"sample_rate",integer(p.sample_rate)},{"hop_samples",integer(p.hop_samples)}});
        if(!method && c.power_of_two_acf)setting(parameters,"acf_fft_length",integer(0));
        b.chain(target,"TempogramSequence",id+6,std::move(parameters));
    }
}
void evidence(examples::Builder& b,const rhythm_frontend::Profile& p,const Config& c,NodeId id,std::size_t length) {
    if(selected_acf_evidence(c)==AcfEvidence::Real){b.chain(id+15,"Reroute",id+9);return;}
    b.chain(id+15,"TempogramSequence",id+6,transform({{"window_length",integer(length)},{"hop",integer(1)},{"method",integer(0)},
        {"center",true},{"sample_rate",integer(p.sample_rate)},{"hop_samples",integer(p.hop_samples)},{"inverse_output",integer(1)}}));
}
void tempo(examples::Builder& b,const rhythm_frontend::Ports& f,const rhythm_frontend::Profile& p,const Config& c,NodeId id,std::size_t frames,std::size_t length) {
    node(b,id+11,"TempoEstimate",transform({{"frame_rate",literal(double(p.sample_rate)/p.hop_samples)},{"sample_rate",integer(p.sample_rate)},
        {"hop_samples",integer(p.hop_samples)},{"aggregation",integer(c.tempo_aggregation)},{"start_bpm",literal(c.start_bpm)},
        {"std_bpm",literal(c.tempo_spread)},{"max_tempo",literal(c.maximum_bpm)},{"silence_zero",true}}));
    edge(b,{id+15,0},id+11);output(b,id+11,0,Rank::Vector,c.tempo_aggregation?1:frames);rate(b,f,id+11);
    output(b,id+11,1,Rank::Vector,length);output(b,id+11,2,Rank::Matrix,c.tempo_aggregation?1:frames,length);
    output(b,id+11,3,Rank::Matrix,c.tempo_aggregation?1:frames,length);
    if(c.log_prior.node>=0)edge(b,c.log_prior,id+11,1);
}
void ratios(examples::Builder& b,const rhythm_frontend::Profile& p,const Config& c,NodeId id,std::size_t frames) {
    node(b,id+12,"TempoRatios",transform({{"frame_rate",literal(double(p.sample_rate)/p.hop_samples)},
        {"factors",c.ratio_factors},{"reduction",integer(0)}}));
    edge(b,{id+15,0},id+12);edge(b,{id+11,0},id+12,1);output(b,id+12,0,Rank::Matrix,frames,c.ratio_factors.values.size());
}
void tracking(examples::Builder& b,const rhythm_frontend::Ports& f,const rhythm_frontend::Profile& p,const Config& c,NodeId id,std::size_t frames) {
    // Every selectable lag must fit, including Float32 BPM-to-period roundoff at the last lag.
    const auto period_capacity=rhythm_frontend::frames_for_seconds(c.tempogram_seconds,p);
    node(b,id+13,"DynamicBeatPath",transform({{"sample_rate",integer(p.sample_rate)},{"hop_samples",integer(p.hop_samples)},
        {"maximum_period_frames",integer(period_capacity)},{"tightness",literal(c.tightness)},{"trim",c.trim}}));
    edge(b,{id+6,0},id+13);edge(b,{id+11,0},id+13,1);rate(b,f,id+13);
    output(b,id+13,0,Rank::Vector,frames,1,DType::UInt8);output(b,id+13,1,Rank::Vector,frames);
    output(b,id+13,2,Rank::Vector,frames);output(b,id+13,3,Rank::Vector,frames,1,DType::Int32);
}
void pulse(examples::Builder& b,const rhythm_frontend::Profile& p,const Config& c,NodeId id,std::size_t frames,std::size_t length) {
    auto parameters=transform({{"sample_rate",integer(p.sample_rate)},{"hop_samples",integer(p.hop_samples)},
        {"window_length",integer(length)},{"hop",integer(1)},{"center",true},{"minimum_bpm",literal(30.f)},{"maximum_bpm",literal(c.maximum_bpm)}});
    if(c.reuse_pulse_windows)setting(parameters,"reuse_complete_windows",true);
    node(b,id+14,"EnvelopeLocalPulse",std::move(parameters));
    edge(b,{id+6,0},id+14);output(b,id+14,0,Rank::Vector,frames);output(b,id+14,1,Rank::Vector,length/2+1);
}
}
bool snapshot_extent(const graph_core::frames::NumericView& history,const rhythm_frontend::Profile& p,SnapshotExtent& output) noexcept {
    return rhythm_frontend::snapshot_extent(history,p,output);
}
AcfEvidence selected_acf_evidence(const Config& c) noexcept {
    return c.acf_evidence==AcfEvidence::Auto?(c.detrend?AcfEvidence::ComplexMagnitude:AcfEvidence::Real):c.acf_evidence;
}
bool valid_config(const Config& c,const rhythm_frontend::Profile& p) noexcept {
    const auto frames=rhythm_frontend::frames_for_seconds(c.history_seconds,p),length=rhythm_frontend::frames_for_seconds(c.tempogram_seconds,p);
    if(!rhythm_frontend::valid_profile(p) || frames<2 || frames>65536 || length<2 || length>16384 || !c.mel_bands || c.mel_bands>2048 ||
       !c.lag || c.lag>frames || !c.frequency_maximum || c.frequency_maximum>65536 || c.onset_aggregation>2 || c.tempo_aggregation>2 || c.selected_group>=groups(c))return false;
    if(c.acf_evidence<AcfEvidence::Auto || c.acf_evidence>AcfEvidence::ComplexMagnitude || (c.detrend && selected_acf_evidence(c)==AcfEvidence::Real))return false;
    return valid_tempo(c) && valid_tempo_grid(c,p,length) && valid_groups(c);
}
Ports endpoints(NodeId id) noexcept {
    if(id<0 || id>INT32_MAX-15)return {};
    return {{id,0},{id+1,0},{id+2,0},{id+2,1},{id+3,0},{id+4,0},{id+6,0},{id+7,0},{id+8,0},
        {id+9,0},{id+9,1},{id+9,5},{id+9,7},{id+15,0},{id+10,3},{id+10,4},{id+10,6},{id+10,7},
        {id+11,0},{id+11,1},{id+11,2},{id+11,3},{id+12,0},{id+13,0},{id+13,1},{id+13,2},{id+13,3},{id+14,0}};
}
Ports append(examples::Builder& b,const rhythm_frontend::Ports& f,const rhythm_frontend::Profile& p,const Config& c,NodeId id) {
    if(!valid_config(c,p))throw std::invalid_argument("Invalid adapted Librosa configuration");
    if(!rhythm_frontend::matches_profile(b,f,p))throw std::invalid_argument("Librosa frontend profile mismatch");
    reserve_ids(b,id);
    const auto frames=rhythm_frontend::frames_for_seconds(c.history_seconds,p),length=rhythm_frontend::frames_for_seconds(c.tempogram_seconds,p);
    features(b,f,p,c,id,frames);detection(b,p,c,id,frames);tempograms(b,p,c,id,length);evidence(b,p,c,id,length);tempo(b,f,p,c,id,frames,length);
    ratios(b,p,c,id,frames);tracking(b,f,p,c,id,frames);pulse(b,p,c,id,frames,length);
    return endpoints(id);
}
examples::Builder make(const rhythm_frontend::Profile& p,const Config& c,std::uint32_t source_rate,std::uint32_t packet_samples) {
    auto b=rhythm_frontend::make(p,source_rate,packet_samples);b.graph.graph_id="librosa-adapted";
    append(b,rhythm_frontend::endpoints(),p,c);return b;
}
}
