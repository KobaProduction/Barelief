// SPDX-License-Identifier: GPL-3.0-or-later
#include <rhythm_reference_ports/pcm_onset_sequence.h>
#include <algorithm>
namespace rhythm_reference_ports {
namespace {
template<class T> void copy(const std::vector<T>& from,std::vector<T>& to) noexcept {std::copy(from.begin(),from.end(),to.begin());}
}
bool PreparedSpectralWhitening::state_compatible(const PreparedSpectralWhitening& other) const noexcept {return !peaks_.empty() && peaks_.size()==other.peaks_.size();}
bool PreparedSpectralWhitening::copy_state_from(const PreparedSpectralWhitening& other) noexcept {
    if(!state_compatible(other))return false;
    config_=other.config_;decay_=other.decay_;copy(other.peaks_,peaks_);copy(other.next_,next_);copy(other.staging_,staging_);return true;
}
bool PreparedHopSpectrum::state_compatible(const PreparedHopSpectrum& other) const noexcept {
    return config_.window_samples==other.config_.window_samples && config_.hop_samples==other.config_.hop_samples &&
        history_.state_compatible(other.history_) && spectrum_.state_compatible(other.spectrum_) &&
        complex_.size()==other.complex_.size() && coefficients_.size()==other.coefficients_.size();
}
bool PreparedHopSpectrum::copy_state_from(const PreparedHopSpectrum& other) noexcept {
    if(!state_compatible(other))return false;
    config_=other.config_;history_.copy_state_from(other.history_);spectrum_.copy_state_from(other.spectrum_);
    copy(other.complex_,complex_);copy(other.coefficients_,coefficients_);return true;
}
bool PreparedHistogram::state_compatible(const PreparedHistogram& other) const noexcept {return !counts_.empty() && counts_.size()==other.counts_.size();}
bool PreparedHistogram::copy_state_from(const PreparedHistogram& other) noexcept {
    if(!state_compatible(other))return false;
    config_=other.config_;minimum_=other.minimum_;maximum_=other.maximum_;step_=other.step_;scale_=other.scale_;
    copy(other.counts_,counts_);copy(other.centers_,centers_);return true;
}
bool PreparedHistogramOnset::state_compatible(const PreparedHistogramOnset& other) const noexcept {
    return config_.method==other.config_.method && magnitude_.size()==other.magnitude_.size() && histogram_.state_compatible(other.histogram_);
}
bool PreparedHistogramOnset::copy_state_from(const PreparedHistogramOnset& other) noexcept {
    if(!state_compatible(other))return false;
    config_=other.config_;histogram_.copy_state_from(other.histogram_);
    copy(other.magnitude_,magnitude_);copy(other.phase_,phase_);copy(other.previous_magnitude_,previous_magnitude_);
    copy(other.previous_phase_,previous_phase_);copy(other.older_phase_,older_phase_);copy(other.values_,values_);return true;
}
bool PreparedOnsetDescriptor::state_compatible(const PreparedOnsetDescriptor& other) const noexcept {
    if(!prepared_ || !other.prepared_ || recipe_.kind!=other.recipe_.kind)return false;
    return recipe_.kind==OnsetDescriptorKind::Histogram?histogram_.state_compatible(other.histogram_):spectral_.state_compatible(other.spectral_);
}
bool PreparedOnsetDescriptor::copy_state_from(const PreparedOnsetDescriptor& other) noexcept {
    if(!state_compatible(other))return false;
    recipe_=other.recipe_;
    return recipe_.kind==OnsetDescriptorKind::Histogram?histogram_.copy_state_from(other.histogram_):spectral_.copy_state_from(other.spectral_);
}
bool PreparedOnsetMagnitude::state_compatible(const PreparedOnsetMagnitude& other) const noexcept {
    return bins_ && bins_==other.bins_ && whitening_.state_compatible(other.whitening_);
}
bool PreparedOnsetMagnitude::copy_state_from(const PreparedOnsetMagnitude& other) noexcept {
    if(!state_compatible(other))return false;
    config_=other.config_;return whitening_.copy_state_from(other.whitening_);
}
bool PreparedOnsetDecision::state_compatible(const PreparedOnsetDecision& other) const noexcept {return prepared_ && other.prepared_ && config_.hop_samples==other.config_.hop_samples;}
bool PreparedOnsetDecision::copy_state_from(const PreparedOnsetDecision& other) noexcept {
    if(!state_compatible(other))return false;
    *this=other;return true;
}
bool PreparedPcmOnsetSequence::state_compatible(const PreparedPcmOnsetSequence& other) const noexcept {
    return prepared_ && other.prepared_ && config_.sample_rate==other.config_.sample_rate && config_.method==other.config_.method && config_.source_descriptor==other.config_.source_descriptor &&
        spectrum_.state_compatible(other.spectrum_) && descriptor_.state_compatible(other.descriptor_) && magnitude_.state_compatible(other.magnitude_) &&
        peaks_.state_compatible(other.peaks_) && decision_.state_compatible(other.decision_) && values_.size()==other.values_.size() && phase_.size()==other.phase_.size();
}
bool PreparedPcmOnsetSequence::copy_state_from(const PreparedPcmOnsetSequence& other) noexcept {
    if(!state_compatible(other))return false;
    spectrum_.copy_state_from(other.spectrum_);descriptor_.copy_state_from(other.descriptor_);magnitude_.copy_state_from(other.magnitude_);
    peaks_.copy_state_from(other.peaks_);decision_.copy_state_from(other.decision_);
    copy(other.values_,values_);copy(other.phase_,phase_);silence_db_=other.silence_db_;
    descriptor_value_=other.descriptor_value_;thresholded_value_=other.thresholded_value_;return true;
}
}
