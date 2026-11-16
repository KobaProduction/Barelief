// SPDX-License-Identifier: AGPL-3.0-or-later
// Port of Essentia PercivalBpmEstimator's onset strength recipe.
// MTG/essentia@b9fa6cb674ca43dfb94d28d293aeda441c6745db.
// Copyright (C) 2006-2021 Music Technology Group, Universitat Pompeu Fabra.
// Float32 decomposition Copyright (C) 2026 Koba Production. See ../AGPL-COPYING.
#include <rhythm_reference_ports/pulse_onset_filter.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace rhythm_reference_ports {
namespace {
constexpr std::array<float,15> filter_numerator{
    .00933978f,.01521148f,.03163891f,.05607187f,.08390299f,.10948195f,.12742038f,
    .13386527f,.12742038f,.10948195f,.08390299f,.05607187f,.03163891f,.01521148f,.00933978f};
float source_impulse(double position) noexcept {
    if(position<0 || position>14)return 0;
    const auto first=std::size_t(position),last=std::min(first+1,std::size_t{14});
    return std::lerp(filter_numerator[first],filter_numerator[last],float(position-double(first)));
}
double sample_impulse(float rate,std::span<float> out) noexcept {
    double sum=0;const auto half=out.size()/2;
    for(std::size_t i=0;i<out.size();++i){
        out[i]=source_impulse(7.+(double(i)-double(half))*percival_source_frame_rate/rate);sum+=out[i];
    }
    return sum;
}
}
std::size_t pulse_onset_filter_taps(float rate) noexcept {
    if(rate==0)return 15;
    if(!std::isfinite(rate) || rate<=0)return 0;
    const double half=std::round(7.*rate/percival_source_frame_rate);
    return half<=32767?2*std::size_t(half)+1:0;
}
bool pulse_onset_filter_coefficients(float rate,std::span<float> out) noexcept {
    if(out.empty() || out.size()!=pulse_onset_filter_taps(rate))return false;
    if(rate==0 || rate==percival_source_frame_rate){std::copy(filter_numerator.begin(),filter_numerator.end(),out.begin());return true;}
    const auto sum=sample_impulse(rate,out);
    if(!std::isfinite(sum) || sum<=0)return false;
    const auto source_sum=std::accumulate(filter_numerator.begin(),filter_numerator.end(),0.);
    for(auto& value:out)value=float(value*source_sum/sum);
    return true;
}
}
