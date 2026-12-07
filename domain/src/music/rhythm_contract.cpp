#include <domain/music/contracts.h>
#include <domain/music/rhythm_projection.h>
#include <algorithm>
#include <cmath>
#include <type_traits>
#include <utility>

namespace domain {
using namespace signal_contracts;
namespace {
bool streaming_pcm_clock(const NumericContract& contract) noexcept {
    constexpr auto rate=streaming_rhythm_profile::source_rate_hz;
    return contract.dtype==DType::Float32 && contract.channel_order.size()==1 &&
        contract.representation.encoding==StorageEncoding::Native &&
        contract.clock.sample_rate==rate && contract.clock.tick_seconds==Ratio{1,rate};
}
}
bool rhythm_pcm_source_contract(const NumericContract& contract) noexcept {
    return streaming_pcm_clock(contract) && contract.semantic==Semantic::PCM &&
        contract.shape.rank==Rank::Vector && contract.shape.axes[0]==Axis::Sample;
}
bool rhythm_pcm_source_contract(const OwnedProcessingContract& contract) noexcept {
    const auto view=contract.view();
    const auto* pcm=std::get_if<NumericContract>(&view);
    return pcm && rhythm_pcm_source_contract(*pcm);
}
bool rhythm_pcm_energy_contract(const NumericContract& contract) noexcept {
    return streaming_pcm_clock(contract) && contract.shape.rank==Rank::Scalar;
}
std::optional<TempoRefinementMode> tempo_refinement_mode(std::string_view value) noexcept {
    if(value=="preliminary-only")return TempoRefinementMode::PreliminaryOnly;
    if(value=="refine-when-ready")return TempoRefinementMode::RefineWhenReady;
    if(value=="refine-when-needed")return TempoRefinementMode::RefineWhenNeeded;
    return {};
}
std::string_view beat_phase_update_name(BeatPhaseUpdateRequest request) noexcept {
    switch(request){
    case BeatPhaseUpdateRequest::Auto:return "auto";
    case BeatPhaseUpdateRequest::PerBlock:return "per-block";
    case BeatPhaseUpdateRequest::HoldAndRecalculate:return "hold-and-recalculate";
    }
    return {};
}
std::optional<BeatPhaseUpdateRequest> beat_phase_update_request(std::string_view value) noexcept {
    for(const auto request:{BeatPhaseUpdateRequest::Auto,BeatPhaseUpdateRequest::PerBlock,BeatPhaseUpdateRequest::HoldAndRecalculate})
        if(value==beat_phase_update_name(request))return request;
    return {};
}
namespace {
bool unsigned_literal(const ResolvedProcessingNode& node,std::string_view key,std::uint32_t& result) noexcept {
    ProcessingParameterView parameter;
    if(resolve_processing_parameter(node,key,parameter)!=Status::ok)return false;
    const auto* literal=std::get_if<NumericLiteral>(&parameter);if(!literal)return false;
    return std::visit([&](auto value){
        using T=decltype(value);
        if constexpr(std::is_integral_v<T> && !std::is_same_v<T,bool>){
            if(!std::in_range<std::uint32_t>(value))return false;
            result=std::uint32_t(value);return true;
        }
        return false;
    },*literal);
}
bool accent_text(const ResolvedProcessingNode& node,std::string_view key,std::string_view& result) noexcept {
    ProcessingParameterView parameter;
    if(resolve_processing_parameter(node,key,parameter)!=Status::ok)return false;
    const auto* text=std::get_if<std::string_view>(&parameter);if(!text)return false;
    result=*text;return true;
}
bool accent_kind(std::string_view value) noexcept {
    return value=="Bass" || value=="Snare" || value=="Clap" || value=="Hat" || value=="Unknown";
}
struct AccentKeys {std::string_view first,count,kind,provenance,group;};
constexpr std::array accent_keys{
    AccentKeys{"accent_0_first","accent_0_count","accent_0_kind","accent_0_provenance","accent_0_group"},
    AccentKeys{"accent_1_first","accent_1_count","accent_1_kind","accent_1_provenance","accent_1_group"}};
bool accent_route(const ResolvedProcessingNode& node,const AccentKeys& keys,RhythmAccentRouteParameters& route) noexcept {
    return unsigned_literal(node,keys.first,route.first) && unsigned_literal(node,keys.count,route.count) &&
        unsigned_literal(node,keys.provenance,route.provenance) && unsigned_literal(node,keys.group,route.group) &&
        accent_text(node,keys.kind,route.kind) && accent_kind(route.kind);
}
bool accent_routes_valid(const RhythmAccentSourceParameters& source,std::uint32_t width) noexcept {
    for(unsigned i=0;i<source.channel_count;++i){
        const auto& route=source.routes[i];
        if(!route.count || route.first>=width || route.count>width-route.first)return false;
        if(route.kind!="Unknown" && (!route.provenance || !route.group))return false;
    }
    if(source.channel_count<2)return true;
    const auto& first=source.routes[0];
    const auto& second=source.routes[1];
    if(first.group==second.group)return first.kind==second.kind;
    return first.first!=second.first || first.count!=second.count;
}
bool configured_accents_valid(const ConfiguredProcessingNode& node,const NumericContract& input) noexcept {
    const ResolvedProcessingNode view{node.id,node.kind,NodeRole::Processor,ProcessingOperation::MusicTransform,node.inputs,node.outputs,&node.parameters,node.enabled};
    RhythmAccentSourceParameters source;
    const auto width=input.shape.extents[input.shape.rank==Rank::Matrix?1:0].maximum;
    return width<=UINT32_MAX && rhythm_accent_source_parameters(view,std::uint32_t(width),source);
}
bool accent_model(const ResolvedProcessingNode& node,RhythmAccentSourceParameters& source) noexcept {
    std::string_view model;
    if(!accent_text(node,"accent_source_model",model) || !unsigned_literal(node,"accent_channel_count",source.channel_count))return false;
    if(model!="disabled" && model!="controlled-signatures.v1")return false;
    source.controlled=model=="controlled-signatures.v1";
    return source.channel_count<=source.routes.size() && source.controlled==(source.channel_count!=0);
}
bool read_accent_routes(const ResolvedProcessingNode& node,RhythmAccentSourceParameters& source) noexcept {
    for(std::size_t i=0;i<source.routes.size();++i)if(!accent_route(node,accent_keys[i],source.routes[i]))return false;
    return true;
}
bool number(const ConfiguredProcessingNode& node,std::string_view key,double& result) noexcept {
    const ResolvedProcessingNode view{node.id,node.kind,NodeRole::Processor,ProcessingOperation::MusicTransform,node.inputs,node.outputs,&node.parameters,node.enabled};
    ProcessingParameterView value;
    if(resolve_processing_parameter(view,key,value)!=Status::ok)return false;
    const auto* literal=std::get_if<NumericLiteral>(&value);
    if(!literal)return false;
    result=std::visit([](auto v){return double(v);},*literal);return std::isfinite(result);
}
bool feature_geometry(const NumericContract& input,std::uint64_t bins) noexcept {
    if(input.shape.rank==Rank::Vector)return (input.shape.axes[0]==Axis::Band || input.shape.axes[0]==Axis::Declared) &&
        input.shape.extents[0]==ExtentBounds{bins,bins} && input.coordinates[0].mode==CoordinateMode::None;
    return input.shape.rank==Rank::Matrix && input.shape.axes[0]==Axis::Time &&
        (input.shape.axes[1]==Axis::Band || input.shape.axes[1]==Axis::Declared) && input.shape.extents[0].maximum==512 &&
        input.shape.extents[1]==ExtentBounds{bins,bins};
}
bool geometry(const NumericContract& input,double bins) noexcept {
    const bool linear=input.unit==NumericUnit::Values || input.unit==NumericUnit::RawAmplitude || input.unit==NumericUnit::NormalizedAmplitude || input.unit==NumericUnit::SquaredAmplitude;
    return input.dtype==DType::Float32 && linear && feature_geometry(input,std::uint64_t(bins))
        && input.channel_order.size()==1 && input.representation.encoding==StorageEncoding::Native
        && input.representation.layout==ChannelLayout::Planar && input.representation.normalization==Normalization::None
        && !input.representation.valid_bits && !input.clock.domain.empty() && input.clock.tick_seconds.numerator>0 && input.clock.tick_seconds.denominator;
}
bool cadence(const ConfiguredProcessingNode& node,double fps,double rate) noexcept {
    double hop=0,window=0;
    if(!number(node,"feature_hop_samples",hop) || !number(node,"feature_window_samples",window))return false;
    if(hop<0 || window<0 || hop>UINT32_MAX || window>UINT32_MAX || std::floor(hop)!=hop || std::floor(window)!=window)return false;
    if(!hop || !window)return hop==0 && window==0;
    return hop<=window && std::uint64_t(hop)*std::uint64_t(fps)==std::uint64_t(rate);
}
bool analyzer_geometry(const ConfiguredProcessingNode& node,const NumericContract& input,double bins) noexcept {
    const ResolvedProcessingNode view{node.id,node.kind,NodeRole::Processor,ProcessingOperation::MusicTransform,node.inputs,node.outputs,&node.parameters,node.enabled};
    ProcessingParameterView parameter;
    if(resolve_processing_parameter(view,"note_onset_lane",parameter)!=Status::ok)return false;
    const auto* packed=std::get_if<bool>(&parameter);
    if(!packed)return false;
    if(!*packed)return geometry(input,bins);
    double hop=0,window=0;
    return bins==96 && input.shape.rank==Rank::Vector && input.shape.axes[0]==Axis::Declared &&
        input.unit==NumericUnit::Values && geometry(input,144) && input.clock.sample_rate==36000 &&
        number(node,"feature_hop_samples",hop) && hop==600 && number(node,"feature_window_samples",window) && window==4096;
}
bool parameters(const ConfiguredProcessingNode& node,const NumericContract& input) noexcept {
    double fps=0,bins=0,rate=0,budget=0;
    if(!number(node,"feature_rate_fps",fps) || (fps!=30 && fps!=45 && fps!=60))return false;
    if(!number(node,"feature_bins",bins) || (bins!=64 && bins!=96) || !analyzer_geometry(node,input,bins))return false;
    if(!number(node,"sample_rate",rate) || rate<=0 || rate!=input.clock.sample_rate)return false;
    return cadence(node,fps,rate) && number(node,"budget_ops",budget) && budget>=0 && budget<=UINT32_MAX && std::floor(budget)==budget;
}
bool stale_rhythm_parameters(const ConfiguredProcessingNode& node) noexcept {
    const auto& fields=std::get<TransformProcessingParameters>(node.parameters).values;
    return std::ranges::any_of(fields,[](const auto& field){
        return field.key=="mode" || field.key=="pcm_energy_policy" || field.key=="pcm_energy_source_node";
    });
}
bool refinement_valid(const ConfiguredProcessingNode& node) noexcept {
    const ResolvedProcessingNode view{node.id,node.kind,NodeRole::Processor,ProcessingOperation::MusicTransform,node.inputs,node.outputs,&node.parameters,node.enabled};
    const auto mode=tempo_refinement_mode(view);
    double period=0;
    if(!number(node,"refinement_period_frames",period) || period<1 || period>UINT32_MAX || std::floor(period)!=period)return false;
    const bool selective=mode==TempoRefinementMode::RefineWhenNeeded;
    std::optional<RhythmAdaptiveRefinementParameters> adaptive;
    return mode && (period==1 || selective) && !stale_rhythm_parameters(node) &&
        beat_phase_update_request(view).has_value() &&
        rhythm_adaptive_refinement_parameters(view,adaptive) && (!adaptive || (period==1 && selective));
}
bool has_field(const TransformProcessingParameters& parameters,std::string_view key) noexcept {
    return std::ranges::any_of(parameters.values,[key](const auto& field){return field.key==key;});
}
NumericContract scalar(const NumericContract& input,PortId port) noexcept {
    auto output=input;output.dtype=DType::Float32;output.shape={};output.semantic=Semantic::Scalar;
    output.history_element=Semantic::Numeric;output.quantity=Quantity::Unspecified;output.unit=port==5?NumericUnit::Seconds:NumericUnit::Values;
    output.coordinates={};output.representation.alignment=alignof(float);return output;
}
NumericContract projection(const NumericContract& input,PortId port) noexcept {
    const auto& layout=rhythm_projection::layouts[port-rhythm_projection::first_port];
    auto output=scalar(input,port);output.dtype=layout.dtype;output.semantic=Semantic::Numeric;
    output.shape.rank=layout.rank;output.shape.axes[0]=Axis::Declared;
    output.shape.extents[0]={layout.minimum_rows,layout.maximum_rows};
    if(layout.rank==Rank::Matrix){output.shape.axes[1]=Axis::Declared;output.shape.extents[1]={layout.columns,layout.columns};}
    output.representation.alignment=alignof(std::uint64_t);return output;
}
bool complex_input(const NumericContract& c) noexcept {
    return c.dtype==DType::Float32 && c.quantity==Quantity::SpectrumComplex && c.unit==NumericUnit::RawAmplitude
        && c.shape.rank==Rank::Matrix && c.shape.axes==std::array{Axis::Bin,Axis::Component}
        && c.shape.extents==std::array{ExtentBounds{2049,2049},ExtentBounds{2,2}}
        && c.representation.encoding==StorageEncoding::Native && c.representation.layout==ChannelLayout::Planar
        && c.representation.normalization==Normalization::None && !c.representation.valid_bits && c.channel_order.size()==1;
}
bool peak_amplitude_input(const NumericContract& c) noexcept {
    return c.dtype==DType::Float32 && c.quantity==Quantity::SpectrumPeakAmplitude
        && c.unit==NumericUnit::RawAmplitude && c.shape.rank==Rank::Vector
        && c.shape.axes[0]==Axis::Bin && c.shape.extents[0]==ExtentBounds{2048,2048}
        && c.coordinates[0].mode==CoordinateMode::Regular && c.coordinates[0].unit==NumericUnit::Hertz
        && c.representation.encoding==StorageEncoding::Native && c.representation.layout==ChannelLayout::Planar
        && c.representation.normalization==Normalization::None && !c.representation.valid_bits && c.channel_order.size()==1;
}
}
std::optional<TempoRefinementMode> tempo_refinement_mode(const ResolvedProcessingNode& node) noexcept {
    std::string_view value;
    if(!accent_text(node,tempo_refinement_key,value))return {};
    return tempo_refinement_mode(value);
}
std::optional<BeatPhaseUpdateRequest> beat_phase_update_request(const ResolvedProcessingNode& node) noexcept {
    std::string_view value;
    if(!accent_text(node,beat_phase_update_key,value))return {};
    return beat_phase_update_request(value);
}
bool rhythm_adaptive_refinement_parameters(const ResolvedProcessingNode& node,
    std::optional<RhythmAdaptiveRefinementParameters>& result) noexcept {
    const auto* fields=std::get_if<TransformProcessingParameters>(node.parameters);
    if(!fields)return false;
    const bool maximum=has_field(*fields,rhythm_adaptive_maximum_period_key);
    const bool stable=has_field(*fields,rhythm_adaptive_stable_frames_key);
    if(!maximum && !stable){result.reset();return true;}
    RhythmAdaptiveRefinementParameters prepared;
    if(!maximum || !stable || !unsigned_literal(node,rhythm_adaptive_maximum_period_key,prepared.maximum_period_frames) ||
       !unsigned_literal(node,rhythm_adaptive_stable_frames_key,prepared.stable_frames) || !prepared.valid())return false;
    result=prepared;return true;
}
bool rhythm_accent_source_parameters(const ResolvedProcessingNode& node,std::uint32_t width,RhythmAccentSourceParameters& result) noexcept {
    RhythmAccentSourceParameters prepared;
    if(!accent_model(node,prepared) || !read_accent_routes(node,prepared))return false;
    if(prepared.controlled && !accent_routes_valid(prepared,width))return false;
    result=prepared;return true;
}
bool rhythm_feature_representation(const ResolvedProcessingNode& node,RhythmFeatureRepresentation& output) noexcept {
    ProcessingParameterView parameter;
    if(resolve_processing_parameter(node,"input_representation",parameter)!=Status::ok)return false;
    const auto* value=std::get_if<std::string_view>(&parameter);
    if(!value)return false;
    if(*value=="complex")output=RhythmFeatureRepresentation::Complex;
    else if(*value=="peak_amplitude")output=RhythmFeatureRepresentation::PeakAmplitude;
    else return false;
    return true;
}
namespace {
bool feature_input_valid(const ConfiguredProcessingNode& node,const NumericContract& input) noexcept {
    const ResolvedProcessingNode view{node.id,node.kind,NodeRole::Processor,ProcessingOperation::MusicTransform,node.inputs,node.outputs,&node.parameters,node.enabled};
    RhythmFeatureRepresentation representation{};
    if(!rhythm_feature_representation(view,representation))return false;
    return representation==RhythmFeatureRepresentation::Complex?complex_input(input):peak_amplitude_input(input);
}
}
Status rhythm_features_output_contract(const ConfiguredProcessingNode& node,const NumericContract& input,OwnedProcessingContract& owner) noexcept {
    double bins=0;
    if(!number(node,"feature_bins",bins) || (bins!=64 && bins!=96) ||
       !feature_input_valid(node,input))return Status::incompatible_contract;
    auto output=input;output.dtype=DType::Float32;output.semantic=Semantic::Numeric;output.quantity=Quantity::Unspecified;output.unit=NumericUnit::Values;
    output.shape={Rank::Vector,{Axis::Band,Axis::None},{ExtentBounds{std::uint64_t(bins),std::uint64_t(bins)},ExtentBounds{}}};
    output.coordinates={};output.representation.alignment=alignof(float);
    return own_processing_contract(output,FrameLimits{1,SIZE_MAX,SIZE_MAX,SIZE_MAX,SIZE_MAX,SIZE_MAX},SIZE_MAX,owner);
}
Status rhythm_output_contracts(const ConfiguredProcessingNode& node,const NumericContract& input,
                              std::span<OwnedProcessingContract> output) noexcept {
    if(!valid_rhythm_output_count(output.size()) || node.kind!="RhythmAnalyzer" ||
       !std::holds_alternative<TransformProcessingParameters>(node.parameters) || !parameters(node,input) ||
       !refinement_valid(node) || !configured_accents_valid(node,input))return Status::incompatible_contract;
    std::array<OwnedProcessingContract,rhythm_output_count> prepared;
    const FrameLimits limits{1,SIZE_MAX,SIZE_MAX,SIZE_MAX,SIZE_MAX,SIZE_MAX};
    for(PortId port=0;port<output.size();++port){
        const auto contract=port<rhythm_scalar_output_count?scalar(input,port):projection(input,port);
        const auto status=own_processing_contract(contract,limits,SIZE_MAX,prepared[port]);
        if(status!=Status::ok)return status;
    }
    std::ranges::move(std::span(prepared).first(output.size()),output.begin());
    return Status::ok;
}
}
