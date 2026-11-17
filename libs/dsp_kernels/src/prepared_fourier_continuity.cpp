// SPDX-License-Identifier: MIT
#include <dsp_kernels/tempogram.h>
#include <dsp_kernels/recursive_filter.h>
#include <dsp_kernels/spectral_descriptors.h>
#include <algorithm>
namespace dsp_kernels {
namespace {
template<class T> void copy(const std::vector<T>& from,std::vector<T>& to) noexcept {std::copy(from.begin(),from.end(),to.begin());}
bool window_geometry(const TemporalWindowConfig& a,const TemporalWindowConfig& b) noexcept {
    return a.length==b.length && a.hop==b.hop && a.center==b.center && a.tail==b.tail &&
        a.odd_center_ceil==b.odd_center_ceil && a.empty_centered_frame==b.empty_centered_frame && a.precision==b.precision;
}
}
bool PreparedTemporalWindow::state_compatible(const PreparedTemporalWindow& other) const noexcept {
    return !window_.empty() && window_geometry(config_,other.config_) && window_.size()==other.window_.size() && reference_window_.size()==other.reference_window_.size();
}
bool PreparedTemporalWindow::copy_state_from(const PreparedTemporalWindow& other) noexcept {
    if(!state_compatible(other))return false;
    config_=other.config_;explicit_window_=other.explicit_window_;
    copy(other.window_,window_);copy(other.reference_window_,reference_window_);return true;
}
bool PreparedFourierTempogram::state_compatible(const PreparedFourierTempogram& other) const noexcept {
    return !input_.empty() && zero_phase_==other.zero_phase_ && real_fft_==other.real_fft_ && backend_.state_compatible(other.backend_) && window_.state_compatible(other.window_) &&
        input_.size()==other.input_.size() && output_.size()==other.output_.size() && windowed_.size()==other.windowed_.size() &&
        reference_input_.size()==other.reference_input_.size() && reference_output_.size()==other.reference_output_.size() && reference_windowed_.size()==other.reference_windowed_.size();
}
bool PreparedFourierTempogram::copy_state_from(const PreparedFourierTempogram& other) noexcept {
    if(!state_compatible(other))return false;
    window_.copy_state_from(other.window_);
    copy(other.input_,input_);copy(other.output_,output_);copy(other.windowed_,windowed_);
    copy(other.reference_input_,reference_input_);copy(other.reference_output_,reference_output_);copy(other.reference_windowed_,reference_windowed_);
    // FFT plans and all transform scratch are stateless between calls. Retain
    // independently prepared destination plans rather than cloning/assigning.
    ready_=other.ready_;return true;
}
bool PreparedRecursiveFilter::state_compatible(const PreparedRecursiveFilter& other) const noexcept {
    return active_size_ && active_size_==other.active_size_ && options_.form==other.options_.form &&
        numerator_.size()==other.numerator_.size() && denominator_.size()==other.denominator_.size() && state_.size()==other.state_.size() && pending_.size()==other.pending_.size();
}
bool PreparedRecursiveFilter::copy_state_from(const PreparedRecursiveFilter& other) noexcept {
    if(!state_compatible(other))return false;
    numerator_size_=other.numerator_size_;denominator_size_=other.denominator_size_;cleanup_=other.cleanup_;options_=other.options_;
    copy(other.numerator_,numerator_);copy(other.denominator_,denominator_);copy(other.state_,state_);copy(other.pending_,pending_);return true;
}
bool PreparedSpectralDescriptor::state_compatible(const PreparedSpectralDescriptor& other) const noexcept {
    return !magnitude_.empty() && config_==other.config_ && magnitude_.size()==other.magnitude_.size();
}
}
