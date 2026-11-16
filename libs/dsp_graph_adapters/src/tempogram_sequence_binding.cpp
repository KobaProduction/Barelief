#include "operation_support.h"
#include <domain/numeric/temporal_operations.h>
#include <dsp_kernels/tempogram_sequence.h>
#include <algorithm>

namespace dsp_graph_adapters::detail {
using namespace dataflow_runtime;
using namespace dsp_kernels;
using namespace signal_contracts;
namespace {
using Settings=domain::TemporalOperationParameters;
TemporalWindowConfig window_config(const Settings& p) noexcept {
    return {p.window_length,p.hop,p.function,p.periodic,p.center,TemporalTail(p.tail),p.odd_center_ceil,p.empty_centered_frame};
}
SpectralAutocorrelationConfig correlation_config(const Settings& p) noexcept {
    return {p.fft_size,p.spectrum_divisor,p.spectral_exponent,p.inverse_scale,CorrelationNormalization(p.correlation_normalization),
        AutocorrelationInverseOutput(p.inverse_output),AutocorrelationTransform(p.transform),AutocorrelationFftLength(p.fft_length)};
}
TempogramSequenceConfig config(const Settings& p) noexcept {
    const CurveInterpolationConfig interpolation{CurveInterpolation(p.interpolation_kind),p.spline_order,p.fill_below,p.fill_above,
        p.extrapolate,p.bounds_error,p.keep_infinite_coordinates,p.source_linear};
    return {TempogramMethod(p.method),float(p.input_rate),{window_config(p),VectorNormalization(p.normalization),
        p.norm_exponent,correlation_config(p),TemporalPadding(p.padding)},interpolation};
}
bool settings(const NumericOperationNodeView& n,Settings& result) noexcept {
    // The settings parser sees only explicit parameters, never graph ports.
    domain::ResolvedProcessingNode binding;binding.kind=n.kind;binding.parameters=n.parameters;
    return domain::tempogram_sequence_settings(binding,result);
}
std::size_t output_width(const Settings& p,domain::PortId port) noexcept {
    const auto bins=p.window_length/2+1;
    if(port==7)return p.method?bins:p.window_length-1;
    return port==3 || port==4 || (!port && p.method)?bins:p.window_length;
}
bool valid_outputs(const NumericOperationNodeView& n,const Settings& p,std::size_t frames) noexcept {
    if(n.outputs.size()!=8)return false;
    for(domain::PortId port=0;port<8;++port)
        if(!output_geometry(n,port,port==7?Rank::Vector:Rank::Matrix,port==7?output_width(p,port):frames,
            port==7?1:output_width(p,port)))return false;
    return true;
}
bool write_row(NumericOperationOutput& out,std::size_t row,std::span<const float> values,
               std::size_t stride=1,std::size_t start=0) noexcept {
    for(std::size_t column=0;column<out.value.actual[1];++column)
        if(store_element(out.value,{0,row,column},values[start+column*stride])!=Status::ok)return false;
    return true;
}
bool write_acf(std::span<NumericOperationOutput> out,std::size_t row,const AutocorrelationTempogramView& value) noexcept {
    return write_row(out[1],row,value.raw_autocorrelation) && write_row(out[2],row,value.normalized_values) &&
        write_row(out[5],row,value.windowed_input);
}
bool write_fourier(std::span<NumericOperationOutput> out,std::size_t row,const FourierTempogramView& value) noexcept {
    return write_row(out[3],row,value.complex_values,2) && write_row(out[4],row,value.complex_values,2,1) &&
        write_row(out[6],row,value.windowed_input);
}
struct Grid {double origin=0,step=0;};
Grid grid(const Settings& p,domain::PortId port,std::size_t axis) noexcept {
    if(port!=7 && !axis)return {p.input_origin_s,double(p.hop)/p.input_rate};
    if(port==3 || port==4 || (p.method && (port==0 || port==7)))return {0,p.input_rate/double(p.window_length)};
    const auto center=p.center?p.window_length/2+std::size_t(p.odd_center_ceil && p.window_length%2):0;
    const auto first=port==7?1.:(port==5 || port==6)?-double(center):0.;
    return {first/p.input_rate,1/p.input_rate};
}
bool coordinates(NumericOperationOutput& out,const Settings& p) noexcept {
    for(std::size_t axis=0;axis<2;++axis){
        if(!out.coordinates.available(axis))continue;
        const auto values=grid(p,out.port,axis);
        for(std::size_t i=0;i<out.value.actual[axis];++i)
            if(numeric_operation_coordinate(out,axis,i,values.origin+double(i)*values.step)!=Status::ok)return false;
        if(numeric_operation_axis(out,axis,out.value.actual[axis])!=Status::ok)return false;
    }
    return true;
}
class Tempogram final:public SequenceOperation {
public:
    bool prepare(const Settings& p){
        settings_=p;settings_.coefficients={};
        if(!kernel_.prepare(config(p),p.coefficients))return false;
        row_.resize(kernel_.columns());return true;
    }
    std::size_t object_bytes() const noexcept override {return sizeof(*this);}
    std::size_t workspace_bytes() const noexcept override {return kernel_.workspace_bytes()+row_.capacity()*sizeof(float);}
private:
    bool write_matrix_shapes(std::span<NumericOperationOutput> out,std::size_t frames) noexcept {
        for(domain::PortId port=0;port<7;++port){
            if(!set_shape(out[port],frames,output_width(settings_,port)))return false;
            if(fill_silence(out[port].value,limits_.frame)!=Status::ok)return false;
        }
        return true;
    }
    bool compute_row(std::span<NumericOperationOutput> out,std::span<const float> input,std::size_t row) noexcept {
        if(!kernel_.process_frame(input,row,row_))return false;
        const auto result=kernel_.view();
        return write_row(out[0],row,result.values,result.complex_output?2:1) &&
            (settings_.method==1 || write_acf(out,row,result.autocorrelation)) &&
            (settings_.method==0 || write_fourier(out,row,result.fourier));
    }
    bool run(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out) noexcept override {
        const auto samples=in[0].contiguous_float32;const auto frames=kernel_.frames(samples.size());
        if(!write_matrix_shapes(out,frames))return false;
        for(std::size_t row=0;row<frames;++row)if(!compute_row(out,samples,row))return false;
        const auto bpm=kernel_.coordinates_bpm().subspan(std::size_t(settings_.method==0));
        return write_values(out[7],bpm) && std::all_of(out.begin(),out.end(),[&](auto& output){return coordinates(output,settings_);});
    }
    Settings settings_;
    PreparedTempogramSequence kernel_;
    std::vector<float> row_;
};
}
PreparedSequence prepare_tempogram_sequence(const NumericOperationNode& n) {
    Settings p;if(!settings(definition(n),p))return {};
    auto next=std::make_unique<Tempogram>();return next->prepare(p)?std::move(next):nullptr;
}
domain::ProcessingSupport assess_tempogram_sequence(const NumericOperationNodeView& n,const NumericOperationProfile& profile) noexcept {
    Settings p;std::size_t samples=0,columns=0,frames=0,scratch=0;domain::ProcessingSupport result;
    if(!input_geometry(n,0,Rank::Vector,samples,columns) || !settings(n,p) ||
       !PreparedTempogramSequence::frame_count(config(p),samples,frames) || !valid_outputs(n,p,frames) ||
       !PreparedTempogramSequence::storage_bytes(config(p),p.coefficients,scratch))return {};
    const auto row=p.method==1?2*output_width(p,0):output_width(p,0);
    if(!prepared_storage::add_array(scratch,row,sizeof(float)))return {};
    descriptor_resources(n,profile,sizeof(Tempogram),scratch,result);return result;
}
}
