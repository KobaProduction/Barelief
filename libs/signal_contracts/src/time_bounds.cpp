#include <signal_contracts/time_bounds.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>

namespace signal_contracts {
namespace {
bool supported_number(double value) noexcept {
    const auto magnitude=std::bit_cast<std::uint64_t>(value)&0x7fffffffffffffffULL;
    return magnitude==0 || (magnitude>=0x0010000000000000ULL && magnitude<0x7ff0000000000000ULL);
}
std::optional<TimeBounds> enclosed(double value,bool exact=false) noexcept {
    if(!supported_number(value))return {};
    if(exact)return TimeBounds{value,value};
    const TimeBounds result{std::nextafter(value,-INFINITY),std::nextafter(value,INFINITY)};
    return valid_time_bounds(result)?std::optional{result}:std::nullopt;
}
std::optional<TimeBounds> sum(double a,double b) noexcept {
    const double value=a+b;
    if(value==0 && a!=-b)return {};
    const bool exact_double=a==b && std::abs(a)<=std::numeric_limits<double>::max()/2;
    return enclosed(value,a==0 || b==0 || exact_double || a==-b);
}
std::optional<TimeBounds> product(double a,double b) noexcept {
    const double value=a*b;
    if(value==0 && a!=0 && b!=0)return {};
    return enclosed(value,a==0 || b==0 || std::abs(a)==1 || std::abs(b)==1);
}
std::optional<TimeBounds> quotient(double a,double b) noexcept {
    if(b==0)return {};
    const double value=a/b;
    if(value==0 && a!=0)return {};
    return enclosed(value,a==0 || std::abs(b)==1 || a==b || a==-b);
}
bool operands(TimeBounds a,TimeBounds b) noexcept {
    return time_bounds_supported() && valid_time_bounds(a) && valid_time_bounds(b);
}
template<class Operation>
std::optional<TimeBounds> endpoint_products(TimeBounds a,TimeBounds b,Operation operation) noexcept {
    const std::array values{operation(a.lower,b.lower),operation(a.lower,b.upper),
        operation(a.upper,b.lower),operation(a.upper,b.upper)};
    if(std::any_of(values.begin(),values.end(),[](const auto& value){return !value;}))return {};
    TimeBounds result=*values[0];
    for(const auto& value:values){result.lower=std::min(result.lower,value->lower);result.upper=std::max(result.upper,value->upper);}
    return result;
}
std::optional<TimeBounds> integer_bounds(std::uint64_t value) noexcept {
    const auto bits=std::bit_width(value);
    const auto shift=bits>53?bits-53:0;
    const bool exact=!shift || !(value&((std::uint64_t{1}<<shift)-1));
    return enclosed(double(value),exact);
}
std::uint64_t magnitude(std::int64_t value) noexcept {
    return value<0?std::uint64_t(-(value+1))+1:std::uint64_t(value);
}
BoundedSeconds negate(BoundedSeconds value) noexcept {
    return {-value.value,{-value.bounds.upper,-value.bounds.lower}};
}
std::optional<BoundedSeconds> signed_magnitude(std::uint64_t value,std::uint64_t denominator,bool negative) noexcept {
    auto result=unsigned_ratio_seconds(value,denominator);
    if(result && negative)*result=negate(*result);
    return result;
}
}
bool time_bounds_supported() noexcept {
#if defined(__FAST_MATH__)
    return false;
#else
    return std::numeric_limits<double>::is_iec559 && std::numeric_limits<double>::digits==53;
#endif
}
bool valid_time_bounds(TimeBounds value) noexcept {
    return supported_number(value.lower) && supported_number(value.upper) && value.lower<=value.upper;
}
std::optional<TimeBounds> point_time_bounds(double value) noexcept {
    return time_bounds_supported()?enclosed(value,true):std::nullopt;
}
std::optional<TimeBounds> add_time_bounds(TimeBounds a,TimeBounds b) noexcept {
    if(!operands(a,b))return {};
    const auto lower=sum(a.lower,b.lower),upper=sum(a.upper,b.upper);
    if(!lower || !upper)return {};
    return TimeBounds{lower->lower,upper->upper};
}
std::optional<TimeBounds> subtract_time_bounds(TimeBounds a,TimeBounds b) noexcept {
    return add_time_bounds(a,{-b.upper,-b.lower});
}
std::optional<TimeBounds> multiply_time_bounds(TimeBounds a,TimeBounds b) noexcept {
    if(!operands(a,b))return {};
    return endpoint_products(a,b,product);
}
std::optional<TimeBounds> divide_time_bounds(TimeBounds a,TimeBounds b) noexcept {
    if(!operands(a,b) || (b.lower<=0 && b.upper>=0))return {};
    return endpoint_products(a,b,quotient);
}
std::optional<TimeBounds> widen_time_bounds(TimeBounds value,double error) noexcept {
    if(!supported_number(error) || error<0)return {};
    return add_time_bounds(value,{-error,error});
}
std::optional<BoundedSeconds> unsigned_ratio_seconds(std::uint64_t value,std::uint64_t denominator) noexcept {
    if(!denominator || !time_bounds_supported())return {};
    const auto whole=integer_bounds(value/denominator),remainder=integer_bounds(value%denominator),divisor=integer_bounds(denominator);
    if(!whole || !remainder || !divisor)return {};
    const auto fraction=divide_time_bounds(*remainder,*divisor);
    if(!fraction)return {};
    const auto bounds=add_time_bounds(*whole,*fraction);
    if(!bounds)return {};
    return BoundedSeconds{double(value/denominator)+double(value%denominator)/double(denominator),*bounds};
}
std::optional<BoundedSeconds> signed_ratio_seconds(std::int64_t value,std::uint64_t denominator) noexcept {
    return signed_magnitude(magnitude(value),denominator,value<0);
}
std::optional<BoundedSeconds> nanoseconds_from_origin(std::uint64_t value,std::uint64_t origin) noexcept {
    return signed_magnitude(value>=origin?value-origin:origin-value,1000000000,value<origin);
}
std::optional<BoundedSeconds> sample_time_from_origin(std::int64_t value,std::int64_t origin,std::uint64_t rate) noexcept {
    if((value<0)==(origin<0)){
        const auto a=magnitude(value),b=magnitude(origin);
        const bool negative=value<origin;
        return signed_magnitude(a>=b?a-b:b-a,rate,negative);
    }
    return signed_magnitude(magnitude(value)+magnitude(origin),rate,value<origin);
}
}
