#include "sequence_settings.h"
#include <dsp_kernels/envelope_local_pulse.h>

namespace dsp_graph_adapters::detail {
using namespace dsp_kernels;
using namespace signal_contracts;
namespace {
bool envelope_pulse_config(const dataflow_runtime::NumericOperationNodeView& n,EnvelopeLocalPulseConfig& c) noexcept {
    return read_pulse_settings(n,c);
}
class EnvelopePulse final:public SequenceOperation {
public:
    std::unique_ptr<dataflow_runtime::PreparedNumericOperation> clone() const override {
        auto copy=std::make_unique<EnvelopePulse>(*this);copy->reset_kernel();return copy;
    }
    bool prepare(const dataflow_runtime::NumericOperationNodeView& n) {
        std::size_t a=0,b=0;EnvelopeLocalPulseConfig c;
        if(!input_geometry(n,0,Rank::Vector,a,b) || !envelope_pulse_config(n,c) || !kernel_.prepare(a,c,array(n,"coefficients")))return false;
        output_.resize(a);return true;
    }
    std::size_t object_bytes() const noexcept override {return sizeof(*this);}
    std::size_t workspace_bytes() const noexcept override {return kernel_.workspace_bytes()+output_.capacity()*sizeof(float);}
private:
    void reset_kernel() noexcept override {kernel_.reset_reuse();}
    bool run(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out) noexcept override {
        const auto envelope=input_at(in,0)->contiguous_float32;const auto* prior=available_input_at(in,1);auto result=std::span(output_).first(envelope.size());
        return kernel_.process(envelope,result,prior?prior->contiguous_float32:std::span<const float>{}) &&
            write_values(*output_at(out,0),result) && write_values(*output_at(out,1),kernel_.coordinates_bpm());
    }
    PreparedEnvelopeLocalPulse kernel_;std::vector<float> output_;
};
domain::ProcessingSupport envelope_pulse_support(const dataflow_runtime::NumericOperationNodeView& n,const dataflow_runtime::NumericOperationProfile& p) noexcept {
    std::size_t a=0,b=0,bytes=0;EnvelopeLocalPulseConfig c;domain::ProcessingSupport s;
    if(!input_geometry(n,0,Rank::Vector,a,b) || !envelope_pulse_config(n,c) ||
       !optional_vector(n,1,c.pulse.window.length/2+1) ||
       !PreparedEnvelopeLocalPulse::storage_bytes(a,c,array(n,"coefficients"),bytes) || !prepared_storage::add_array(bytes,a,sizeof(float)) ||
       !output_geometry(n,0,Rank::Vector,a) || !output_geometry(n,1,Rank::Vector,c.pulse.window.length/2+1))return {};
    descriptor_resources(n,p,sizeof(EnvelopePulse),bytes,s);return s;
}
}
PreparedSequence prepare_envelope_pulse(const dataflow_runtime::NumericOperationNode& node) {
    auto operation=std::make_unique<EnvelopePulse>();
    return operation->prepare(definition(node))?std::move(operation):nullptr;
}
domain::ProcessingSupport assess_envelope_pulse(const dataflow_runtime::NumericOperationNodeView& node,const dataflow_runtime::NumericOperationProfile& profile) noexcept {
    return envelope_pulse_support(node,profile);
}
}
