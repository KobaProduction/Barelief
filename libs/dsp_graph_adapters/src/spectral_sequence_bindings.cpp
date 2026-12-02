#include "spectral_sequence.h"
#include <algorithm>
#include <cstring>

namespace dsp_graph_adapters::detail {
using namespace dsp_kernels;
using namespace signal_contracts;
namespace {
bool offset_output(NumericOperationOutput& output,std::ptrdiff_t value) noexcept {
    return set_shape(output,1) && store_element(output.value,{0,0,0},std::int64_t(value))==Status::ok;
}
bool novelty_diagnostics(const PreparedSpectralNovelty& source,std::span<NumericOperationOutput> output,domain::PortId first) noexcept {
    return write_values(*output_at(output,first),source.difference_values()) &&
        write_values(*output_at(output,domain::PortId(first+1)),source.phase_mask_values()) &&
        write_values(*output_at(output,domain::PortId(first+2)),source.alignment_correlations()) &&
        offset_output(*output_at(output,domain::PortId(first+3)),source.alignment_offset());
}
bool read_native_novelty_row(const void* context,std::size_t row,std::span<float> target) noexcept {
    const auto& input=*static_cast<const NumericOperationInput*>(context);
    const auto columns=input.value.actual[1];
    if(row>=input.value.actual[0] || target.size()!=columns)return false;
    const auto source=input.contiguous_float32.subspan(row*columns,columns);
    std::memcpy(target.data(),source.data(),source.size_bytes());
    return true;
}
FloatMatrixSource novelty_rows(const NumericOperationInput& input) noexcept {
    if(native_matrix_values(input).empty())return rows(input);
    return {&input,read_native_novelty_row};
}
struct SourceSlice {
    FloatMatrixSource source;
    std::size_t start;
    static bool read(const void* context,std::size_t row,std::span<float> values) noexcept {
        const auto& slice=*static_cast<const SourceSlice*>(context);
        return slice.source.read && slice.source.read(slice.source.context,slice.start+row,values);
    }
};
struct ScoreSlice {
    std::span<float> scores;
    std::size_t skip;
    static bool write(void* context,std::size_t row,std::span<const float> values) noexcept {
        const auto& slice=*static_cast<const ScoreSlice*>(context);
        if(row<slice.skip)return true;
        const auto at=row-slice.skip;
        if(at>=slice.scores.size() || values.size()!=1)return false;
        slice.scores[at]=values[0];return true;
    }
};
struct NoveltySources {
    FloatMatrixSource magnitude,phase;
    bool evaluate(PreparedSpectralNovelty& kernel,std::size_t start,std::size_t warmup,std::span<float> scores) const noexcept {
        const SourceSlice features{magnitude,start},angles{phase,start};
        ScoreSlice output{scores,warmup};
        return kernel.process({&features,SourceSlice::read},{&angles,SourceSlice::read},
                              warmup+scores.size(),{&output,ScoreSlice::write});
    }
};
std::size_t overlap_context(const SpectralSequencePlan& plan) noexcept {
    const auto context=novelty_overlap_context(plan.novelty);
    return context<plan.frames?context:0;
}
class RollingNoveltyScores {
public:
    void prepare(std::size_t frames,std::size_t context) {values_.resize(frames);context_rows_=context;}
    void reset() noexcept {previous_count_=0;}
    bool enabled() const noexcept {return context_rows_!=0;}
    std::size_t bytes() const noexcept {return values_.capacity()*sizeof(float);}
    bool process(PreparedSpectralNovelty& kernel,const NumericOperationInput& magnitude,const NumericOperationInput& phase,
                 NumericOperationOutput& target) noexcept {
        const auto count=magnitude.value.actual[0];
        if(count>values_.size())return false;
        auto current=std::span(values_).first(count);
        const auto prefix=proven_prefix(magnitude,phase);
        const NoveltySources sources{novelty_rows(magnitude),novelty_rows(phase)};
        const bool reused=prefix && evaluate_overlap(kernel,sources,current,prefix);
        previous_count_=0;
        if(!reused && !sources.evaluate(kernel,0,0,current))return false;
        if(!write_values(target,current))return false;
        previous_count_=count;return true;
    }
private:
    std::size_t proven_prefix(const NumericOperationInput& magnitude,const NumericOperationInput& phase) const noexcept {
        const auto prefix=magnitude.overlap.prefix_rows();
        if(prefix<=context_rows_ || prefix>=magnitude.value.actual[0] || prefix>previous_count_)return 0;
        if(phase.overlap.prefix_rows()!=prefix || phase.overlap.previous_rows()!=previous_count_ ||
           magnitude.overlap.previous_rows()!=previous_count_)return 0;
        return prefix;
    }
    bool evaluate_overlap(PreparedSpectralNovelty& kernel,const NoveltySources& sources,std::span<float> current,
                          std::size_t prefix) noexcept {
        const auto reusable=prefix-context_rows_;
        const auto old_start=previous_count_-prefix;
        std::memmove(current.data()+context_rows_,values_.data()+old_start+context_rows_,reusable*sizeof(float));
        // Head rows have new reset-relative predecessors. Tail evaluation
        // includes the actual predecessor rows and discards their outputs.
        return sources.evaluate(kernel,0,0,current.first(context_rows_)) &&
            sources.evaluate(kernel,reusable,context_rows_,current.subspan(prefix));
    }
    std::vector<float> values_;
    std::size_t previous_count_=0,context_rows_=0;
};
class Novelty final:public SequenceOperation {
public:
    std::unique_ptr<dataflow_runtime::PreparedNumericOperation> clone() const override {
        auto copy=std::make_unique<Novelty>(*this);copy->rolling_.reset();return copy;
    }
    bool prepare(const dataflow_runtime::NumericOperationNodeView& n) {
        if(!spectral_sequence_plan(n,plan_))return false;
        supports_=own_spectral_supports(n);
        if(const auto context=overlap_context(plan_))rolling_.prepare(plan_.frames,context);
        return kernel_.prepare(plan_.frames,plan_.features,plan_.bins,plan_.novelty,supports_);
    }
    std::size_t object_bytes() const noexcept override {return sizeof(*this);}
    std::size_t workspace_bytes() const noexcept override {return kernel_.workspace_bytes()+supports_.capacity()*sizeof(FilterBandSupport)+rolling_.bytes();}
private:
    void reset_kernel() noexcept override {rolling_.reset();}
    bool run(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out) noexcept override {
        const auto& input=*input_at(in,0);const auto* phase=available_input_at(in,1);auto& target=*output_at(out,0);
        if(input.value.actual[1]!=plan_.features || (phase && (phase->value.actual[0]!=input.value.actual[0] || phase->value.actual[1]!=plan_.bins)))return false;
        if(rolling_.enabled() && phase)return rolling_.process(kernel_,input,*phase,target) && novelty_diagnostics(kernel_,out,1);
        return set_shape(target,input.value.actual[0],plan_.columns) &&
            kernel_.process(novelty_rows(input),phase?novelty_rows(*phase):FloatMatrixSource{},input.value.actual[0],rows(target)) &&
            novelty_diagnostics(kernel_,out,1);
    }
    SpectralSequencePlan plan_;PreparedSpectralNovelty kernel_;std::vector<FilterBandSupport> supports_;
    RollingNoveltyScores rolling_;
};
class PeakMatrix final:public SequenceOperation {
public:
    std::unique_ptr<dataflow_runtime::PreparedNumericOperation> clone() const override {return std::make_unique<PeakMatrix>(*this);}
    bool prepare(const dataflow_runtime::NumericOperationNodeView& n) {
        SpectralSequencePlan p;return spectral_sequence_plan(n,p) && kernel_.prepare(p.frames,p.features,p.peaks,array(n,"smoothing"));
    }
    std::size_t object_bytes() const noexcept override {return sizeof(*this);}
    std::size_t workspace_bytes() const noexcept override {return kernel_.workspace_bytes();}
private:
    bool run(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out) noexcept override {
        const auto& input=*input_at(in,0);
        if(!kernel_.process(rows(input),input.value.actual[0],input.value.actual[1]))return false;
        const auto positions=kernel_.positions();auto& frames=*output_at(out,0);auto& channels=*output_at(out,1);
        if(!set_shape(frames,positions.size()) || !set_shape(channels,positions.size()))return false;
        for(std::size_t i=0;i<positions.size();++i)
            if(store_element(frames.value,{0,i,0},std::uint64_t(positions[i].frame))!=Status::ok ||
               store_element(channels.value,{0,i,0},std::uint64_t(positions[i].channel))!=Status::ok)return false;
        return true;
    }
    PreparedActivationPeakMatrix kernel_;
};
}
PreparedSequence prepare_spectral_sequence(const dataflow_runtime::NumericOperationNode& node) {
    const auto n=definition(node);
    if(n.kind=="ActivationPeakMatrix"){auto value=std::make_unique<PeakMatrix>();return value->prepare(n)?std::move(value):nullptr;}
    if(n.kind=="SpectralNovelty"){auto value=std::make_unique<Novelty>();return value->prepare(n)?std::move(value):nullptr;}
    return {};
}
domain::ProcessingSupport assess_spectral_sequence(const dataflow_runtime::NumericOperationNodeView& n,const dataflow_runtime::NumericOperationProfile& profile) noexcept {
    SpectralSequencePlan plan;domain::ProcessingSupport support;
    if(!spectral_sequence_plan(n,plan) || !spectral_sequence_outputs(n,plan))return {};
    const auto object=plan.matrix_peaks?sizeof(PeakMatrix):sizeof(Novelty);
    if(!prepared_storage::add_array(plan.kernel_bytes,array(n,"support_first").size(),sizeof(FilterBandSupport)))return {};
    if(overlap_context(plan) && !prepared_storage::add_array(plan.kernel_bytes,plan.frames,sizeof(float)))return {};
    descriptor_resources(n,profile,object,plan.kernel_bytes,support);return support;
}
}
