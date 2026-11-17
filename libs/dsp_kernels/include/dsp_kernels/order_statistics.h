#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
namespace dsp_kernels {
enum class EvenMedian {Mean,Lower,HalfSum,Upper};
// Index of the lower central value in caller-maintained sorted storage.
// Count zero maps to the first slot; the caller owns its empty-state policy.
constexpr std::size_t lower_median_index(std::size_t count) noexcept {return count?(count-1)/2:0;}
namespace detail {
template<typename T> T even_median_value(T lower,T upper,EvenMedian policy) noexcept {
    if(policy==EvenMedian::Lower)return lower;
    if(policy==EvenMedian::Upper)return upper;
    return policy==EvenMedian::HalfSum?T(.5)*lower+T(.5)*upper:(lower+upper)/T(2);
}
template<typename T> T median_in_place(std::span<T> values,EvenMedian policy,bool allow_nonfinite) noexcept {
    if(unsigned(policy)>unsigned(EvenMedian::Upper) || values.empty() ||
       !std::all_of(values.begin(),values.end(),[allow_nonfinite](T x){return allow_nonfinite?!std::isnan(x):std::isfinite(x);}))
        return std::numeric_limits<T>::quiet_NaN();
    const auto middle=values.begin()+std::ptrdiff_t(values.size()/2);
    std::nth_element(values.begin(),middle,values.end());
    if(values.size()&1 || policy==EvenMedian::Upper)return *middle;
    return even_median_value(*std::max_element(values.begin(),middle),*middle,policy);
}
}
inline float even_median(float lower,float upper,EvenMedian policy) noexcept {
    return detail::even_median_value(lower,upper,policy);
}
// Rearranges caller-owned scratch without allocation. Source reductions may
// accept infinities, while NaN always propagates before the partition.
inline float median_in_place(std::span<float> values,EvenMedian policy=EvenMedian::Mean,bool allow_nonfinite=false) noexcept {
    return detail::median_in_place(values,policy,allow_nonfinite);
}
inline double median_in_place(std::span<double> values,EvenMedian policy=EvenMedian::Mean,bool allow_nonfinite=false) noexcept {
    return detail::median_in_place(values,policy,allow_nonfinite);
}
}
