// SPDX-License-Identifier: AGPL-3.0-or-later
#include <rhythm_reference_ports/pulse_correlation.h>
#include <dsp_kernels/prepared_storage.h>
#include <bit>
#include <cmath>
#include <limits>
#include <cstdint>
namespace rhythm_reference_ports {
using namespace dsp_kernels;
bool PreparedPulseTrainScoring::storage_bytes(std::size_t lag,std::size_t candidates,std::size_t& out) noexcept {
    if(!lag || lag>SIZE_MAX/12 || !candidates)return false;
    std::size_t bytes=0;
    if(!prepared_storage::add_array(bytes,lag,sizeof(float)) || !prepared_storage::add_array(bytes,candidates,3*sizeof(float)))return false;
    out=bytes;return true;
}
std::size_t PreparedPulseTrainScoring::workspace_bytes() const noexcept {
    return (phases_.capacity()+magnitudes_.capacity()+variances_.capacity()+scores_.capacity())*sizeof(float);
}
bool PreparedPulseCorrelation::storage_bytes(std::size_t frames,float rate,float minimum,float maximum,std::size_t& out,const dsp_kernels::FourierBackendFactory* factory) noexcept {
    if(frames<2 || frames>SIZE_MAX/4 || !std::isfinite(rate) || rate<=0 || !std::isfinite(minimum) || !std::isfinite(maximum) || minimum<=0 || minimum>=maximum)return false;
    const auto length=std::bit_ceil(2*frames);
    SpectralAutocorrelationConfig acf{length,float(length),.5f,float(length)};
    InterpolatedPeakConfig peaks;peaks.range=float(frames-1);peaks.minimum=std::trunc(rate*60.f/maximum);
    peaks.maximum=std::trunc(rate*60.f/minimum);peaks.maximum_peaks=10;peaks.ordering=PeakOrdering::Amplitude;
    std::size_t bytes=0,nested=0;
    if(!PreparedSpectralAutocorrelation::storage_bytes(frames,acf,bytes,factory) || !PreparedInterpolatedPeaks::storage_bytes(frames,peaks,nested) || !prepared_storage::add_bytes(bytes,nested) ||
       !PreparedPulseTrainScoring::storage_bytes(frames,10,nested) || !prepared_storage::add_bytes(bytes,nested) ||
       !prepared_storage::add_array(bytes,frames,2*sizeof(float)) || !prepared_storage::add_array(bytes,10,sizeof(float)))return false;
    out=bytes;return true;
}
std::size_t PreparedPulseCorrelation::workspace_bytes() const noexcept {
    return correlation_.workspace_bytes()+peaks_.workspace_bytes()+scoring_.workspace_bytes()+
        (correlation_values_.capacity()+enhanced_.capacity()+candidate_lags_.capacity())*sizeof(float);
}
}
