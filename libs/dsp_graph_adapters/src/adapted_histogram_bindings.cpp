#include "sequence_settings.h"
#include <dsp_kernels/beat_tracking_sequence.h>
#include <dsp_kernels/frame_timing.h>
#include <algorithm>
#include <cmath>

namespace dsp_graph_adapters::detail {
using namespace dsp_kernels;
using namespace signal_contracts;
namespace {
bool tracking_config(const dataflow_runtime::NumericOperationNodeView& n,BeatTrackingSequenceConfig& c) noexcept {
    return read_histogram_settings(n,c.histogram) && number(n,"activation_smoothing_seconds",.14f,c.activation_smoothing_seconds) &&
        number(n,"look_aside",.2f,c.look_aside) && number(n,"look_ahead_seconds",10,c.look_ahead_seconds) &&
        integer(n,"histogram_smoothing",9,c.histogram_smoothing) && flag(n,"variable_tempo",true,c.variable_tempo);
}
bool crf_config(const dataflow_runtime::NumericOperationNodeView& n,CrfBeatSequenceConfig& c) noexcept {
    return read_analysis_settings(n,c.tempo) && number(n,"interval_sigma",.18f,c.interval_sigma) &&
        flag(n,"use_factors",false,c.use_factors) && integer(n,"num_candidates",5,c.num_intervals);
}
std::span<const float> factors(const dataflow_runtime::NumericOperationNodeView& n) noexcept {
    return parameter(n,"factors")?array(n,"factors"):std::span<const float>(default_beat_interval_factors);
}
bool histogram_geometry(const TempoHistogramSequenceConfig& c,IntervalHistogramConfig& h) noexcept {
    return interval_histogram_parameters(c.frame_rate,c.minimum_bpm,c.maximum_bpm,c.history_seconds,h);
}
std::size_t candidate_count(const IntervalHistogramConfig& h,bool interpolate) noexcept {
    if(!interpolate)return h.maximum_interval-h.minimum_interval+1;
    const float count=std::ceil((float(h.maximum_interval)-float(h.minimum_interval))*100.f);
    return std::isfinite(count) && count>=1 && count<float(SIZE_MAX)?std::size_t(count):0;
}
bool context_frames(const dataflow_runtime::NumericOperationNodeView& n,float rate,std::size_t& frames) noexcept {
    float seconds=0;
    if(!number(n,"minimum_history_seconds",0,seconds) || seconds<0)return false;
    const double count=std::ceil(double(seconds)*rate);
    if(!std::isfinite(count) || count>=double(SIZE_MAX))return false;
    frames=std::size_t(count);return true;
}
bool empty_snapshot(std::span<NumericOperationOutput> outputs) noexcept {
    for(auto& output:outputs)if(!set_shape(output,0,output.value.actual[1]))return false;
    return true;
}
bool valid_activations(std::span<const float> values) noexcept {
    return std::all_of(values.begin(),values.end(),[](float value){return std::isfinite(value) && value>=0;});
}

bool no_evidence(std::span<const float> values) noexcept {
    return std::all_of(values.begin(),values.end(),[](float value){return value==0;});
}
bool write_candidates(NumericOperationOutput& o,std::span<const HistogramTempo> values) noexcept {
    if(!set_shape(o,values.size(),2))return false;
    for(std::size_t k=0;k<values.size();++k)
        if(store_element(o.value,{0,k,0},values[k].tempo)!=Status::ok || store_element(o.value,{0,k,1},values[k].strength)!=Status::ok)return false;
    return true;
}
class Analysis final:public SequenceOperation {
public:
    std::unique_ptr<dataflow_runtime::PreparedNumericOperation> clone() const override {return std::make_unique<Analysis>(*this);}
    bool prepare(const dataflow_runtime::NumericOperationNodeView& n) {
        std::size_t a=0,b=0;TempoAnalysisSequenceConfig c;
        return input_geometry(n,0,Rank::Vector,a,b) && read_analysis_settings(n,c) && flag(n,"reset_state",true,reset_) &&
            context_frames(n,c.histogram.frame_rate,minimum_) && kernel_.prepare(a,c,array(n,"activation_kernel"),array(n,"histogram_kernel"),array(n,"comb_alpha"));
    }
    std::size_t object_bytes() const noexcept override {return sizeof(*this);}
    std::size_t workspace_bytes() const noexcept override {return kernel_.workspace_bytes();}
private:
    void reset_kernel() noexcept override {kernel_.reset();}
    bool run(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out) noexcept override {
        const auto input=input_at(in,0)->contiguous_float32;
        if(input.size()<minimum_)return empty_snapshot(out);
        return kernel_.process(input,reset_) && write_candidates(*output_at(out,0),kernel_.candidates()) &&
            write_values(*output_at(out,1),kernel_.raw_histogram()) && write_values(*output_at(out,2),kernel_.histogram_coordinates()) &&
            write_values(*output_at(out,3),kernel_.smoothed_histogram());
    }
    PreparedTempoAnalysisSequence kernel_;bool reset_=true;std::size_t minimum_=0;
};
class BeatTracking final:public SequenceOperation {
public:
    std::unique_ptr<dataflow_runtime::PreparedNumericOperation> clone() const override {return std::make_unique<BeatTracking>(*this);}
    bool prepare(const dataflow_runtime::NumericOperationNodeView& n) {
        std::size_t a=0,b=0;BeatTrackingSequenceConfig c;
        return input_geometry(n,0,Rank::Vector,a,b) && tracking_config(n,c) && context_frames(n,c.histogram.frame_rate,minimum_) && kernel_.prepare(a,c);
    }
    std::size_t object_bytes() const noexcept override {return sizeof(*this);}
    std::size_t workspace_bytes() const noexcept override {return kernel_.workspace_bytes();}
private:
    bool run(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out) noexcept override {
        const auto input=input_at(in,0)->contiguous_float32;
        if(!valid_activations(input))return false;
        if(input.size()<minimum_ || no_evidence(input))return empty_snapshot(out);
        return kernel_.process(input) && write_values(*output_at(out,0),kernel_.events()) &&
            write_indices(*output_at(out,1),kernel_.positions()) && write_values(*output_at(out,2),kernel_.histogram());
    }
    PreparedBeatTrackingSequence kernel_;std::size_t minimum_=0;
};
class Crf final:public SequenceOperation {
public:
    std::unique_ptr<dataflow_runtime::PreparedNumericOperation> clone() const override {return std::make_unique<Crf>(*this);}
    bool prepare(const dataflow_runtime::NumericOperationNodeView& n) {
        std::size_t a=0,b=0;CrfBeatSequenceConfig c;
        return input_geometry(n,0,Rank::Vector,a,b) && crf_config(n,c) && context_frames(n,c.tempo.histogram.frame_rate,minimum_) && kernel_.prepare(a,c,factors(n));
    }
    std::size_t object_bytes() const noexcept override {return sizeof(*this);}
    std::size_t workspace_bytes() const noexcept override {return kernel_.workspace_bytes();}
private:
    bool run(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out) noexcept override {
        const auto input=input_at(in,0)->contiguous_float32;
        if(!valid_activations(input))return false;
        if(input.size()<minimum_)return empty_snapshot(out);
        return kernel_.process(input) && write_values(*output_at(out,0),kernel_.events()) &&
            write_indices(*output_at(out,1),kernel_.positions()) && write_indices(*output_at(out,2),kernel_.trial_intervals()) &&
            write_values(*output_at(out,3),kernel_.normalized_scores()) && write_candidates(*output_at(out,4),kernel_.tempo_candidates());
    }
    PreparedCrfBeatSequence kernel_;std::size_t minimum_=0;
};
domain::ProcessingSupport analysis_support(const dataflow_runtime::NumericOperationNodeView& n,const dataflow_runtime::NumericOperationProfile& p) noexcept {
    std::size_t a=0,b=0,bytes=0,minimum=0;TempoAnalysisSequenceConfig c;IntervalHistogramConfig h;domain::ProcessingSupport s;
    if(!input_geometry(n,0,Rank::Vector,a,b) || !read_analysis_settings(n,c) || !context_frames(n,c.histogram.frame_rate,minimum) || !histogram_geometry(c.histogram,h) ||
       !PreparedTempoAnalysisSequence::storage_bytes(a,c,array(n,"activation_kernel"),array(n,"histogram_kernel"),array(n,"comb_alpha"),bytes))return {};
    const auto bins=h.maximum_interval-h.minimum_interval+1,peaks=candidate_count(h,c.interpolate);
    if(!peaks || !output_geometry(n,0,Rank::Matrix,peaks,2) || !output_geometry(n,1,Rank::Vector,bins) ||
       !output_geometry(n,2,Rank::Vector,bins) || !output_geometry(n,3,Rank::Vector,bins))return {};
    descriptor_resources(n,p,sizeof(Analysis),bytes,s);return s;
}
domain::ProcessingSupport tracking_support(const dataflow_runtime::NumericOperationNodeView& n,const dataflow_runtime::NumericOperationProfile& p) noexcept {
    std::size_t a=0,b=0,bytes=0,smoothing=0,minimum=0;BeatTrackingSequenceConfig c;IntervalHistogramConfig h;domain::ProcessingSupport s;
    if(!input_geometry(n,0,Rank::Vector,a,b) || !tracking_config(n,c) || !context_frames(n,c.histogram.frame_rate,minimum) || !histogram_geometry(c.histogram,h) ||
       !truncated_frame_count(c.activation_smoothing_seconds,c.histogram.frame_rate,smoothing) || !PreparedBeatTrackingSequence::storage_bytes(a,c,bytes))return {};
    const auto count=std::max(a,smoothing)+1;
    if(!output_geometry(n,0,Rank::Vector,count) || !output_geometry(n,1,Rank::Vector,count,1,DType::UInt64) ||
       !output_geometry(n,2,Rank::Vector,h.maximum_interval-h.minimum_interval+1))return {};
    descriptor_resources(n,p,sizeof(BeatTracking),bytes,s);return s;
}
domain::ProcessingSupport crf_support(const dataflow_runtime::NumericOperationNodeView& n,const dataflow_runtime::NumericOperationProfile& p) noexcept {
    std::size_t a=0,b=0,bytes=0,smoothing=0,minimum=0;CrfBeatSequenceConfig c;IntervalHistogramConfig h;domain::ProcessingSupport s;
    if(!input_geometry(n,0,Rank::Vector,a,b) || !crf_config(n,c) || !context_frames(n,c.tempo.histogram.frame_rate,minimum) || !histogram_geometry(c.tempo.histogram,h) ||
       !truncated_frame_count(c.tempo.activation_smoothing_seconds,c.tempo.histogram.frame_rate,smoothing) || !PreparedCrfBeatSequence::storage_bytes(a,c,factors(n),bytes))return {};
    const auto count=std::max<std::size_t>(1,std::max(a,smoothing)/h.minimum_interval),trials=c.use_factors?factors(n).size():c.num_intervals,peaks=candidate_count(h,c.tempo.interpolate);
    if(!peaks || !output_geometry(n,0,Rank::Vector,count) || !output_geometry(n,1,Rank::Vector,count,1,DType::UInt64) ||
       !output_geometry(n,2,Rank::Vector,trials,1,DType::UInt64) || !output_geometry(n,3,Rank::Vector,trials) || !output_geometry(n,4,Rank::Matrix,peaks,2))return {};
    descriptor_resources(n,p,sizeof(Crf),bytes,s);return s;
}
}
PreparedSequence prepare_adapted_histogram(const dataflow_runtime::NumericOperationNode& node) {
    const auto n=definition(node);
    if(n.kind=="TempoAnalysis"){auto op=std::make_unique<Analysis>();return op->prepare(n)?std::move(op):nullptr;}
    if(n.kind=="AdaptedBeatTrackingSequence"){auto op=std::make_unique<BeatTracking>();return op->prepare(n)?std::move(op):nullptr;}
    if(n.kind=="AdaptedCrfBeatSequence"){auto op=std::make_unique<Crf>();return op->prepare(n)?std::move(op):nullptr;}
    return {};
}
domain::ProcessingSupport assess_adapted_histogram(const dataflow_runtime::NumericOperationNodeView& n,const dataflow_runtime::NumericOperationProfile& p) noexcept {
    if(n.kind=="TempoAnalysis")return analysis_support(n,p);
    if(n.kind=="AdaptedBeatTrackingSequence")return tracking_support(n,p);
    if(n.kind=="AdaptedCrfBeatSequence")return crf_support(n,p);
    return {};
}
}
