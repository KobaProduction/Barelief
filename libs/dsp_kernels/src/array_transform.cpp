#include <dsp_kernels/array_transform.h>
#include <dsp_kernels/sequence_statistics.h>
#include <signal_contracts/native_float_rows.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>
#include <type_traits>
#include <utility>

namespace dsp_kernels {
using namespace signal_contracts;

std::size_t array_selected_count(const ArraySelection& selection,std::size_t actual) noexcept {
    if(!selection.indices.empty())return selection.indices.size();
    if(actual<selection.first)return 0;
    const auto available=actual-selection.first;
    return selection.length?std::min(selection.length,available):available;
}

bool array_selection_length(const ArraySelection& selection,std::size_t actual,std::size_t& output) noexcept {
    if(!actual && selection.preserve_empty){output=0;return true;}
    const auto count=array_selected_count(selection,actual);
    if(selection.before>SIZE_MAX-count || selection.after>SIZE_MAX-count-selection.before)return false;
    const auto padded=count+selection.before+selection.after;
    if(selection.output_length && selection.output_length<padded)return false;
    output=selection.output_length?selection.output_length:padded;
    return true;
}

namespace {
template<class T,class Scalar> bool constant_in_range(Scalar value) noexcept {
    if constexpr(std::is_integral_v<T> && std::is_integral_v<Scalar>)return std::in_range<T>(value);
    if(!std::isfinite(value) || value<double(std::numeric_limits<T>::lowest()))return false;
    if constexpr(std::is_integral_v<T>)return std::trunc(value)==value && value<std::ldexp(1.,std::numeric_limits<T>::digits);
    return value<=double(std::numeric_limits<T>::max());
}

template<class T,class Scalar> bool constant_bits(Scalar value,std::uint64_t& bits) noexcept {
    if(!constant_in_range<T>(value))return false;
    using Bits=std::conditional_t<sizeof(T)==8,std::uint64_t,std::conditional_t<sizeof(T)==4,std::uint32_t,
        std::conditional_t<sizeof(T)==2,std::uint16_t,std::uint8_t>>>;
    bits=std::bit_cast<Bits>(T(value));
    return true;
}

template<class Scalar> bool encode_constant(DType type,Scalar value,std::uint64_t& bits) noexcept {
    switch(type){
    case DType::Float32:return constant_bits<float>(value,bits);
    case DType::Float64:return constant_bits<double>(value,bits);
    case DType::Int8:return constant_bits<std::int8_t>(value,bits);
    case DType::UInt8:return constant_bits<std::uint8_t>(value,bits);
    case DType::Int16:return constant_bits<std::int16_t>(value,bits);
    case DType::UInt16:return constant_bits<std::uint16_t>(value,bits);
    case DType::Int32:return constant_bits<std::int32_t>(value,bits);
    case DType::UInt32:return constant_bits<std::uint32_t>(value,bits);
    case DType::Int64:return constant_bits<std::int64_t>(value,bits);
    case DType::UInt64:return constant_bits<std::uint64_t>(value,bits);
    }
    return false;
}

Status check_constant(NumericContract scalar,std::uint64_t bits) noexcept {
    scalar.shape={};
    scalar.coordinates={};
    scalar.channel_order=scalar.channel_order.first(1);
    scalar.representation.alignment=1;
    scalar.semantic=Semantic::Numeric;
    scalar.history_element=Semantic::Numeric;
    std::array<std::byte,8> storage{};
    const PlaneLayout plane{};
    MutableNumericView probe{&scalar,storage,std::span(&plane,1),{1,1},{},{}};
    return store_bits(probe,{0,0,0},scalar.dtype,bits);
}

Status selected_index(const ArraySelection& selection,std::size_t actual,std::size_t at,std::size_t& index) noexcept {
    if(selection.indices.empty()){index=selection.first+at;return Status::ok;}
    const auto raw=double(selection.indices[at]);
    const auto bound=std::ldexp(1.,std::numeric_limits<std::ptrdiff_t>::digits);
    if(!std::isfinite(raw) || std::trunc(raw)!=raw || std::abs(raw)>=bound)return Status::invalid_argument;
    const auto magnitude=static_cast<std::size_t>(std::abs(raw));
    if(raw<0?magnitude>actual:magnitude>=actual)return Status::invalid_argument;
    index=raw<0?actual-magnitude:magnitude;
    return Status::ok;
}

struct AxisRead {
    const ArraySelection& selection;
    std::size_t count;
    std::uint64_t constant;

