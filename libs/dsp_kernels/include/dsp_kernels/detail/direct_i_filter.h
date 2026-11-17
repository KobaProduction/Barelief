// SPDX-License-Identifier: MIT
#pragma once
#include <span>
#include <algorithm>
#include <cmath>
namespace dsp_kernels::detail {
// The same direct-I operation order for Float32 and Double-state references.
// Coefficients are padded/normalized during preparation. History is newest-first.
template<class Scalar> Scalar direct_i_value(std::span<const Scalar> b,std::span<const Scalar> a,
    std::span<const Scalar> state,Scalar input,std::size_t order) noexcept {
    Scalar value=b[0]*input;
    for(std::size_t k=1;k<order;++k){value+=b[k]*state[k-1];value-=a[k]*state[order+k-1];}
    return value;
}
template<class Scalar,class Clean> void direct_i_advance(std::span<const Scalar> state,std::span<Scalar> pending,
    Scalar input,Scalar output,std::size_t order,Clean clean) noexcept {
    pending[0]=clean(input,0);pending[order]=clean(output,0);
    for(std::size_t k=1;k<order;++k){pending[k]=clean(state[k-1],k);pending[order+k]=clean(state[order+k-1],k);}
}
template<class Scalar> bool normalized_coefficients_valid(std::span<const Scalar> b,std::span<const Scalar> a,std::size_t capacity) noexcept {
    if(b.empty() || a.empty() || a[0]==0 || std::max(a.size(),b.size())>capacity)return false;
    const auto finite=[divisor=a[0]](Scalar x){return std::isfinite(x/divisor);};
    return std::all_of(b.begin(),b.end(),finite) && std::all_of(a.begin(),a.end(),finite);
}
template<class Scalar> void normalized_coefficients(std::span<const Scalar> b,std::span<const Scalar> a,
    std::span<Scalar> numerator,std::span<Scalar> denominator) noexcept {
    std::fill(numerator.begin(),numerator.end(),Scalar{});std::fill(denominator.begin(),denominator.end(),Scalar{});
    for(std::size_t i=0;i<b.size();++i)numerator[i]=b[i]/a[0];
    for(std::size_t i=1;i<a.size();++i)denominator[i]=a[i]/a[0];
    denominator[0]=1;
}
}
