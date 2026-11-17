/* -*- c-basic-offset: 4 indent-tabs-mode: nil -*-  vi:set ts=8 sts=4 sw=4: */

#include "FlattenDynamics.h"

#include <dsp_kernels/prepared_storage.h>
#include <algorithm>
#include <climits>
#include <cmath>
#include <stdexcept>

namespace mir_silvet_ports {

const float historySeconds = 4.f;
const float catchUpSeconds = 0.2f;
const float targetMaxRMS = 0.05f;
const float rmsMaxDecay = 0.999f; // per sample
const float maxGain = 10.f;

namespace {
bool history_samples(int sample_rate,std::size_t& samples) noexcept {
    const double rounded=std::round(float(sample_rate)*historySeconds);
    if(!(rounded>=INT_MIN && rounded<=INT_MAX))return false;
    const auto count=std::size_t(std::max(1,int(rounded)));
    if(count>std::vector<float>().max_size())return false;
    samples=count;
    return true;
}

std::size_t prepared_history_samples(int sample_rate) {
    std::size_t samples=0,bytes=0;
    if(!history_samples(sample_rate,samples) ||
       !dsp_kernels::prepared_storage::add_array(bytes,samples,sizeof(float)))
        throw std::invalid_argument("Silvet compressor history is outside the source integer or allocation domain");
    return samples;
}
}

FlattenDynamics::FlattenDynamics(int sample_rate):
    m_sampleRate(sample_rate),m_history(prepared_history_samples(sample_rate)) {}

bool FlattenDynamics::required_bytes(int sample_rate,std::size_t& output) noexcept {
    std::size_t samples=0,bytes=sizeof(FlattenDynamics);
    if(!history_samples(sample_rate,samples) ||
       !dsp_kernels::prepared_storage::add_array(bytes,samples,sizeof(float)))return false;
    output=bytes;
    return true;
}

std::size_t FlattenDynamics::owned_bytes() const noexcept {
    return sizeof(FlattenDynamics)+m_history.capacity()*sizeof(float);
}

void FlattenDynamics::reset() noexcept {
    std::fill(m_history.begin(),m_history.end(),0.f);
    m_histwrite=m_histread=0;
    m_sumOfSquares=0.;
    m_rms=m_maxRms=0.f;
    m_gain=1.f;
}

bool FlattenDynamics::copy_state_from(const FlattenDynamics& source) noexcept {
    if(m_sampleRate!=source.m_sampleRate || m_history.size()!=source.m_history.size())return false;
    if(this==&source)return true;
    std::copy(source.m_history.begin(),source.m_history.end(),m_history.begin());
    m_histwrite=source.m_histwrite;
    m_histread=source.m_histread;
    m_sumOfSquares=source.m_sumOfSquares;
    m_rms=source.m_rms;
    m_maxRms=source.m_maxRms;
    m_gain=source.m_gain;
    return true;
}

bool FlattenDynamics::process(std::span<const float> input,std::span<float> output,float& gain) noexcept {
    using namespace dsp_kernels::prepared_storage;
    const std::span<const float> scalar(&gain,1);
    if(input.size()!=output.size() || input.size()>INT_MAX || !compatible_write_spans(input,output) ||
       !disjoint_spans(input,scalar) || !disjoint_spans(std::span<const float>(output),scalar))return false;
    if(input.empty())return true;
    gain=m_gain;
    for(std::size_t i=0;i<input.size();++i)output[i]=processSingle(input[i]);
    return true;
}

float
FlattenDynamics::processSingle(float f) noexcept
{
    updateRMS(f);

    if (m_rms == 0.f) {
        return f;
    }

    if (m_rms >= m_maxRms) {
        m_maxRms = m_rms;
    } else {
        m_maxRms = m_rms + (m_maxRms - m_rms) * rmsMaxDecay;
    }

    float targetGain = targetMaxRMS / m_maxRms;

    if (targetGain > maxGain) {
        targetGain = maxGain;
    }

    float catchUpSamples = catchUpSeconds * m_sampleRate;
    // asymptotic, could improve?
    m_gain = m_gain + (targetGain - m_gain) / catchUpSamples;

    if (fabsf(f) * m_gain > 1.f) {
        m_gain = 1.f / fabsf(f);
    }

    return f * m_gain;
}

void
FlattenDynamics::updateRMS(float f) noexcept
{
    // We update the RMS values by maintaining a sum-of-last-n-squares
    // total (which the RMS is the square root of 1/n of) and
    // recording the last n samples of history in a circular
    // buffer. When a sample drops off the start of the history, we
    // remove the square of it from the sum-of-squares total; then we
    // add the square of the new sample.

    const auto length=m_history.size();
    const auto nextWrite=(m_histwrite+1)%length;

    float lose = 0.f;

    if (nextWrite == m_histread) {
        // full
        lose = m_history[m_histread];
        m_histread = (m_histread + 1) % length;
    }

    m_history[m_histwrite] = f;
    m_histwrite = nextWrite;

    const auto fill=m_histwrite>=m_histread?m_histwrite-m_histread:length-(m_histread-m_histwrite);

    m_sumOfSquares -= lose * lose;
    m_sumOfSquares += f * f;

    m_rms = sqrt(m_sumOfSquares / static_cast<double>(fill));
}




} // namespace mir_silvet_ports