    Status operator()(const NumericView& input,ElementIndex index,std::uint64_t& bits) const noexcept {
        auto& selected=selection.axis?index.column:index.row;
        const bool inside=selected>=selection.before && selected-selection.before<count;
        if(!inside && selection.padding==ArrayPadding::Constant){bits=constant;return Status::ok;}
        if(!count)return Status::invalid_argument;
        const auto at=inside?selected-selection.before:selected<selection.before?0:count-1;
        const auto status=selected_index(selection,input.actual[selection.axis],at,selected);
        return status==Status::ok?load_bits(input,index,input.contract->dtype,bits):status;
    }
};

template<class Read>
Status copy_row(const NumericView& input,MutableNumericView& output,ElementIndex at,const Read& read) noexcept {
    for(;at.column<output.actual[1];++at.column){
        std::uint64_t bits=0;
        const auto loaded=read(input,at,bits);
        if(loaded!=Status::ok)return loaded;
        const auto stored=store_bits(output,at,output.contract->dtype,bits);
        if(stored!=Status::ok)return stored;
    }
    return Status::ok;
}

template<class Read>
Status copy_values(const NumericView& input,MutableNumericView& output,const Read& read) noexcept {
    for(std::size_t channel=0;channel<output.planes.size();++channel)
        for(std::size_t row=0;row<output.actual[0];++row){
            const auto status=copy_row(input,output,{channel,row,0},read);
            if(status!=Status::ok)return status;
        }
    return Status::ok;
}

bool compatible(const NumericView& input,const MutableNumericView& output) noexcept {
    return input.contract && output.contract && input.contract->dtype==output.contract->dtype &&
        input.planes.size()==output.planes.size() && !input.planes.empty();
}

bool try_copy_packed_float32_vector(const NumericView& input,MutableNumericView& output) noexcept {
    const auto source=packed_native_float32_vector_bytes(input);
    if(source.empty())return false;
    const auto destination=packed_native_float32_vector_bytes(output);
    if(source.size()!=destination.size())return false;
    std::memcpy(destination.data(),source.data(),source.size());
    return true;
}

bool matching_float32_matrices(const NumericView& input,const MutableNumericView& output) noexcept {
    return compatible(input,output) && input.contract->dtype==DType::Float32 && input.planes.size()==1 &&
        input.contract->shape.rank==Rank::Matrix && output.contract->shape.rank==Rank::Matrix && input.actual==output.actual;
}

struct RowMeasurements {
    float mean=0,correction=0,minimum=std::numeric_limits<float>::max(),maximum=-minimum;

