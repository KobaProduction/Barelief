#include <dsp_kernels/array_math.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace dsp_kernels {
namespace {
using signal_contracts::Status;

bool valid_position(const ArrayMathOptions& options,std::size_t size,std::size_t column) noexcept {
    return options.lane_stride && options.lane_count && column<options.lane_stride &&
        options.lane_count<=size/options.lane_stride;
}

template<class T>
bool finite_column(const ArrayMathOptions& options,std::span<const T> column) noexcept {
    for(std::size_t lane=0;lane<options.lane_count;++lane)
        if(!std::isfinite(column[lane*options.lane_stride]))return false;
    return true;
}

template<class T>
double scaled_product(const ArrayMathOptions& options,std::span<const T> column) noexcept {
    double mantissa=1;
    long long exponent=0;
    for(std::size_t lane=0;lane<options.lane_count;++lane){
        int shift=0,normalization=0;
        const double factor=std::frexp(double(column[lane*options.lane_stride]),&shift);
        mantissa=std::frexp(mantissa*factor,&normalization);
        exponent+=shift+normalization;
    }
    const auto scale=std::clamp(exponent,static_cast<long long>(std::numeric_limits<int>::min()),
        static_cast<long long>(std::numeric_limits<int>::max()));
    return std::ldexp(mantissa,static_cast<int>(scale));
}

template<class T>
double product(const ArrayMathOptions& options,std::span<const T> column) noexcept {
    double result=1;
    for(std::size_t lane=0;lane<options.lane_count;++lane)result*=column[lane*options.lane_stride];
    if(std::isfinite(result) && result!=0)return result;
    return scaled_product(options,column);
}

template<class T>
double sum(const ArrayMathOptions& options,std::span<const T> column) noexcept {
    double result=0;
    for(std::size_t lane=0;lane<options.lane_count;++lane)result+=column[lane*options.lane_stride];
    if(!options.floor)return result;
    const auto reference=column[options.floor_reference_lane*options.lane_stride];
    return reference<=*options.floor?*options.floor:std::max(result,*options.floor);
}

template<class T>
Status binary_result(const ArrayMathOptions& options,std::span<const T> column,double& value) noexcept {
    if(options.lane_count!=2 || options.left_lane>=2)return Status::invalid_argument;
    const auto left=column[options.left_lane*options.lane_stride];
    const auto right=column[(1-options.left_lane)*options.lane_stride];
    if(options.operation==ArrayMath::Subtract){value=left-right;return Status::ok;}
    if(right==0)return Status::invalid_argument;
    value=left/right;
    return Status::ok;
}

template<class T>
Status calculate(const ArrayMathOptions& options,std::span<const T> column,double& value) noexcept {
    switch(options.operation){
    case ArrayMath::Multiply:value=product(options,column);return Status::ok;
    case ArrayMath::Add:value=sum(options,column);return Status::ok;
    case ArrayMath::Divide:case ArrayMath::Subtract:return binary_result(options,column,value);
    }
    return Status::invalid_argument;
}

template<class T>
Status evaluate(const ArrayMathOptions& options,std::span<const T> values,std::size_t column,double& result) noexcept {
    if(!valid_position(options,values.size(),column))return Status::invalid_argument;
    if(options.floor && (options.operation!=ArrayMath::Add || !std::isfinite(*options.floor) ||
        options.floor_reference_lane>=options.lane_count))return Status::invalid_argument;
    const auto operands=values.subspan(column);
    if(!finite_column(options,operands))return Status::invalid_argument;
    double value=0;
    const auto status=calculate(options,operands,value);
    if(status!=Status::ok)return status;
    if(!std::isfinite(value))return Status::overflow;
    result=value;
    return Status::ok;
}
}

Status array_math_at(const ArrayMathOptions& options,std::span<const float> values,std::size_t column,double& result) noexcept {
    return evaluate(options,values,column,result);
}

Status array_math_at(const ArrayMathOptions& options,std::span<const double> values,std::size_t column,double& result) noexcept {
    return evaluate(options,values,column,result);
}

}
