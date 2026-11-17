// SPDX-License-Identifier: MIT
#include <dsp_kernels/recursive_filter64.h>
#include <dsp_kernels/detail/direct_i_filter.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>
namespace dsp_kernels {
bool PreparedRecursiveFilter64::storage_bytes(std::size_t b,std::size_t a,std::size_t& bytes) noexcept {
    const auto count=std::max(b,a);
    if(!b || !a || count>std::numeric_limits<std::size_t>::max()/(6*sizeof(double)))return false;
    bytes=count*6*sizeof(double);return true;
}
bool PreparedRecursiveFilter64::configure(std::span<const double> b,std::span<const double> a,double threshold) {
    const auto count=std::max(b.size(),a.size());
    if(!detail::normalized_coefficients_valid<double>(b,a,count))return false;
    numerator_.resize(count);denominator_.resize(count);state_.resize(2*count);pending_.resize(2*count);
    detail::normalized_coefficients<double>(b,a,numerator_,denominator_);input_zero_threshold_=threshold;return true;
}
bool PreparedRecursiveFilter64::prepare(std::span<const double> b,std::span<const double> a,double threshold) {
    std::size_t bytes=0;if(!storage_bytes(b.size(),a.size(),bytes) || !std::isfinite(threshold) || threshold<0 || a[0]==0)return false;
    PreparedRecursiveFilter64 next;
    if(!next.configure(b,a,threshold) || next.workspace_bytes()>bytes)return false;
    *this=std::move(next);return true;
}
std::size_t PreparedRecursiveFilter64::workspace_bytes() const noexcept {
    return (numerator_.capacity()+denominator_.capacity()+state_.capacity()+pending_.capacity())*sizeof(double);
}
bool PreparedRecursiveFilter64::state_compatible(const PreparedRecursiveFilter64& other) const noexcept {return ready() && numerator_.size()==other.numerator_.size();}
bool PreparedRecursiveFilter64::copy_state_from(const PreparedRecursiveFilter64& other) noexcept {
    if(!state_compatible(other))return false;
    std::copy(other.numerator_.begin(),other.numerator_.end(),numerator_.begin());std::copy(other.denominator_.begin(),other.denominator_.end(),denominator_.begin());
    std::copy(other.state_.begin(),other.state_.end(),state_.begin());std::copy(other.pending_.begin(),other.pending_.end(),pending_.begin());
    input_zero_threshold_=other.input_zero_threshold_;return true;
}
void PreparedRecursiveFilter64::reset() noexcept {std::fill(state_.begin(),state_.end(),0);std::fill(pending_.begin(),pending_.end(),0);}
bool PreparedRecursiveFilter64::process_ieee(double input,double& output) noexcept {
    if(!ready())return false;
    if(std::abs(input)<input_zero_threshold_)input=0;
    const auto count=numerator_.size();const auto value=detail::direct_i_value<double>(numerator_,denominator_,state_,input,count);
    detail::direct_i_advance<double>(state_,pending_,input,value,count,[](double x,std::size_t){return x;});
    state_.swap(pending_);output=value;return true;
}
bool PreparedRecursiveFilter64::process_ieee(std::span<const float> input,std::span<float> output) noexcept {
    if(!ready() || input.size()!=output.size())return false;
    const std::less<const float*> less;
    if(!input.empty() && input.data()!=output.data() && less(input.data(),output.data()+output.size()) && less(output.data(),input.data()+input.size()))return false;
    for(std::size_t i=0;i<input.size();++i){double value=0;if(!process_ieee(double(input[i]),value))return false;output[i]=float(value);}
    return true;
}
}
