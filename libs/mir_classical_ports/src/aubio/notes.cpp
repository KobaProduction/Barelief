// SPDX-License-Identifier: GPL-3.0-or-later
// aubio notes.c @ad5cf975, Paul Brossier 2003-2015. Local explicit C++ composition.
#include <mir_classical_ports/aubio/notes.h>
#include <mir_classical_ports/aubio/fourier.h>
#include "native_internal.h"
#include <stdexcept>
namespace mir_classical_ports::aubio {
NotesPipeline::NotesPipeline(std::size_t n,std::size_t hop,unsigned fs):pitch_("default",4*n,hop,fs) {
    auto fft=make_ooura_backend(n);OnsetConfig c;c.spectrum.window_samples=unsigned(n);c.spectrum.hop_samples=unsigned(hop);c.sample_rate=fs;
    if(!onset_.prepare_source(c,fft.get()))throw std::invalid_argument("notes onset configuration rejected");
    pitch_.set_unit("midi");set_silence(-70);set_minimum_interval_ms(30);
}
unsigned NotesPipeline::set_silence(float v) noexcept {auto err=pitch_.set_silence(v);if(!onset_.set_silence_source(v))err=1;silence_=v;return err;}
unsigned NotesPipeline::set_minimum_interval_ms(float v) noexcept {return onset_.set_minimum_interval_milliseconds_source(v)?0:1;}
unsigned NotesPipeline::set_release_drop(float v) noexcept {if(v<=0)return 1;release_drop_=v;return 0;}
void NotesPipeline::append(float v) noexcept {std::move(notes_.begin()+1,notes_.end(),notes_.begin());notes_.back()=FLOOR(v+.5);}
float NotesPipeline::latest_note() noexcept {scratch_=notes_;detail::fvec_t view(6,scratch_.data());return detail::fvec_median(&view);}
void NotesPipeline::at_onset(float level,std::array<float,3>& out) noexcept {
    if(level==1.){ready_=0;out[2]=current_;}else{ready_=1;last_onset_level_=level;}
}
void NotesPipeline::after_onset(float level,std::array<float,3>& out) noexcept {
    if(level<last_onset_level_-release_drop_){out[2]=current_;last_onset_level_=silence_;current_=0;return;}
    if(ready_>0)++ready_;
    if(ready_!=notes_.size())return;
    emit_note(level,out);
}
void NotesPipeline::emit_note(float level,std::array<float,3>& out) noexcept {
    if(current_!=0)out[2]=current_;new_=latest_note();current_=new_;
    if(current_>45){out[0]=current_;out[1]=127+int(floor(level));}
}
bool NotesPipeline::process_hop(std::span<const float> pcm,std::array<float,3>& out) {
    out={};OnsetObservation onset;float pitch=0;
    if(!onset_.process_hop_source(pcm,onset) || !pitch_.process_hop(pcm,pitch))return false;
    append(pitch);detail::fvec_t input(unsigned(pcm.size()),const_cast<float*>(pcm.data()));
    float level=10.*LOG10(detail::aubio_level_lin(&input));if(level<silence_)level=1.;
    if(onset.onset.peak_position!=0)at_onset(level,out);else after_onset(level,out);
    return true;
}
}
