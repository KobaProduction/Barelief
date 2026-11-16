// SPDX-License-Identifier: AGPL-3.0-or-later
#include "essentia_operations.h"
#include <rhythm_reference_ports/loop_length_confidence.h>
#include <rhythm_reference_ports/contrast_peak_picker.h>
#include <rhythm_reference_ports/activity_fluctuation_recipe.h>
#include <bit>
#include <cmath>
#include <limits>
namespace rhythm_graph_adapters::detail {
using namespace rhythm_reference_ports;using namespace dataflow_runtime;using namespace signal_contracts;
namespace {
void configure(BatchPlan& target,const EssentiaPlan& p) {
    target.kind=p.kind==EssentiaKind::SharedFeatures?BatchKind::Stream:BatchKind::Independent;
    target.outputs=p.outputs;std::copy_n(p.shapes.begin(),p.outputs,target.shape.begin());
}
bool scalar64(NumericOperationOutput& out,double value) noexcept {
    out.value.actual={1,1};return store_element(out.value,{0,0,0},value)==Status::ok;
}
class Features final:public BatchKernel<Features> {
public:
    bool prepare(const EssentiaPlan& p){
        source_=p;configure(plan_,p);dsp_kernels::SpectralDescriptorConfig energy;
        energy.method=dsp_kernels::SpectralDescriptor::SpectralEnergy;energy.aggregation=dsp_kernels::SpectralAggregation::Sum;
        energy.allow_signed_magnitude=true;energy.compensated_sum=false;
        return kernel_.prepare(p.adapted) && energy_.prepare(p.adapted.fft_size,energy) && pcm_.prepare(p.window);
    }
    Status copy_state_from(const PreparedNumericOperation& state) noexcept override {
        const auto* other=dynamic_cast<const Features*>(&state);
        if(!other || !compatible(*other)){reset_kernel();return Status::incompatible_contract;}
        kernel_=other->kernel_;energy_=other->energy_;pcm_=other->pcm_;
        pcm_samples_=other->pcm_samples_;refresh_phase_=other->refresh_phase_;return Status::ok;
    }

