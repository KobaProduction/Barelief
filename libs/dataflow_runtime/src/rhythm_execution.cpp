#include "operation_kernel_state.h"
#include "preparation_support.h"
#include "frame_access.h"
#include "rhythm_output_projection.h"
#include <domain/music/contracts.h>
#include <domain/music/rhythm_projection.h>
#include <cmath>

namespace dataflow_runtime::detail {
using namespace domain;
using namespace signal_contracts;
namespace r=dsp_kernels::rhythm;
namespace {
bool read_rhythm_policy(const ResolvedProcessingNode& node,const NumericRuntimeProfile& profile,r::Config& config) noexcept {
    std::optional<RhythmAdaptiveRefinementParameters> adaptive;
    if(!rhythm_adaptive_refinement_parameters(node,adaptive) || (adaptive && !profile.streaming_rhythm_timing))return false;
    if(adaptive)config.adaptive_refinement=r::AdaptiveRefinement{adaptive->maximum_period_frames,adaptive->stable_frames};
    config.postdurational_accents=profile.streaming_contextual_accent.receive!=nullptr;
    config.spectral_role_evidence=profile.streaming_peak96_spectral_roles;
    return profile.streaming_rhythm_timing || (!config.postdurational_accents && !config.spectral_role_evidence);
}
bool read_config(const ResolvedProcessingNode& node,const NumericRuntimeProfile& profile,
    r::Config& config,double& sample_rate) noexcept {
    double fps=0,budget=0,period=0;
    if(!numeric_parameter(node,"feature_rate_fps",fps) || !numeric_parameter(node,"budget_ops",budget) ||
       !numeric_parameter(node,"sample_rate",sample_rate) || !numeric_parameter(node,"refinement_period_frames",period))return false;
    if(fps<0 || fps>UINT32_MAX || budget<0 || budget>UINT32_MAX || sample_rate<=0 ||
       period<1 || period>UINT32_MAX || std::floor(period)!=period)return false;
    if(!read_rhythm_policy(node,profile,config))return false;
    config.feature_rate_fps=unsigned(fps);config.default_budget_ops=unsigned(budget);
    config.refinement_period_frames=unsigned(period);return true;
}
bool unsigned_parameter(const ResolvedProcessingNode& node,std::string_view key,std::uint32_t& value) noexcept {
    double number=0;
    if(!numeric_parameter(node,key,number) || !std::isfinite(number) || number<0 || number>UINT32_MAX || std::floor(number)!=number)return false;
    value=std::uint32_t(number);return true;
}
bool read_cadence(const ResolvedProcessingNode& node,r::Config& config,OperationKernelState& kernel) noexcept {
    std::uint32_t hop=0;
    if(!unsigned_parameter(node,"feature_hop_samples",hop) || !unsigned_parameter(node,"feature_window_samples",kernel.rhythm_window_samples))return false;
    config.feature_hop_samples=hop;
    if(!hop || !kernel.rhythm_window_samples)return hop==0 && kernel.rhythm_window_samples==0;
    return hop<=kernel.rhythm_window_samples && double(std::uint64_t(hop)*config.feature_rate_fps)==kernel.rhythm_sample_rate;
}
std::size_t feature_width(const NumericContract& contract) noexcept {
    return std::size_t(contract.shape.extents[contract.shape.rank==Rank::Matrix?1:0].maximum);
}
bool select_packed_onset(StreamingNoteOnsetMode mode,const NumericRuntimeProfile& profile,
    const NumericContract& contract,r::Config& config) noexcept {
    if(config.feature_count!=144 || contract.shape.rank!=Rank::Vector ||
       !profile.streaming_rhythm_timing || !config.postdurational_accents || config.spectral_role_evidence)return false;
    config.feature_count=96;
    if(mode==StreamingNoteOnsetMode::Broadband)return true;
    if(mode!=StreamingNoteOnsetMode::NoteLegacy && mode!=StreamingNoteOnsetMode::NoteLocalPeak)return false;
    config.onset_feature_count=48;config.onset_local_peak_seed=mode==StreamingNoteOnsetMode::NoteLocalPeak;
    return true;
}
bool read_onset_lane(const ResolvedProcessingNode& node,const NumericRuntimeProfile& profile,
    const NumericContract& contract,r::Config& config) noexcept {
    ProcessingParameterView parameter;
    if(resolve_processing_parameter(node,"note_onset_lane",parameter)!=Status::ok)return false;
    const auto* packed=std::get_if<bool>(&parameter);
    if(!packed)return false;
    const auto* binding=profile.streaming_note_onset && profile.streaming_note_onset->analyzer_node==node.id
        ?&*profile.streaming_note_onset:nullptr;
    if(*packed!=bool(binding))return false;
    config.feature_count=unsigned(feature_width(contract));
    return !binding || select_packed_onset(binding->mode,profile,contract,config);
}
bool rhythm_outputs_supported(std::size_t count,const NumericRuntimeProfile& profile) noexcept {
    if(count==rhythm_scalar_output_count)return !profile.streaming_rhythm_timing;
    return count==rhythm_output_count && profile.rhythm_diagnostic_outputs;
}
template<class T> Status read_features(std::span<T> destination,const NumericView& row) noexcept {
    for(std::size_t i=0;i<destination.size();++i){
        T value=0;const auto loaded=load_element(row,{0,i,0},value);
        if(loaded!=Status::ok)return loaded;
        destination[i]=value;
    }
    return Status::ok;
}
Status read_latest_row(OperationKernelState& kernel,const NumericView& source) noexcept {
    const auto width=kernel.input.size();
    if(source.contract->shape.rank==Rank::Vector){
        if(source.actual!=std::array<std::size_t,2>{width,1})return Status::incompatible_contract;
        return read_features(std::span{kernel.input},source);
    }
    if(!source.actual[0] || source.actual[1]!=width)return Status::incompatible_contract;
    NumericContract contract;NumericView row;std::array<PlaneLayout,1> planes{};
    const auto status=history_row(source,source.actual[0]-1,row,contract,planes);
    if(status!=Status::ok)return status;
    return read_features(std::span{kernel.input},row);
}
bool sample_index(const OperationKernelState& kernel,const FrameStamp& stamp,double observed,std::uint64_t& index) noexcept {
    if(kernel.rhythm_window_samples){
        if(!stamp.has_sample_interval || stamp.sample_count!=kernel.rhythm_window_samples || stamp.sample_begin<0 ||
           stamp.sample_count>std::uint64_t(INT64_MAX-stamp.sample_begin))return false;
        index=std::uint64_t(stamp.sample_begin);
        return std::abs(observed-double(index)/kernel.rhythm_sample_rate)<=2/kernel.rhythm_sample_rate;
    }
    const double sample=std::round(observed*kernel.rhythm_sample_rate);
    if(!std::isfinite(sample) || sample<0 || sample>=double(UINT64_MAX))return false;
    index=std::uint64_t(sample);return true;
}
bool source_frame(const OperationKernelState& kernel,const DataFrameView& current,r::Frame& frame) noexcept {
    const auto& clock=std::get<NumericView>(current.payload).contract->clock;
    const double observed=double(current.stamp.timestamp_ticks)*double(clock.tick_seconds.numerator)/double(clock.tick_seconds.denominator);
    if(!sample_index(kernel,current.stamp,observed,frame.sample_index))return false;
    frame.epoch=current.stamp.epoch;frame.sequence=current.stamp.sequence;
    frame.sample_rate_hz=kernel.rhythm_sample_rate;
    frame.t_obs=observed;frame.t_ready=observed;frame.t_pub=observed;
    frame.features=std::span<const float>{kernel.input};
    frame.accents=std::nullopt;
    return true;
}
Status publish_scalars(const r::Output& output,const PlanNode& node,State& state,const DataFrameView& current) noexcept {
    const auto result=rhythm_scalar_values(output);
    for(PortId port=0;port<rhythm_scalar_output_count;++port){
        auto target=mutable_output(node,state,port);auto stamp=current.stamp;
        stamp.available=stamp.available && node.node.enabled && result[port].has_value();
        const auto status=store_element(target,{0,0,0},float(result[port].value_or(0)));
        if(status!=Status::ok)return status;
        auto view=target.view();if(!stamp.available)view.storage={};
        state.numeric_frames[port]={stamp,view};
    }
    return Status::ok;
}
void publish_projection(const PlanNode& node,State& state,const DataFrameView& current,
                        std::span<MutableNumericView> targets) noexcept {
    auto stamp=current.stamp;stamp.available=stamp.available && node.node.enabled;
    for(std::size_t i=0;i<targets.size();++i){
        const auto port=PortId(rhythm_projection::first_port+i);
        state.numeric_outputs[port].actual=targets[i].actual;
        auto view=targets[i].view();if(!stamp.available)view=without_numeric_payload(view);
        state.numeric_frames[port]={stamp,view};
    }
}
Status publish_full_rhythm(const r::Output& output,const PlanNode& node,State& state,const DataFrameView& current) noexcept {
    std::array<MutableNumericView,rhythm_projection::output_count> targets;
    for(std::size_t i=0;i<targets.size();++i)targets[i]=mutable_output(node,state,PortId(rhythm_projection::first_port+i));
    const auto projected=project_rhythm_output(output,targets);if(projected!=Status::ok)return projected;
    const auto scalars=publish_scalars(output,node,state,current);if(scalars!=Status::ok)return scalars;
    publish_projection(node,state,current,targets);return Status::ok;
}
Status publish(OperationKernelState& kernel,const PlanNode& node,State& state,const DataFrameView& current) noexcept {
    const auto& output=kernel.rhythm->output();
    if(node.numeric_outputs.size()==rhythm_scalar_output_count)return publish_scalars(output,node,state,current);
    return publish_full_rhythm(output,node,state,current);
}
Status process_rhythm_frame(OperationKernelState& kernel,const DataFrameView& current,bool boundary) noexcept {
    const auto* energy=std::exchange(kernel.sample_phase,nullptr);
    r::Frame frame;if(!source_frame(kernel,current,frame))return Status::invalid_argument;
    frame.discontinuity=current.stamp.discontinuity || boundary;
    const auto accents=materialize_rhythm_accents(kernel,frame);if(accents!=Status::ok)return accents;
    const bool accepted=kernel.rhythm->process(frame,energy);finish_rhythm_accents(kernel,accepted);
    return accepted?Status::ok:Status::invalid_argument;
}
}
namespace {
Status prepare_analyzer(OperationKernelState& kernel,const NumericRuntimeProfile& profile,const r::Config& config,
    r::TempoRefinementMode mode,const NumericContract& contract) {
    kernel.rhythm.emplace();
    if(profile.streaming_rhythm_timing){
        const auto prepared=prepare_streaming_rhythm(kernel,profile,config,mode,contract);if(prepared!=Status::ok)return prepared;
    }else if(!kernel.rhythm->prepare(config,mode))return Status::invalid_argument;
    kernel.rhythm_primary_width=config.feature_count;kernel.rhythm_note_onset=config.onset_feature_count!=0;
    kernel.input.resize(feature_width(contract));return Status::ok;
}
Status prepare_accent_routes(OperationKernelState& kernel,const ResolvedProcessingNode& node,const NumericRuntimeProfile& profile,
                             const NumericContract& contract,r::Config& config) {
    config.sample_relative_energy_phase=profile.streaming_sample_pcm_energy && profile.streaming_sample_pcm_energy->analyzer_node==node.id;
    if(!supports_streaming_pcm_energy_request(node,profile) || contract.dtype!=DType::Float32 ||
       !read_onset_lane(node,profile,contract,config))return Status::incompatible_contract;
    if(config.spectral_role_evidence && (kernel.rhythm_sample_rate!=36000 ||
        kernel.rhythm_window_samples!=4096 || config.feature_hop_samples!=600))return Status::incompatible_contract;
    const auto accents=prepare_rhythm_accent_source(kernel,node,config.feature_count,config.feature_hop_samples);
    if(accents!=Status::ok)return accents;
    if((config.postdurational_accents || config.spectral_role_evidence) && kernel.rhythm_accents.get())return Status::incompatible_contract;
    return Status::ok;
}
Status read_rhythm_input(OperationKernelState& kernel,const DataFrameView& current,const NumericView& source,const FrameLimits& limits) noexcept {
    const auto valid=validate_view(current,limits);if(valid!=Status::ok)return valid;
    return read_latest_row(kernel,source);
}
bool streaming_rhythm_resources(const NumericRuntimeProfile& profile,const r::Config& config,
    ProcessingResources& resources,std::size_t& scratch,std::size_t& stack) noexcept {
    return !profile.streaming_rhythm_timing ||
        (numeric_add(scratch,r::Analyzer::timing_workspace_bytes(config)) && numeric_add(scratch,StreamingRhythmSlot::reservation_bytes()) &&
         numeric_add(stack,sizeof(r::PublicationPatch)) && numeric_add(resources.plan_bytes,profile.streaming_rhythm_timing->reserved_bytes));
}
}
Status prepare_rhythm(OperationKernelState& kernel,const ResolvedProcessingNode& node,const NumericRuntimeProfile& profile) {
    if(!rhythm_outputs_supported(node.outputs.size(),profile))return Status::incompatible_contract;
    r::Config config;const auto mode=tempo_refinement_mode(node);
    if(!mode || !read_config(node,profile,config,kernel.rhythm_sample_rate))return Status::invalid_argument;
    if(!read_cadence(node,config,kernel))return Status::invalid_argument;
    const auto contract=std::get<NumericContract>(node.inputs[0].contract.view());
    const auto accents=prepare_accent_routes(kernel,node,profile,contract,config);
    if(accents!=Status::ok)return accents;
    return prepare_analyzer(kernel,profile,config,*mode,contract);
}
Status execute_pending_rhythm(OperationKernelState& kernel,const PlanNode& node,State& state,
    const DataFrameView& current,const NumericView& source,const FrameLimits& limits) noexcept {
    if(!node.node.enabled || !current.stamp.available)return Status::unavailable;
    const auto read=read_rhythm_input(kernel,current,source,limits);if(read!=Status::ok)return read;
    return execute_streaming_rhythm(kernel,node,state,current,state.pending_discontinuity);
}
Status execute_rhythm(OperationKernelState& kernel,const PlanNode& node,State& state,const DataFrameView& current,const FrameLimits& limits) noexcept {
    const auto& source=std::get<NumericView>(current.payload);
    if(kernel.streaming_rhythm.busy())return execute_pending_rhythm(kernel,node,state,current,source,limits);
    if(!node.node.enabled || !current.stamp.available){kernel.rhythm->reset();kernel.rhythm_accents.reset();return publish(kernel,node,state,current);}
    const auto read=read_rhythm_input(kernel,current,source,limits);if(read!=Status::ok)return read;
    const auto processed=process_rhythm_frame(kernel,current,state.pending_discontinuity);if(processed!=Status::ok)return processed;
    return publish(kernel,node,state,current);
}
bool rhythm_resources(const ResolvedProcessingNode& node,ProcessingResources& resources,const NumericRuntimeProfile& profile) noexcept {
    if(!rhythm_outputs_supported(node.outputs.size(),profile))return false;
    r::Config config;double sample_rate=0;
    if(!read_config(node,profile,config,sample_rate))return false;
    const auto view=node.inputs[0].contract.view();const auto* contract=std::get_if<NumericContract>(&view);
    if(!contract || !read_onset_lane(node,profile,*contract,config))return false;
    const auto input_width=std::max<std::size_t>(96,feature_width(*contract));
    std::size_t scratch=r::Analyzer::workspace_bytes()+input_width*sizeof(float);
    std::size_t stack=node.outputs.size()==rhythm_output_count?rhythm_projection_stack_reservation:0;
    return streaming_rhythm_resources(profile,config,resources,scratch,stack) && rhythm_accent_source_resources(node,resources) &&
        numeric_add(resources.plan_bytes,sizeof(OperationKernelState)) &&
        numeric_add(resources.scratch_bytes,scratch) && numeric_add(resources.stack_bytes,stack);
}
Status prepare_rhythm_features(OperationKernelState& kernel,const ResolvedProcessingNode& node) {
    RhythmFeatureRepresentation representation{};
    if(!rhythm_feature_representation(node,representation))return Status::invalid_argument;
    kernel.rhythm_peak_amplitudes=representation==RhythmFeatureRepresentation::PeakAmplitude;
    if(kernel.input.size()!=(kernel.rhythm_peak_amplitudes?2048u:4098u) ||
       (kernel.output.size()!=64 && kernel.output.size()!=96))return Status::incompatible_contract;
    return Status::ok;
}
Status execute_rhythm_features(OperationKernelState& kernel,const PlanNode& node,State& state,const DataFrameView& current) noexcept {
    r::PackingStatistics stats;
    if(node.node.enabled){
        const bool projected=kernel.rhythm_peak_amplitudes
            ? r::project_peak_amplitude_features(kernel.input,kernel.output,stats)
            : r::project_rfft_features(kernel.input,kernel.output,stats);
        if(!projected)return Status::invalid_argument;
    }
    else std::fill(kernel.output.begin(),kernel.output.end(),0.f);
    auto target=mutable_output(node,state,0);
    for(std::size_t i=0;i<kernel.output.size();++i){
        const auto status=store_element(target,{0,i,0},kernel.output[i]);if(status!=Status::ok)return status;
    }
    state.numeric_frames[0]={current.stamp,target.view()};return Status::ok;
}
}
