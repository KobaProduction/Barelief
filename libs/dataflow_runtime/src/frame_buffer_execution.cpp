#include "transform_execution.h"
#include "frame_access.h"
#include "signal_time.h"
#include <signal_contracts/native_float_rows.h>
#include <algorithm>
#include <cstring>
namespace dataflow_runtime::detail {
namespace {
std::span<const std::byte> packed_pcm16(const NumericView& view) noexcept {
    constexpr auto width=sizeof(std::int16_t);
    if(!view.contract || view.contract->dtype!=DType::Int16 || view.contract->shape.rank!=Rank::Vector ||
       view.ring.capacity || view.semantic_silence || view.planes.size()!=1 || !view.actual[0])return {};
    const auto& representation=view.contract->representation;
    if(representation.encoding!=StorageEncoding::Native || representation.layout!=ChannelLayout::Planar ||
       (representation.valid_bits && representation.valid_bits!=16) ||
       !representation.alignment || width%representation.alignment)return {};
    const auto& plane=view.planes.front();
    if(plane.stride_bytes[0]!=width || plane.offset>view.storage.size() ||
       view.actual[0]>(view.storage.size()-plane.offset)/width)return {};
    std::uint64_t first=0;
    if(load_bits(view,{},DType::Int16,first)!=Status::ok)return {};
    return view.storage.subspan(plane.offset,view.actual[0]*width);
}
class FrameBufferExecution {
    const PlanNode& node;
    State& state;
    const DataFrameView& input;
    const NumericView& source;
    const TransformDelivery delivery;
    MutableNumericView output;
    bool advance(std::size_t count,std::size_t capacity) noexcept {
        const auto tail=capacity-state.oldest;
        state.oldest=count<tail?state.oldest+count:count-tail;
        if(state.frames<capacity){
            state.frames+=count;
            return state.frames==capacity;
        }
        state.progress+=count;
        if(state.progress<node.frame_hop)return false;
        state.progress=0;
        return true;
    }
    template<typename Scalar> Status copy_samples(std::span<const Scalar> samples) noexcept {
        for(std::size_t i=0;i<samples.size();++i){
            const auto status=store_element(output,{0,i,0},samples[(state.oldest+i)%samples.size()]);
            if(status!=Status::ok)return status;
        }
        return Status::ok;
    }
    template<typename Scalar> Status copy_frame_from(std::span<const Scalar> samples,std::span<std::byte> destination) noexcept {
        const auto ring=std::as_bytes(samples);
        if(destination.empty() || destination.size()!=ring.size())return copy_samples(samples);
        const auto head=state.oldest*sizeof(Scalar);
        const auto tail=ring.size()-head;
        std::memcpy(destination.data(),ring.data()+head,tail);
        if(head)std::memcpy(destination.data()+tail,ring.data(),head);
        return Status::ok;
    }
    Status copy_frame() noexcept {
        if(source.contract->dtype!=DType::Int16)
            return copy_frame_from(std::span<const float>(state.pcm),packed_native_float32_vector_bytes(output));
        const auto packed=packed_pcm16(output.view());
        const auto target=packed.empty()?std::span<std::byte>{}:output.storage.subspan(output.planes.front().offset,packed.size());
        return copy_frame_from(std::span<const std::int16_t>(state.pcm16),target);
    }
    Status end_timestamp(std::size_t offset,FrameStamp& stamp) const noexcept {
        const auto& clock=source.contract->clock;if(!clock.sample_rate || clock.tick_seconds.numerator<=0)return Status::ok;
        std::uint64_t delta=0;
        if(!divide_products(offset,clock.tick_seconds.denominator,clock.sample_rate,std::uint64_t(clock.tick_seconds.numerator),delta) ||
           delta>std::uint64_t(INT64_MAX) || stamp.timestamp_ticks>INT64_MAX-std::int64_t(delta))return Status::overflow;
        stamp.timestamp_ticks+=std::int64_t(delta);return Status::ok;
    }
    Status frame_stamp(std::size_t offset,FrameStamp& stamp) noexcept {
        stamp=input.stamp;stamp.sequence=++state.row_ordinal;stamp.discontinuity=state.pending_discontinuity;state.pending_discontinuity=false;
        const auto shifted=shift_timestamp(offset,stamp);if(shifted!=Status::ok)return shifted;
        return sample_interval(offset,stamp);
    }
    Status sample_interval(std::size_t offset,FrameStamp& stamp) noexcept {
        if(!stamp.has_sample_interval)return Status::ok;
        const auto advanced=std::int64_t(offset)+1,count=std::int64_t(output.actual[0]);
        if(stamp.sample_begin>INT64_MAX-advanced)return Status::overflow;
        const auto end=stamp.sample_begin+advanced;if(end<INT64_MIN+count)return Status::overflow;
        stamp.sample_begin=end-count;stamp.sample_count=std::uint64_t(count);return Status::ok;
    }
    Status shift_timestamp(std::size_t offset,FrameStamp& stamp) noexcept {
        if(!source.contract->clock.sample_rate)return Status::ok;
        std::int64_t delta=0;
        if(!sample_offset_ticks(std::int64_t(offset)+1-std::int64_t(output.actual[0]),source.contract->clock,delta))return Status::overflow;
        if((delta>0 && stamp.timestamp_ticks>INT64_MAX-delta) || (delta<0 && stamp.timestamp_ticks<INT64_MIN-delta))return Status::overflow;
        stamp.timestamp_ticks+=delta;return Status::ok;
    }
    Status emit(std::size_t offset) noexcept {
        FrameStamp stamp;const auto status=frame_stamp(offset,stamp);if(status!=Status::ok)return status;
        const auto copied=copy_frame();if(copied!=Status::ok)return copied;
        state.numeric_frames[0]={stamp,output.view()};delivery.emit(delivery.user);return Status::ok;
    }
    template<typename Scalar> Status consume_value(std::size_t index,std::span<Scalar> samples) noexcept {
        Scalar value=0;const auto loaded=load_element(source,{0,index,0},value);
        if(loaded!=Status::ok)return loaded;
        samples[state.oldest]=value;
        return advance(1,samples.size())?emit(index):Status::ok;
    }
    template<typename Scalar> Status consume_elements(std::span<Scalar> samples) noexcept {
        for(std::size_t i=0;i<source.actual[0];++i){
            const auto status=consume_value(i,samples);
            if(status!=Status::ok)return status;
        }
        return Status::ok;
    }
    void append_packed(std::span<std::byte> ring,std::span<const std::byte> bytes,std::size_t width) noexcept {
        const auto start=state.oldest*width;
        const auto tail=std::min(ring.size()-start,bytes.size());
        std::memcpy(ring.data()+start,bytes.data(),tail);
        if(tail<bytes.size())std::memcpy(ring.data(),bytes.data()+tail,bytes.size()-tail);
    }
    Status consume_packed(std::span<std::byte> ring,std::span<const std::byte> bytes,std::size_t width) noexcept {
        const auto capacity=ring.size()/width;
        std::size_t consumed=0;
        while(!bytes.empty()){
            const auto until_window=state.frames<capacity?capacity-state.frames:node.frame_hop-state.progress;
            const auto count=std::min(until_window,bytes.size()/width);
            const auto chunk=bytes.first(count*width);
            append_packed(ring,chunk,width);
            bytes=bytes.subspan(chunk.size());
            consumed+=count;
            if(!advance(count,capacity))continue;
            const auto status=emit(consumed-1);
            if(status!=Status::ok)return status;
        }
        return Status::ok;
    }
    template<typename Scalar> Status consume(std::span<Scalar> ring,std::span<const std::byte> packed) noexcept {
        if(packed.empty() || node.frame_hop>ring.size())return consume_elements(ring);
        return consume_packed(std::as_writable_bytes(ring),packed,sizeof(Scalar));
    }
public:
    FrameBufferExecution(const PlanNode& prepared,State& context,const DataFrameView& frame,TransformDelivery sink) noexcept
        :node(prepared),state(context),input(frame),source(std::get<NumericView>(frame.payload)),delivery(sink),output(mutable_output(node,state,0)){}
    Status run(const FrameLimits& limits) noexcept {
        state.pending_discontinuity|=input.stamp.discontinuity;
        if(!node.frame_hop || (state.pcm.empty() && state.pcm16.empty()) || (source.contract->dtype!=DType::Float32 && source.contract->dtype!=DType::Int16) || source.contract->shape.rank!=Rank::Vector)return Status::incompatible_contract;
        const auto valid=validate_values(source,ValueDomain::FiniteOnly,limits);if(valid!=Status::ok)return valid;
        if(source.contract->dtype==DType::Int16)return consume(std::span(state.pcm16),packed_pcm16(source));
        return consume(std::span(state.pcm),packed_native_float32_vector_bytes(source));
    }
};
}
TransformResult execute_frame_buffer(const PlanNode& node,State& state,const DataFrameView& frame,const FrameLimits& limits,TransformDelivery delivery) noexcept {
    const auto status=FrameBufferExecution(node,state,frame,delivery).run(limits);
    return {status==Status::ok?status:delivery.reject(delivery.user,status),true};
}
}