    std::size_t workspace_bytes() const noexcept override {return kernel_.workspace_bytes()+energy_.workspace_bytes()+pcm_.workspace_bytes();}
    Status process(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out,NumericOperationControl control) noexcept override {
        const auto status=BatchOperation::process(in,out,control);
        if(status==Status::ok && control.enabled)
            out[13].origin=numeric_operation_trailing_extent(out[13].origin,out[13].value.actual[0]);
        return status;
    }
private:
    void reset_kernel() noexcept override {kernel_.reset();energy_.reset();pcm_.clear();pcm_samples_=0;refresh_phase_=0;}
    bool retain_pcm(std::span<const float> frame,NumericOperationOutput& out) noexcept {
        const auto samples=pcm_samples_?frame.last(source_.adapted.hop_samples):frame;
        for(float value:samples)pcm_.push(value);
        pcm_samples_=std::min(source_.window,pcm_samples_+samples.size());
        if(++refresh_phase_<source_.hop){out.value.actual={0,1};return true;}
        refresh_phase_=0;
        return batch_vector(out,pcm_.values().last(pcm_samples_));
    }
    bool auxiliary(const NumericOperationInput& pcm,std::span<NumericOperationOutput> out) noexcept {
        float power=0;if(!energy_.process_values(pcm.contiguous_float32,power) || !batch_scalar(out[12],power/float(source_.adapted.fft_size)))return false;
        out[11].value.actual={2,1};
        return store_element(out[11].value,{0,0,0},-5./source_.frame_rate)==Status::ok &&
            store_element(out[11].value,{0,1,0},0.)==Status::ok;
    }
    bool run(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out) noexcept override {
        if(!equal_frame_identity(in[0],in[1]) ||
           !kernel_.process(in[0].contiguous_float32,in[1].contiguous_float32))return false;
        const auto odf=kernel_.odfs();
        for(std::size_t i=0;i<4;++i)if(!batch_scalar(out[i],odf[i]))return false;
        const std::array<float,2> rate{kernel_.hfc(),odf[0]};
        if(!batch_vector(out[4],kernel_.erb()) || !batch_vector(out[5],rate) || !batch_scalar(out[6],kernel_.pulse()) ||
           !batch_scalar(out[7],kernel_.trajectory()) || !batch_vector(out[8],kernel_.legacy()) || !batch_vector(out[9],kernel_.band_power()) ||
           !batch_integer(out[10],kernel_.trajectory_available()?1:0))return false;
        return auxiliary(in[2],out) && retain_pcm(in[2].contiguous_float32,out[13]);
    }
    EssentiaPlan source_;PreparedAdaptedEssentiaFeatures kernel_;dsp_kernels::PreparedSpectralDescriptor energy_;
    ScalarHistory pcm_;std::size_t pcm_samples_=0,refresh_phase_=0;
};
class Rate final:public BatchKernel<Rate> {
public:
    bool prepare(const EssentiaPlan& p){source_=p;configure(plan_,p);return p.inputs==3 || kernel_.prepare(p.rows,p.frame_rate);}
    std::size_t workspace_bytes() const noexcept override {return kernel_.workspace_bytes();}
private:
    bool normalize(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out) noexcept {
        const auto rows=in[1].value.actual[0];if(!rows)return false;
        const float duration=float(rows)/source_.frame_rate,rate=float(in[0].value.actual[0])/duration;
        double origin=0;
        return load_element(in[2].value,{0,0,0},origin)==Status::ok && batch_vector(out[0],in[0].contiguous_float32) &&
            batch_scalar(out[1],rate) && batch_scalar(out[2],duration) && scalar64(out[3],origin);
    }
    bool run(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out) noexcept override {
        if(source_.inputs==3)return normalize(in,out);
        const auto samples=in[1].value.actual[0];
        return kernel_.process(batch_rows(in[0]),in[0].value.actual[0],source_.streaming,samples,source_.adapted.sample_rate) &&
            batch_vector(out[0],kernel_.times()) && batch_scalar(out[1],kernel_.rate()) && batch_scalar(out[2],kernel_.duration_seconds()) &&
            (numeric_operation_write_snapshot_start(out[3],in[0],source_.frame_rate)==Status::ok);
    }
    EssentiaPlan source_;PreparedAdaptedOnsetRate kernel_;
};
class Pulse final:public BatchKernel<Pulse> {
public:
    bool prepare(const EssentiaPlan& p){source_=p;configure(plan_,p);return kernel_.prepare(p.window,p.hop,p.frame_rate,p.minimum_bpm,p.maximum_bpm);}
    std::size_t workspace_bytes() const noexcept override {return kernel_.workspace_bytes();}
private:
    bool run(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out) noexcept override {
        if(!kernel_.process(in[0].contiguous_float32))return false;
        const auto& r=kernel_.result();
        const std::array<float,6> diagnostics{r.uncorrected_bpm,r.octave_multiplier,float(r.lag),r.features[0],r.features[1],r.features[2]};
        return batch_scalar(out[0],r.bpm) && batch_vector(out[1],kernel_.histogram()) &&
            (numeric_operation_write_snapshot_start(out[2],in[0],source_.frame_rate)==Status::ok) && (out.size()==3 || batch_vector(out[3],diagnostics));
    }
    EssentiaPlan source_;PreparedAdaptedPulseTempo kernel_;
};
class Legacy final:public BatchKernel<Legacy> {
public:
    bool prepare(const EssentiaPlan& p){source_=p;configure(plan_,p);return kernel_.prepare(p.rows,p.legacy);}
    std::size_t workspace_bytes() const noexcept override {return kernel_.workspace_bytes();}
private:
    bool run(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out) noexcept override {
        return kernel_.process(batch_rows(in[0]),in[1].contiguous_float32,in[0].value.actual[0]) && batch_vector(out[0],kernel_.ticks()) &&
            batch_vector(out[1],kernel_.intervals()) && batch_scalar(out[2],kernel_.bpm()) && batch_vector(out[3],kernel_.bpm_estimates()) &&
            (numeric_operation_write_snapshot_start(out[4],in[0],source_.frame_rate)==Status::ok);
    }
    EssentiaPlan source_;PreparedAdaptedLegacyRhythm kernel_;
};
class Loop final:public BatchKernel<Loop> {
public:
    bool prepare(const EssentiaPlan& p){source_=p;configure(plan_,p);threshold_=p.threshold;return threshold_>=0 && threshold_<=1 && kernel_.prepare(p.adapted.sample_rate);}
    std::size_t workspace_bytes() const noexcept override {return 0;}
private:
    bool run(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out) noexcept override {
        float bpm=0,result=0;LoopLengthConfidenceResult fit;
        const auto rows=in[2].value.actual[0];
        const auto samples=rows?source_.adapted.fft_size+(rows-1)*source_.adapted.hop_samples:0;
        if(!samples || samples>in[0].contiguous_float32.size())return false;
        return load_element(in[1].value,{0,0,0},bpm)==Status::ok && kernel_.process(in[0].contiguous_float32.last(samples),bpm,fit) &&
            select_loop_tempo(bpm,fit.confidence,threshold_,result) && batch_scalar(out[0],result) && batch_scalar(out[1],fit.confidence) && batch_scalar(out[2],bpm);
    }
    float threshold_=.95f;EssentiaPlan source_;PreparedLoopLengthConfidence kernel_;
};
ContrastPeakPickerConfig trajectory_config(const EssentiaPlan& p) noexcept {
    ContrastPeakPickerConfig c;c.frame_rate=p.frame_rate;c.combine_ms=20;
    // At 60Hz the source 30ms maximum truncates to one sample and is invalid.
    // Explicit adapted minimum of two actual frames keeps the kernel defined.
    c.pre_maximum_ms=std::max(30.f,std::nextafter(2000.f/p.frame_rate,3000.f/p.frame_rate));return c;
}
class Trajectory final:public BatchKernel<Trajectory> {
public:
    bool prepare(const EssentiaPlan& p){source_=p;configure(plan_,p);return kernel_.prepare(p.rows,p.rows,trajectory_config(p));}
    std::size_t workspace_bytes() const noexcept override {return kernel_.workspace_bytes();}
private:
    bool run(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out) noexcept override {
        kernel_.reset();
        return kernel_.consume(in[0].contiguous_float32) && batch_vector(out[0],kernel_.onsets()) && (numeric_operation_write_snapshot_start(out[1],in[0],source_.frame_rate)==Status::ok);
    }
    EssentiaPlan source_;PreparedContrastPeakAccumulator kernel_;
};
class Dance final:public BatchKernel<Dance> {
public:
    bool prepare(const EssentiaPlan& p){source_=p;configure(plan_,p);return kernel_.prepare(p.rows,{p.adapted.sample_rate});}
    std::size_t workspace_bytes() const noexcept override {return kernel_.workspace_bytes();}
private:
    bool run(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out) noexcept override {
        const auto rows=in[1].value.actual[0];
        const auto samples=rows?source_.adapted.fft_size+(rows-1)*source_.adapted.hop_samples:0;
        if(!samples || samples>in[0].contiguous_float32.size())return false;
        (void)kernel_.process(in[0].contiguous_float32.last(samples));
        const auto result=kernel_.scaling().result();
        return result.status!=FluctuationStatus::NotProcessed &&
            batch_scalar(out[0],std::isfinite(result.score)?result.score:0.f) && batch_integer(out[1],std::uint64_t(result.status));
    }
    EssentiaPlan source_;PreparedActivityFluctuation kernel_;
};
template<class T> std::unique_ptr<AdapterOperation> make(const EssentiaPlan& p) {
    auto out=std::make_unique<T>();return out->prepare(p)?std::move(out):nullptr;
}
}
bool essentia_adapted_storage(const EssentiaPlan& p,std::size_t& bytes) noexcept {
    bytes=0;
    switch(p.kind){
    case EssentiaKind::SharedFeatures:{
        std::size_t energy=0,pcm=0;return PreparedAdaptedEssentiaFeatures::storage_bytes(p.adapted,bytes) &&
            dsp_kernels::PreparedSpectralDescriptor::storage_bytes(p.adapted.fft_size,energy) && numeric_operation_add_bytes(bytes,energy) &&
            ScalarHistory::storage_bytes(p.window,pcm) && numeric_operation_add_bytes(bytes,pcm);
    }
    case EssentiaKind::SharedRate:return p.inputs==3 || PreparedAdaptedOnsetRate::storage_bytes(p.rows,p.frame_rate,bytes);
    case EssentiaKind::SharedPulse:return PreparedAdaptedPulseTempo::storage_bytes(p.window,p.frame_rate,p.minimum_bpm,p.maximum_bpm,bytes);
    case EssentiaKind::SharedLegacy:return PreparedAdaptedLegacyRhythm::storage_bytes(p.rows,p.legacy,bytes);
    case EssentiaKind::SharedLoop:return p.threshold>=0 && p.threshold<=1;
    case EssentiaKind::SharedTrajectory:return PreparedContrastPeakAccumulator::storage_bytes(p.rows,p.rows,trajectory_config(p),bytes);
    case EssentiaKind::SharedDance:return PreparedActivityFluctuation::storage_bytes(p.rows,{p.adapted.sample_rate},bytes);
    default:return false;
    }
}
std::size_t essentia_adapted_object_bytes(EssentiaKind kind) noexcept {
    switch(kind){case EssentiaKind::SharedFeatures:return sizeof(Features);case EssentiaKind::SharedRate:return sizeof(Rate);
    case EssentiaKind::SharedPulse:return sizeof(Pulse);case EssentiaKind::SharedLegacy:return sizeof(Legacy);case EssentiaKind::SharedLoop:return sizeof(Loop);case EssentiaKind::SharedTrajectory:return sizeof(Trajectory);case EssentiaKind::SharedDance:return sizeof(Dance);default:return 0;}
}
std::unique_ptr<AdapterOperation> prepare_essentia_adapted(const EssentiaPlan& p) {
    switch(p.kind){case EssentiaKind::SharedFeatures:return make<Features>(p);case EssentiaKind::SharedRate:return make<Rate>(p);
    case EssentiaKind::SharedPulse:return make<Pulse>(p);case EssentiaKind::SharedLegacy:return make<Legacy>(p);case EssentiaKind::SharedLoop:return make<Loop>(p);case EssentiaKind::SharedTrajectory:return make<Trajectory>(p);case EssentiaKind::SharedDance:return make<Dance>(p);default:return {};}
}
}
