#include "operation_support.h"
#include <dsp_kernels/tempo_estimator.h>
#include <signal_contracts/native_float_rows.h>
#include <algorithm>

namespace dsp_graph_adapters::detail {
using namespace dsp_kernels;
using namespace signal_contracts;
namespace {
bool tempo_config(const dataflow_runtime::NumericOperationNodeView& n,TempoEstimatorConfig& c) noexcept {
    std::size_t mode=1;
    if(!feature_rate(n,44100.f/512,c.frame_rate) || !number(n,"start_bpm",120,c.start_bpm) ||
       !number(n,"std_bpm",1,c.std_bpm) || !number(n,"max_tempo",320,c.max_tempo) ||
       !flag(n,"limit_max_tempo",true,c.limit_max_tempo) || !integer(n,"aggregation",1,mode) || mode>2)return false;
    c.aggregate=TempoAggregation(mode);return true;
}
bool lag_geometry(const dataflow_runtime::NumericOperationNodeView& n,std::size_t& rows,std::size_t& columns) noexcept {
    if(input_geometry(n,0,Rank::Matrix,rows,columns))return true;
    std::size_t unused=0;
    if(!input_geometry(n,0,Rank::Vector,columns,unused))return false;
    rows=1;return true;
}
bool read_lags(const void* context,std::size_t row,std::span<float> output) noexcept {
    const auto& source=*static_cast<const NumericOperationInput*>(context);
    if(source.value.contract->shape.rank==Rank::Matrix)return read_row(context,row,output);
    if(row || output.size()!=source.value.actual[0])return false;
    if(try_read_native_float32_row(source.value,0,output))return true;
    for(std::size_t i=0;i<output.size();++i)if(load_element(source.value,{0,i,0},output[i])!=Status::ok)return false;
    return true;
}
bool has_activity(const NumericOperationInput& input) noexcept {
    const auto values=native_matrix_values(input);
    if(!values.empty())return std::any_of(values.begin(),values.end(),[](float value){return value!=0.f;});
    for(std::size_t row=0;row<input.value.actual[0];++row)for(std::size_t column=0;column<input.value.actual[1];++column){
        float value=0;if(load_element(input.value,{0,row,column},value)!=Status::ok || value!=0)return true;
    }
    return false;
}
bool write_matrix(NumericOperationOutput& out,std::span<const float> values,std::size_t rows,std::size_t columns) noexcept {
    if(values.size()!=rows*columns || !set_shape(out,rows,columns))return false;
    for(std::size_t row=0;row<rows;++row)
        if(!write_row(&out,row,values.subspan(row*columns,columns)))return false;
    return true;
}
class Tempo final:public SequenceOperation {
public:
    std::unique_ptr<dataflow_runtime::PreparedNumericOperation> clone() const override {return std::make_unique<Tempo>(*this);}
    bool prepare(const dataflow_runtime::NumericOperationNodeView& n) {
        std::size_t a=0,b=0;TempoEstimatorConfig c;
        diagnostics_=n.outputs.size()==4;
        if(!lag_geometry(n,a,b) || !tempo_config(n,c) || !flag(n,"silence_zero",false,silence_zero_) || !kernel_.prepare(a,b,c,diagnostics_))return false;
        aggregated_=c.aggregate!=TempoAggregation::None;output_.resize(aggregated_?1:a);return true;
    }
    std::size_t object_bytes() const noexcept override {return sizeof(*this);}
    std::size_t workspace_bytes() const noexcept override {return kernel_.workspace_bytes()+output_.capacity()*sizeof(float);}
private:
    bool run(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out) noexcept override {
        const auto& value=*input_at(in,0);const auto* prior=available_input_at(in,1);
        const auto frames=value.value.contract->shape.rank==Rank::Vector?1:value.value.actual[0];
        const auto count=aggregated_?1:frames;
        auto result=std::span(output_).first(count);
        if(!kernel_.process({&value,read_lags},frames,result,prior?prior->contiguous_float32:std::span<const float>{}))return false;
        if(silence_zero_ && !has_activity(value))std::fill(result.begin(),result.end(),0.f);
        return write_values(*output_at(out,0),result) && (!diagnostics_ || publish_diagnostics(out));
    }
    bool publish_diagnostics(std::span<NumericOperationOutput> out) noexcept {
        const auto rows=kernel_.diagnostic_frames(),lags=kernel_.candidate_bpm().size();
        return write_values(*output_at(out,1),kernel_.candidate_bpm()) &&
            write_matrix(*output_at(out,2),kernel_.candidate_scores(),rows,lags) && write_matrix(*output_at(out,3),kernel_.candidate_values(),rows,lags);
    }
    PreparedTempoEstimator kernel_;std::vector<float> output_;bool aggregated_=true,silence_zero_=false,diagnostics_=false;
};
bool prior_contract(const dataflow_runtime::NumericOperationNodeView& n,std::size_t lags) noexcept {
    if(!contract(n,domain::PortDirection::Input,1))return true;
    std::size_t a=0,b=0;return input_geometry(n,1,Rank::Vector,a,b) && a==lags;
}
}
PreparedSequence prepare_tempo(const dataflow_runtime::NumericOperationNode& node) {
    const auto n=definition(node);
    if(n.kind=="TempoEstimate"){auto op=std::make_unique<Tempo>();return op->prepare(n)?std::move(op):nullptr;}
    return {};
}
namespace {
struct TempoStorage {std::size_t bytes=0,count=0,object=0;};
bool estimator_storage(const dataflow_runtime::NumericOperationNodeView& node,TempoStorage& storage) noexcept {
    std::size_t rows=0,lags=0;TempoEstimatorConfig config;
    if(!lag_geometry(node,rows,lags) || !tempo_config(node,config) || !prior_contract(node,lags) ||
       !PreparedTempoEstimator::storage_bytes(rows,lags,config,storage.bytes,node.outputs.size()==4))return false;
    storage.count=config.aggregate==TempoAggregation::None?rows:1;storage.object=sizeof(Tempo);return true;
}
bool diagnostic_outputs(const dataflow_runtime::NumericOperationNodeView& node) noexcept {
    if(node.kind!="TempoEstimate" || node.outputs.size()==1)return true;
    std::size_t frames=0,lags=0;TempoEstimatorConfig c;
    if(node.outputs.size()!=4 || !lag_geometry(node,frames,lags) || !tempo_config(node,c))return false;
    const auto rows=c.aggregate==TempoAggregation::None?frames:1;
    return output_geometry(node,1,Rank::Vector,lags) && output_geometry(node,2,Rank::Matrix,rows,lags) && output_geometry(node,3,Rank::Matrix,rows,lags);
}
}

domain::ProcessingSupport assess_tempo(const dataflow_runtime::NumericOperationNodeView& n,const dataflow_runtime::NumericOperationProfile& p) noexcept {
    TempoStorage storage;domain::ProcessingSupport support;
    if(n.kind=="TempoEstimate"){if(!estimator_storage(n,storage))return {};}
    else return {};
    const bool output=output_geometry(n,0,Rank::Vector,storage.count) || (storage.count==1 && output_geometry(n,0,Rank::Scalar,1));
    if(!prepared_storage::add_array(storage.bytes,storage.count,sizeof(float)) || !output || !diagnostic_outputs(n))return {};
    descriptor_resources(n,p,storage.object,storage.bytes,support);return support;
}
}
