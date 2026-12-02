#include "operation_support.h"
#include <dsp_graph_adapters/factory.h>
#include <domain/numeric/temporal_operations.h>
#include <dsp_kernels/tempogram_sequence.h>
#include <signal_contracts/native_float_rows.h>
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
    const auto columns=out.value.actual[1];
    if(!columns)return true;
    if(!stride || start>=values.size() || (columns-1)>(values.size()-1-start)/stride)return false;
    if(try_write_native_float32_row(out.value,row,values.subspan(start),stride))return true;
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
struct TempogramWorkspace {
    PreparedTempogramSequence kernel;

    bool prepare(const Settings& p) {
        return kernel.prepare(config(p),p.coefficients);
    }
    std::size_t bytes() const noexcept {
        return kernel.workspace_bytes();
    }
    bool evaluate(std::span<NumericOperationOutput> out,std::span<const float> input,
                  std::size_t index,std::size_t method) noexcept {
        if(!kernel.process_frame(input,index))return false;
        const auto result=kernel.view();
        return write_row(out[0],index,result.values,result.complex_output?2:1) &&
            (method==1 || write_acf(out,index,result.autocorrelation)) &&
            (method==0 || write_fourier(out,index,result.fourier));
    }
};

std::size_t row_participants(const TempogramRowExecutor* rows) noexcept {
    return rows?rows->participants():1;
}
bool bounded_participants(std::size_t count) noexcept {
    return count && count<=TempogramRowExecutor::max_participants;
}

// The common preflight already checks cross-port storage disjointness. Each
// participant may write only separate native matrix rows within one port.
bool independent_rows(const NumericOperationOutput& output) noexcept {
    const auto& view=output.value;
    if(!view.contract || view.planes.size()!=1 || view.ring.capacity || !view.ring.silence_mask.empty())return false;
    const auto& plane=view.planes.front();
    std::size_t width=0;
    return view.contract->dtype==DType::Float32 && view.contract->representation.encoding==StorageEncoding::Native &&
        numeric_operation_mul_bytes(view.actual[1],sizeof(float),width) &&
        plane.stride_bytes[1]==sizeof(float) && plane.stride_bytes[0]>=width;
}

class Tempogram final:public SequenceOperation {
public:
    Tempogram(std::shared_ptr<const TempogramRowExecutor> executor,std::shared_ptr<TempogramBatchObserver> observer)
        :executor_(std::move(executor)),observer_(std::move(observer)){}
    bool prepare(const Settings& p) {
        const auto count=row_participants(executor_.get());
        if(!bounded_participants(count) || !owner_.prepare(p))return false;
        settings_=p;settings_.coefficients={};
        workers_.resize(count-1);
        return std::all_of(workers_.begin(),workers_.end(),[&](auto& work){return work.prepare(p);});
    }
    std::unique_ptr<PreparedNumericOperation> clone() const override {
        if(!descriptor_)return {};
        auto next=prepare_tempogram_sequence(descriptor_->node,executor_,observer_);
        if(next)next->bind(descriptor_,limits_);
        return next;
    }
    std::size_t object_bytes() const noexcept override {return sizeof(*this);}
    std::size_t workspace_bytes() const noexcept override {
        auto bytes=owner_.bytes()+workers_.capacity()*sizeof(TempogramWorkspace);
        for(const auto& work:workers_)bytes+=work.bytes();
        return bytes;
    }
private:
    bool write_matrix_shapes(std::span<NumericOperationOutput> out,std::size_t frames) noexcept {
        for(domain::PortId port=0;port<7;++port){
            if(!set_shape(out[port],frames,output_width(settings_,port)))return false;
            if(fill_silence(out[port].value,limits_.frame)!=Status::ok)return false;
        }
        return true;
    }
    struct Batch {
        Tempogram& operation;
        std::span<NumericOperationOutput> out;
        std::span<const float> samples;
        std::size_t frames;
        bool evaluate(TempogramWorkspace& workspace,std::size_t first,std::size_t end) const noexcept {
            for(auto row=first;row<end;++row)
                if(!workspace.evaluate(out,samples,row,operation.settings_.method))return false;
            return true;
        }
        static bool invoke(void* context,std::size_t participant) noexcept {
            const auto& batch=*static_cast<const Batch*>(context);
            auto& op=batch.operation;
            const auto count=op.workers_.size()+1;
            if(participant>=count)return false;
            auto& workspace=participant?op.workers_[participant-1]:op.owner_;
            const auto rows=batch.frames/count,extra=batch.frames%count;
            const auto first=rows*participant+std::min(participant,extra);
            return batch.evaluate(workspace,first,first+rows+std::size_t(participant<extra));
        }
    };
    bool compute_rows(std::span<NumericOperationOutput> out,std::span<const float> samples,std::size_t frames) noexcept {
        Batch batch{*this,out,samples,frames};
        if(observer_ && frames>1)return observe_serial(batch);
        if(workers_.empty() || frames<=workers_.size() || !std::all_of(out.begin(),out.begin()+7,independent_rows))
            return batch.evaluate(owner_,0,frames);
        return executor_->execute(&batch,Batch::invoke);
    }
    bool observe_serial(const Batch& batch) noexcept {
        if(!batch.evaluate(owner_,0,1))return false;
        observer_->first_row();
        if(!batch.evaluate(owner_,1,batch.frames))return false;
        observer_->last_row();
        return true;
    }
    bool run(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out) noexcept override {
        const auto samples=in[0].contiguous_float32;
        const auto frames=owner_.kernel.frames(samples.size());
        if(!write_matrix_shapes(out,frames) || !compute_rows(out,samples,frames))return false;
        const auto bpm=owner_.kernel.coordinates_bpm().subspan(std::size_t(settings_.method==0));
        return write_values(out[7],bpm) && std::all_of(out.begin(),out.end(),[&](auto& output){return coordinates(output,settings_);});
    }
    Settings settings_;
    TempogramWorkspace owner_;
    std::vector<TempogramWorkspace> workers_;
    std::shared_ptr<const TempogramRowExecutor> executor_;
    std::shared_ptr<TempogramBatchObserver> observer_;
};

bool workspace_bound(const Settings& p,std::size_t count,std::size_t& scratch) noexcept {
    std::size_t local=0;
    return bounded_participants(count) && PreparedTempogramSequence::storage_bytes(config(p),p.coefficients,local) &&
        prepared_storage::add_array(scratch,count,local) &&
        prepared_storage::add_array(scratch,count-1,sizeof(TempogramWorkspace));
}
}

PreparedSequence prepare_tempogram_sequence(const NumericOperationNode& n,std::shared_ptr<const TempogramRowExecutor> rows,
    std::shared_ptr<TempogramBatchObserver> observer) {
    Settings p;if(!settings(definition(n),p))return {};
    auto next=std::make_unique<Tempogram>(std::move(rows),std::move(observer));return next->prepare(p)?std::move(next):nullptr;
}
domain::ProcessingSupport assess_tempogram_sequence(const NumericOperationNodeView& n,const NumericOperationProfile& profile,
    const TempogramRowExecutor* rows) noexcept {
    Settings p;std::size_t samples=0,columns=0,frames=0,scratch=0;domain::ProcessingSupport result;
    if(!input_geometry(n,0,Rank::Vector,samples,columns) || !settings(n,p) ||
       !PreparedTempogramSequence::frame_count(config(p),samples,frames) || !valid_outputs(n,p,frames) ||
       !workspace_bound(p,row_participants(rows),scratch))return {};
    descriptor_resources(n,profile,sizeof(Tempogram),scratch,result);return result;
}
}
