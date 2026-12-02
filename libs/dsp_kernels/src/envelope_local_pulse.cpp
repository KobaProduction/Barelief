// SPDX-License-Identifier: ISC
// librosa beat.py plp, pinned 3e4ff7bf5898ac5b326e7dee56463b4b325b91cb.
// Copyright (c) 2013--2026 librosa development team.
// Full notice: packaging/licenses/librosa.txt.
#include <dsp_kernels/prepared_storage.h>
#include <dsp_kernels/envelope_local_pulse.h>
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <utility>
namespace dsp_kernels {
namespace {
TempogramSequenceConfig fourier_config(const EnvelopeLocalPulseConfig& config) noexcept {
    TempogramSequenceConfig tempogram;
    tempogram.method=TempogramMethod::Fourier;
    tempogram.frame_rate=config.sample_rate/float(config.hop_samples);
    tempogram.autocorrelation.window=config.pulse.window;
    return tempogram;
}
std::size_t left_padding(const TemporalWindowConfig& window) noexcept {
    return window.center?window.length/2+std::size_t(window.odd_center_ceil && window.length%2):0;
}
std::size_t first_complete_frame(const TemporalWindowConfig& window) noexcept {
    const auto left=left_padding(window);
    return left/window.hop+std::size_t(left%window.hop!=0);
}
std::size_t stable_frame_count(std::size_t samples,const TemporalWindowConfig& window) noexcept {
    const auto first_end=window.length-left_padding(window);
    return samples<first_end?0:1+(samples-first_end)/window.hop;
}
std::size_t cache_slots(std::size_t maximum,const EnvelopeLocalPulseConfig& config) noexcept {
    constexpr std::size_t cache_floats=512*1024/sizeof(float);
    if(!config.reuse_complete_windows || maximum>=cache_floats)return 0;
    const auto& window=config.pulse.window;
    return std::min(stable_frame_count(maximum,window),(cache_floats-maximum)/window.length);
}
template<class Visit>
void for_equal_runs(std::span<const float> previous,std::span<const float> current,const Visit& visit) noexcept {
    std::size_t first=0;
    for(std::size_t i=0;i<current.size();++i){
        if(std::bit_cast<std::uint32_t>(previous[i])==std::bit_cast<std::uint32_t>(current[i]))continue;
        if(first<i)visit(first,i);
        first=i+1;
    }
    if(first<current.size())visit(first,current.size());
}
std::size_t first_frame_in_run(std::size_t first,const TemporalWindowConfig& window) noexcept {
    if(!first)return 0;
    const auto offset=first+left_padding(window);
    return offset/window.hop+std::size_t(offset%window.hop!=0);
}
}
bool PreparedEnvelopeLocalPulse::prepare_processors(std::size_t maximum,EnvelopeLocalPulseConfig config,
                                                   std::span<const float> coefficients) {
    const auto tempogram=fourier_config(config);
    if(!fourier_.prepare(tempogram,coefficients))return false;
    config.pulse.frame_rate=tempogram.frame_rate;
    config.pulse.window=fourier_.config().autocorrelation.window;
    return pulse_.prepare(maximum,config.pulse,coefficients);
}
bool PreparedEnvelopeLocalPulse::prepare(std::size_t maximum,EnvelopeLocalPulseConfig c,std::span<const float> coefficients) {
    std::size_t required=0;if(!storage_bytes(maximum,c,coefficients,required))return false;
    if(!maximum || !c.hop_samples)return false;
    PreparedEnvelopeLocalPulse next;
    if(!next.prepare_processors(maximum,c,coefficients))return false;
    next.maximum_frames_=maximum;next.batch_pulse_.resize(maximum);
    next.prepare_reuse(maximum,cache_slots(maximum,c));
    if(next.workspace_bytes()>required)return false;
    *this=std::move(next);return true;
}
bool PreparedEnvelopeLocalPulse::read(const void* context,std::size_t frame,std::span<float> output) noexcept {
    const auto& rows=*static_cast<const Rows*>(context);
    return rows.processor->process_frame(rows.envelope,frame,output);
}
bool PreparedEnvelopeLocalPulse::process(std::span<const float> envelope,std::span<float> output,std::span<const float> prior,FloatMatrixSource prior_rows) noexcept {
    last_reused_frames_=0;
    if(!maximum_frames_ || envelope.size()>maximum_frames_ || output.size()!=envelope.size())return false;
    Rows rows{&fourier_,envelope};
    const auto frames=fourier_.frames(envelope.size());
    if(!cached_frames_.empty() && prior.empty() && !prior_rows.read)return process_reusing(rows,output,frames);
    previous_cached_frames_=0;
    // A caller-owned prior reader may change the floating environment between
    // rows. Cache weights only when all row reads are ours.
    return pulse_.process_frames({&rows,read},frames,output,prior,prior_rows,{},!prior_rows.read);
}
void PreparedEnvelopeLocalPulse::prepare_reuse(std::size_t maximum,std::size_t slots) {
    if(!slots)return;
    previous_envelope_.resize(maximum);
    cached_frames_.resize(slots*fourier_.config().autocorrelation.window.length);
}
PreparedEnvelopeLocalPulse::FrameRange PreparedEnvelopeLocalPulse::matched_frames(std::span<const float> previous,
    std::span<const float> current,const TemporalWindowConfig& window,FrameRange allowed) noexcept {
    FrameRange best;
    for_equal_runs(previous,current,[&](std::size_t first,std::size_t end){
        const FrameRange run{std::max(allowed.first,first_frame_in_run(first,window)),
                             std::min(allowed.end,stable_frame_count(end,window))};
        if(run.size()>best.size())best=run;
    });
    return best;
}
PreparedEnvelopeLocalPulse::FrameRange PreparedEnvelopeLocalPulse::reusable_at(std::span<const float> envelope,
    const TemporalWindowConfig& window,FrameRange current,std::size_t shift) const noexcept {
    const auto sample=shift*window.hop;
    const auto prefix=std::min(envelope.size(),previous_samples_-sample);
    const auto old_first=previous_first_frame_>shift?previous_first_frame_-shift:0;
    // A shifted origin changes the left zero padding even for equal samples.
    const FrameRange allowed{std::max({current.first,old_first,shift?first_complete_frame(window):0}),
        std::min(current.end,previous_first_frame_+previous_cached_frames_-shift)};
    if(!allowed.size() || stable_frame_count(prefix,window)<=allowed.first)return {};
    return matched_frames(std::span(previous_envelope_).subspan(sample,prefix),envelope.first(prefix),window,allowed);
}
PreparedEnvelopeLocalPulse::FrameMatch PreparedEnvelopeLocalPulse::best_match(std::span<const float> envelope,
    const TemporalWindowConfig& window,FrameRange current) const noexcept {
    FrameMatch best;
    const auto candidates=std::min(previous_first_frame_+previous_cached_frames_,std::size_t{33});
    for(std::size_t shift=0;shift<candidates;++shift){
        const auto match=reusable_at(envelope,window,current,shift);
        if(match.size()>best.frames.size())best={match,shift};
        if(best.frames.size()==current.size())break;
    }
    return best;
}
PreparedEnvelopeLocalPulse::FrameRange PreparedEnvelopeLocalPulse::reuse_frames(std::span<const float> envelope,
    const TemporalWindowConfig& window,FrameRange current) noexcept {
    if(!previous_cached_frames_ || !current.size())return {};
    const auto [frames,shift]=best_match(envelope,window,current);
    if(!frames.size())return {};
    const auto old_slot=frames.first+shift-previous_first_frame_;
    const auto new_slot=frames.first-current.first;
    std::memmove(cached_frames_.data()+new_slot*window.length,cached_frames_.data()+old_slot*window.length,
                 frames.size()*window.length*sizeof(float));
    return {new_slot,frames.end-current.first};
}
bool PreparedEnvelopeLocalPulse::process_reusing(const Rows& rows,std::span<float> output,std::size_t frames) noexcept {
    const auto& window=fourier_.config().autocorrelation.window;
    const auto end=std::min(frames,stable_frame_count(rows.envelope.size(),window));
    const auto count=std::min(end,cached_frames_.size()/window.length);
    // Keep the latest stable rows so a full history still retains the overlap
    // of complete windows when the input starts to roll.
    const auto first=end-count;
    const auto reused=reuse_frames(rows.envelope,window,{first,end});
    previous_cached_frames_=0;
    // Copy before publication because an SDK caller may reuse the input as output.
    if(count)std::copy(rows.envelope.begin(),rows.envelope.end(),previous_envelope_.begin());
    auto cache=std::span(cached_frames_).first(count*window.length);
    if(!pulse_.process_frames({&rows,read},frames,output,{},{},{cache,first,reused.first,reused.end},true))return false;
    previous_samples_=rows.envelope.size();
    previous_first_frame_=first;
    previous_cached_frames_=count;
    last_reused_frames_=reused.size();
    return true;
}
bool PreparedEnvelopeLocalPulse::process_channels(std::span<const std::span<const float>> channels,
    FloatMatrixBatchDestination output,std::span<const float> prior) noexcept {
    if(!output.write)return false;
    for(std::size_t channel=0;channel<channels.size();++channel)
        if(!process_channel(channels[channel],channel,output,prior,{}))return false;
    return true;
}
bool PreparedEnvelopeLocalPulse::process_channel(std::span<const float> envelope,std::size_t channel,
    FloatMatrixBatchDestination output,std::span<const float> prior,FloatMatrixSource prior_rows) noexcept {
    const auto size=envelope.size();
    if(size>batch_pulse_.size() || !process(envelope,std::span(batch_pulse_).first(size),prior,prior_rows))return false;
    for(std::size_t frame=0;frame<size;++frame)
        if(!output.write(output.context,channel,frame,std::span(batch_pulse_).subspan(frame,1)))return false;
    return true;
}
bool PreparedEnvelopeLocalPulse::process_channels(std::span<const LocalPulseChannelInput> channels,FloatMatrixBatchDestination output) noexcept {
    if(!output.write)return false;
    for(std::size_t channel=0;channel<channels.size();++channel){
        const auto& input=channels[channel];
        if(!process_channel(input.envelope,channel,output,input.log_prior,input.log_prior_rows))return false;
    }
    return true;
}
}


namespace dsp_kernels {
bool PreparedEnvelopeLocalPulse::storage_bytes(std::size_t maximum,EnvelopeLocalPulseConfig c,std::span<const float> coeff,std::size_t& out) noexcept {
    if(!maximum || !c.hop_samples)return false;
    auto tg=fourier_config(c);
    tg.autocorrelation.window.empty_centered_frame=true;
    c.pulse.frame_rate=tg.frame_rate;c.pulse.window=tg.autocorrelation.window;
    std::size_t bytes=0,nested=0;
    if(!PreparedTempogramSequence::storage_bytes(tg,coeff,bytes) || !PreparedLocalPulse::storage_bytes(maximum,c.pulse,coeff,nested) ||
       !prepared_storage::add_bytes(bytes,nested) || !prepared_storage::add_array(bytes,maximum,sizeof(float)))return false;
    const auto slots=cache_slots(maximum,c);
    if(slots && !prepared_storage::add_array(bytes,maximum+slots*c.pulse.window.length,sizeof(float)))return false;
    out=bytes;return true;
}
}
