// SPDX-License-Identifier: GPL-3.0-or-later
// Aubio peakpicker.c/filter.c at ad5cf975aed08cc4562dd008cf9f83b12b82ffb8.
// Copyright (C) 2003-2009 Paul Brossier. C++ composition (C) 2026 Koba Production.
#include <rhythm_reference_ports/aubio_peak_picker.h>
#include <dsp_kernels/prepared_storage.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace rhythm_reference_ports {
namespace {
dsp_kernels::RecursiveFilterOptions ordinary_filter_options() noexcept {
    dsp_kernels::RecursiveFilterOptions options;
    options.form=dsp_kernels::RecursiveFilterForm::DirectI;
    // Float32 ceiling of the source's Double 2.e-42 cutoff.
    options.input_zero_threshold=std::nextafter(2e-42f,std::numeric_limits<float>::infinity());
    return options;
}
}
bool PreparedAubioPeakPicker::storage_bytes(AdaptivePeakConfig config,std::size_t& output) noexcept {
    using namespace dsp_kernels::prepared_storage;
    std::size_t bytes=0,history=0,filter=0;
    if(!PreparedAdaptivePeakPicker::storage_bytes(config,bytes))return false;
    const auto count=config.pre+config.post+1;
    if(!ScalarHistory::storage_bytes(count,history) || !add_bytes(bytes,history) ||
       !add_array(bytes,count,sizeof(float)) ||
       !dsp_kernels::PreparedRecursiveFilter::storage_bytes(3,3,ordinary_filter_options(),filter) ||
       !add_bytes(bytes,filter))return false;
    output=bytes;return true;
}
bool PreparedAubioPeakPicker::storage_bytes_source(std::size_t& output) noexcept {
    std::size_t bytes=0,filter=0;
    if(!storage_bytes({},bytes) || !dsp_kernels::PreparedRecursiveFilter64::storage_bytes(3,3,filter) ||
       !dsp_kernels::prepared_storage::add_bytes(bytes,filter))return false;
    output=bytes;return true;
}
std::size_t PreparedAubioPeakPicker::workspace_bytes() const noexcept {
    return history_.workspace_bytes()+smoothed_.capacity()*sizeof(float)+peak_.workspace_bytes()+
        filter_.storage_bytes()+native_filter_.workspace_bytes();
}
bool PreparedAubioPeakPicker::configure(AdaptivePeakConfig config) {
    const auto count=config.pre+config.post+1;
    if(!peak_.prepare(config) || !history_.prepare(count))return false;
    smoothed_.resize(count);
    return filter_.prepare(adaptive_peak_numerator,adaptive_peak_denominator,
        dsp_kernels::SubnormalStatePolicy::Preserve,ordinary_filter_options());
}
bool PreparedAubioPeakPicker::prepare(AdaptivePeakConfig config) {
    std::size_t bytes=0;
    PreparedAubioPeakPicker next;
    if(!storage_bytes(config,bytes) || !next.configure(config) || next.workspace_bytes()>bytes)return false;
    *this=std::move(next);return true;
}
bool PreparedAubioPeakPicker::prepare_source() {
    const std::array<double,3> numerator{.15998789,.31997577,.15998789},denominator{1.,.23484048,0.};
    std::size_t bytes=0;
    PreparedAubioPeakPicker next;
    if(!storage_bytes_source(bytes) || !next.configure({}) ||
       !next.native_filter_.prepare(numerator,denominator,2.e-42) || next.workspace_bytes()>bytes)return false;
    *this=std::move(next);return true;
}
void PreparedAubioPeakPicker::reset() noexcept {
    history_.clear();
    peak_.reset();
    filter_.reset();
    native_filter_.reset();
}
bool PreparedAubioPeakPicker::filter(bool source) noexcept {
    if(source){
        native_filter_.reset();
        const bool ok=native_filter_.process_ieee(smoothed_,smoothed_);
        native_filter_.reset();return ok;
    }
    filter_.reset();
    const bool ok=filter_.process(smoothed_,smoothed_);
    filter_.reset();return ok;
}
bool PreparedAubioPeakPicker::smooth(float novelty,bool source) noexcept {
    history_.push(novelty);
    const auto window=history_.values();
    std::copy(window.begin(),window.end(),smoothed_.begin());
    if(!filter(source))return false;
    std::reverse(smoothed_.begin(),smoothed_.end());
    if(!filter(source))return false;
    std::reverse(smoothed_.begin(),smoothed_.end());
    return true;
}
bool PreparedAubioPeakPicker::process(float novelty,AdaptivePeakObservation& output) noexcept {
    if(smoothed_.empty() || !std::isfinite(novelty) || !std::isfinite(peak_.threshold()))return false;
    return smooth(novelty,false) && peak_.process(smoothed_,output);
}
bool PreparedAubioPeakPicker::process_source(float novelty,AdaptivePeakObservation& output) noexcept {
    return source_ready() && smooth(novelty,true) && peak_.process_source(smoothed_,output);
}
bool PreparedAubioPeakPicker::state_compatible(const PreparedAubioPeakPicker& other) const noexcept {
    return history_.state_compatible(other.history_) && peak_.state_compatible(other.peak_) &&
        filter_.state_compatible(other.filter_) && source_ready()==other.source_ready() &&
        (!source_ready() || native_filter_.state_compatible(other.native_filter_));
}
bool PreparedAubioPeakPicker::copy_state_from(const PreparedAubioPeakPicker& other) noexcept {
    if(!state_compatible(other))return false;
    history_.copy_state_from(other.history_);
    peak_.copy_state_from(other.peak_);
    // Both filters reset before every pass and smoothing overwrites its scratch.
    return true;
}
}
