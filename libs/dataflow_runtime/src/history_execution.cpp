#include "history_execution.h"
#include "frame_access.h"
#include <signal_contracts/native_float_rows.h>
#include <algorithm>
#include <cmath>
#include <cstring>
namespace dataflow_runtime::detail {
void select_filled_history(const PlanNode& node,const State& state,NumericView& view) noexcept {
    if(!node.history_filled_only || !view.ring.capacity)return;
    const auto missing=view.ring.capacity-state.progress;
    view.actual[0]=state.progress;
    view.ring.oldest=(view.ring.oldest+missing)%view.ring.capacity;
    if(!view.coordinates.axes[0].empty())view.coordinates.axes[0]=view.coordinates.axes[0].subspan(missing*8,state.progress*8);
    if(!view.ring.silence_mask.empty())view.ring.silence_mask=view.ring.silence_mask.subspan(missing,state.progress);
}
namespace {
class HistoryWriter {
    const PlanNode& node;
    State& state;
    const DataFrameView& current;
    MutableNumericView output;
    const NumericView& source;
    const std::size_t capacity,physical;
    bool scalar() const noexcept {return output.contract->shape.rank==Rank::Vector;}
    bool packed_byte_row() const noexcept {
        const auto& representation=source.contract->representation;
        return source.contract->dtype==DType::UInt8 && output.contract->dtype==DType::UInt8 &&
            source.contract->shape.rank==Rank::Vector && output.contract->shape.rank==Rank::Matrix &&
            representation==output.contract->representation && representation.encoding==StorageEncoding::Native &&
            !representation.valid_bits && representation.alignment==1 && !source.ring.capacity && !source.semantic_silence &&
            source.planes.size()==1 && output.planes.size()==1 && source.planes.front().stride_bytes[0]==1 &&
            output.planes.front().stride_bytes[1]==1;
    }
    bool copy_packed_byte_row(std::size_t width) noexcept {
        if(!width || !packed_byte_row() || width>output.actual[1] || physical>=capacity)return false;
        const auto start=source.planes.front().offset;
        const auto& plane=output.planes.front();const auto stride=plane.stride_bytes[0];
        if(start>source.storage.size() || width>source.storage.size()-start ||
           plane.offset>output.storage.size() || stride<width || physical>(output.storage.size()-plane.offset)/stride)return false;
        const auto offset=plane.offset+physical*stride;
        if(width>output.storage.size()-offset)return false;
        std::uint64_t bits=0;
        if(load_bits(source,{},DType::UInt8,bits)!=Status::ok ||
           load_bits(output.view(),{0,physical,0},DType::UInt8,bits)!=Status::ok)return false;
        std::memmove(output.storage.data()+offset,source.storage.data()+start,width);
        return true;
    }
    Status copy_element(std::size_t plane,std::size_t column) noexcept {
                std::uint64_t bits=0;
                const auto input_index=scalar()?ElementIndex{plane,0,0}:ElementIndex{plane,column,0};
                auto status=load_bits(source,input_index,source.contract->dtype,bits);
                if(status!=Status::ok)return status;
                const auto output_index=scalar()?ElementIndex{plane,physical,0}:ElementIndex{plane,physical,column};
                status=store_bits(output,output_index,output.contract->dtype,bits);
                if(status!=Status::ok)return status;
        return Status::ok;
    }
    bool copy_contiguous_row(std::size_t width) noexcept {
        if(scalar())return false;
        auto physical_output=output;
        physical_output.ring={};
        return try_copy_native_float_vector_to_row(source,physical_output,physical) || copy_packed_byte_row(width);
    }
    Status copy_row() noexcept {
        const auto width=scalar()?std::size_t{1}:source.actual[0];
        if(copy_contiguous_row(width))return Status::ok;
        for(std::size_t plane=0;plane<output.planes.size();++plane)
            for(std::size_t column=0;column<width;++column){
                const auto status=copy_element(plane,column);if(status!=Status::ok)return status;
            }
        return Status::ok;
    }
    void advance() noexcept {
        state.frames=capacity;state.progress=std::min(state.progress+1,capacity);
        state.oldest=(state.oldest+1)%capacity;++state.row_ordinal;
        output.actual={state.frames,scalar()?std::size_t{1}:source.actual[0]};
        output.ring={capacity,state.oldest,{}};
    }
    void feature_coordinates() noexcept {
        if(scalar() || output.contract->coordinates[1].mode!=CoordinateMode::ExplicitFloat64LE)return;
        auto& coordinates=state.numeric_outputs[0].coordinates[1];
        std::copy(source.coordinates.axes[0].begin(),source.coordinates.axes[0].end(),coordinates.begin());
        output.coordinates.axes[1]={coordinates.data(),source.actual[0]*8};
    }
    Status time_coordinates() noexcept {
        if(output.contract->coordinates[0].mode!=CoordinateMode::ExplicitFloat64LE)return Status::ok;
        const double coordinate=output.contract->coordinates[0].unit==NumericUnit::Frames?
            double(state.row_ordinal):double(current.stamp.timestamp_ticks)*
            double(source.contract->clock.tick_seconds.numerator)/double(source.contract->clock.tick_seconds.denominator);
        if(!std::isfinite(coordinate))return Status::overflow;
        std::uint64_t bits=0;std::memcpy(&bits,&coordinate,8);
        auto& coordinates=state.numeric_outputs[0].coordinates[0];
        for(std::size_t byte=0;byte<8;++byte)
            coordinates[physical*8+byte]=coordinates[(physical+capacity)*8+byte]=std::byte((bits>>(byte*8))&255);
        output.coordinates.axes[0]={coordinates.data()+state.oldest*8,state.frames*8};
        return Status::ok;
    }
    Status publish() noexcept {
        auto stamp=current.stamp;stamp.sequence=++state.output_sequence;
        auto view=output.view();select_filled_history(node,state,view);
        state.numeric_frames[0]={stamp,view};
        auto count=mutable_output(node,state,1);
        const auto status=store_element(count,{0,0,0},std::uint64_t(state.progress));
        if(status!=Status::ok)return status;
        state.numeric_frames[1]={stamp,count.view()};
        return Status::ok;
    }
public:
    HistoryWriter(const PlanNode& prepared,State& context,const DataFrameView& input) noexcept
        :node(prepared),state(context),current(input),output(mutable_output(node,state,0)),
         source(std::get<NumericView>(current.payload)),capacity(output.actual[0]),physical(state.oldest){}
    HistoryAppendResult append() noexcept {
        output.ring={capacity,0,{}};
        if(state.row_ordinal==UINT64_MAX || state.output_sequence==UINT64_MAX)return {Status::overflow,false};
        {const auto status=copy_row();if(status!=Status::ok)return {status,true};}
        advance();feature_coordinates();
        {const auto status=time_coordinates();if(status!=Status::ok)return {status,true};}
        const auto status=publish();return {status,status!=Status::ok};
    }
};
}
HistoryAppendResult append_history(const PlanNode& node,State& state,const DataFrameView& current,const FrameLimits&) noexcept {
    return HistoryWriter(node,state,current).append();
}
}