    template<RowCenter Mode>
    Status include(float value,std::size_t count) noexcept {
        if constexpr(Mode==RowCenter::Mean){
            return accumulate_scaled_mean_float32(value,float(count),mean,correction)?Status::ok:Status::overflow;
        }else{
            minimum=std::min(minimum,value);
            maximum=std::max(maximum,value);
            return Status::ok;
        }
    }
};

Status read_finite(const NumericView& input,ElementIndex index,float& value) noexcept {
    const auto status=load_element(input,index,value);
    if(status!=Status::ok)return status;
    return std::isfinite(value)?Status::ok:Status::invalid_argument;
}

template<RowCenter Mode>
Status measure_center(const NumericView& input,std::size_t row,float& center) noexcept {
    if(!input.actual[1]){center=0;return Status::ok;}
    RowMeasurements measurements;
    for(std::size_t column=0;column<input.actual[1];++column){
        float value=0;
        const auto loaded=read_finite(input,{0,row,column},value);
        if(loaded!=Status::ok)return loaded;
        const auto measured=measurements.include<Mode>(value,input.actual[1]);
        if(measured!=Status::ok)return measured;
    }
    center=Mode==RowCenter::Mean?measurements.mean:std::midpoint(measurements.minimum,measurements.maximum);
    return Status::ok;
}

Status row_center(const NumericView& input,std::size_t row,RowCenter mode,float& center) noexcept {
    switch(mode){
    case RowCenter::Mean:return measure_center<RowCenter::Mean>(input,row,center);
    case RowCenter::Midrange:return measure_center<RowCenter::Midrange>(input,row,center);
    case RowCenter::ManualOffset:return Status::ok;
    }
    return Status::invalid_argument;
}

template<class Operation>
Status transform_row(const NumericView& input,MutableNumericView& output,std::size_t row,Operation operation) noexcept {
    for(std::size_t column=0;column<input.actual[1];++column){
        const ElementIndex index{0,row,column};
        float value=0;
        const auto loaded=read_finite(input,index,value);
        if(loaded!=Status::ok)return loaded;
        const float result=operation(value,column);
        if(!std::isfinite(result))return Status::overflow;
        const auto stored=store_element(output,index,result);
        if(stored!=Status::ok)return stored;
    }
    return Status::ok;
}
}

namespace {
Status center_row(const NumericView& input,MutableNumericView& output,std::size_t row,RowCenter mode,float manual_offset) noexcept {
    float center=manual_offset;
    const auto measured=row_center(input,row,mode,center);
    if(measured!=Status::ok)return measured;
    return transform_row(input,output,row,[center](float value,std::size_t){return value-center;});
}
}

Status array_constant_bits(const NumericContract& destination,const NumericLiteral& value,std::uint64_t& bits) noexcept {
    if(destination.channel_order.empty())return Status::invalid_argument;
    std::uint64_t encoded=0;
    if(!std::visit([&](auto scalar){return encode_constant(destination.dtype,scalar,encoded);},value))return Status::invalid_argument;
    const auto status=check_constant(destination,encoded);
    if(status==Status::ok)bits=encoded;
    return status;
}

Status copy_numeric_array(const NumericView& input,MutableNumericView& output,bool transpose) noexcept {
    if(!compatible(input,output))return Status::incompatible_contract;
    auto expected=input.actual;
    if(transpose)std::swap(expected[0],expected[1]);
    if(output.actual!=expected)return Status::incompatible_contract;
    if(!transpose && (try_copy_packed_float32_vector(input,output) ||
                      try_copy_native_float_matrix(input,output)))return Status::ok;
    return copy_values(input,output,[transpose](const NumericView& source,ElementIndex index,std::uint64_t& bits){
        if(transpose)std::swap(index.row,index.column);
        return load_bits(source,index,source.contract->dtype,bits);
    });
}

Status extract_numeric_array(const NumericView& input,MutableNumericView& output,const ArraySelection& selection,
                             std::uint64_t constant_bits) noexcept {
    if(!compatible(input,output))return Status::incompatible_contract;
    if(selection.axis>=input.actual.size() || (selection.padding!=ArrayPadding::Constant && selection.padding!=ArrayPadding::Edge))
        return Status::invalid_argument;
    const auto actual=input.actual[selection.axis];
    if(actual>std::size_t(PTRDIFF_MAX))return Status::invalid_argument;
    auto expected=input.actual;
    if(!array_selection_length(selection,actual,expected[selection.axis]) || output.actual!=expected)return Status::incompatible_contract;
    return copy_values(input,output,AxisRead{selection,array_selected_count(selection,actual),constant_bits});
}

Status center_float32_rows(const NumericView& input,MutableNumericView& output,RowCenter mode,float manual_offset) noexcept {
    if(!matching_float32_matrices(input,output))return Status::incompatible_contract;
    if(mode!=RowCenter::Mean && mode!=RowCenter::Midrange && mode!=RowCenter::ManualOffset)return Status::invalid_argument;
    if(mode==RowCenter::ManualOffset && !std::isfinite(manual_offset))return Status::invalid_argument;
    for(std::size_t row=0;row<input.actual[0];++row){
        const auto centered=center_row(input,output,row,mode,manual_offset);
        if(centered!=Status::ok)return centered;
    }
    return Status::ok;
}

Status window_float32_rows(const NumericView& input,MutableNumericView& output,std::span<const float> coefficients) noexcept {
    if(!matching_float32_matrices(input,output) || coefficients.size()!=input.actual[1])return Status::incompatible_contract;
    if(!std::all_of(coefficients.begin(),coefficients.end(),[](float value){return std::isfinite(value);}))return Status::invalid_argument;
    for(std::size_t row=0;row<input.actual[0];++row){
        const auto windowed=transform_row(input,output,row,[coefficients](float value,std::size_t column){return value*coefficients[column];});
        if(windowed!=Status::ok)return windowed;
    }
    return Status::ok;
}

}
