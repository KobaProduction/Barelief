#include "sequence_settings.h"

namespace dsp_graph_adapters::detail {
using namespace dsp_kernels;
using namespace signal_contracts;
namespace {
std::optional<std::span<const float>> factors(const dataflow_runtime::NumericOperationNodeView& n) noexcept {
    return parameter(n,"factors")?std::optional(array(n,"factors")):std::nullopt;
}
bool dynamic_contract(const dataflow_runtime::NumericOperationNodeView& n,domain::PortId port,std::size_t a,std::size_t b,bool required) noexcept {
    if(!contract(n,domain::PortDirection::Input,port))return !required;
    std::size_t x=0,y=0;return input_geometry(n,port,Rank::Matrix,x,y) && x==a && y==b;
}
bool prior_contract(const dataflow_runtime::NumericOperationNodeView& n,std::size_t bins) noexcept {
    if(!contract(n,domain::PortDirection::Input,2))return true;
    std::size_t a=0,b=0;return input_geometry(n,2,Rank::Vector,a,b) && a==bins;
}
bool bpm_contract(const dataflow_runtime::NumericOperationNodeView& n,std::size_t frames) noexcept {
    if(!contract(n,domain::PortDirection::Input,1))return true;
    std::size_t a=0,b=0;return input_geometry(n,1,Rank::Vector,a,b) && (a==1 || a==frames);
}
class Ratio final:public SequenceOperation {
public:
    std::unique_ptr<dataflow_runtime::PreparedNumericOperation> clone() const override {return std::make_unique<Ratio>(*this);}
    bool prepare(const dataflow_runtime::NumericOperationNodeView& n) {
        std::size_t a=0,b=0;TempoRatioSequenceConfig c;
        return input_geometry(n,0,Rank::Matrix,a,b) && read_ratio_settings(n,c) && kernel_.prepare(a,b,c,array(n,"coordinates"),factors(n));
    }
    std::size_t object_bytes() const noexcept override {return sizeof(*this);}
    std::size_t workspace_bytes() const noexcept override {return kernel_.workspace_bytes();}
private:
    bool run(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out) noexcept override {
        const auto& v=*input_at(in,0);const auto* bpm=available_input_at(in,1);const auto* prior=available_input_at(in,2);const auto* frequency=available_input_at(in,3);auto& target=*output_at(out,0);
        if(frequency && frequency->value.actual!=v.value.actual)return false;
        return set_shape(target,kernel_.output_frames(v.value.actual[0]),kernel_.factors()) && kernel_.process(rows(v),v.value.actual[0],rows(target),
            bpm?std::optional(bpm->contiguous_float32):std::nullopt,prior?prior->contiguous_float32:std::span<const float>{},frequency?rows(*frequency):FloatMatrixSource{});
    }
    PreparedTempoRatioSequence kernel_;
};
domain::ProcessingSupport ratio_support(const dataflow_runtime::NumericOperationNodeView& n,const dataflow_runtime::NumericOperationProfile& p) noexcept {
    std::size_t a=0,b=0,bytes=0;TempoRatioSequenceConfig c;domain::ProcessingSupport s;
    const auto f=factors(n);const auto count=f?f->size():13;const auto grid=array(n,"coordinates");
    if(!input_geometry(n,0,Rank::Matrix,a,b) || !read_ratio_settings(n,c) || (!grid.empty() && grid.size()!=b) ||
       !bpm_contract(n,a) || !prior_contract(n,b) || !dynamic_contract(n,3,a,b,c.dynamic_frequencies) ||
       !PreparedTempoRatioSequence::storage_bytes(a,b,c,count,bytes) || !output_geometry(n,0,Rank::Matrix,c.time_reduction.operation==FeatureReduction::None?a:1,count))return {};
    descriptor_resources(n,p,sizeof(Ratio),bytes,s);return s;
}
}
PreparedSequence prepare_tempo_ratio(const dataflow_runtime::NumericOperationNode& node) {
    const auto n=definition(node);
    if(n.kind=="TempoRatios"){auto op=std::make_unique<Ratio>();return op->prepare(n)?std::move(op):nullptr;}
    return {};
}
domain::ProcessingSupport assess_tempo_ratio(const dataflow_runtime::NumericOperationNodeView& n,const dataflow_runtime::NumericOperationProfile& p) noexcept {
    if(n.kind=="TempoRatios")return ratio_support(n,p);
    return {};
}
}
