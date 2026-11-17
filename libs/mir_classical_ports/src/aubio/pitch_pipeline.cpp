// SPDX-License-Identifier: GPL-3.0-or-later
#include <mir_classical_ports/aubio/pitch.h>
#include <mir_classical_ports/aubio/fourier.h>
#include <rhythm_reference_ports/hop_spectrum.h>
#include "native_internal.h"
#include <stdexcept>
namespace mir_classical_ports::aubio {
struct PitchPipeline::State {
    PitchMethod method;std::size_t frame,hop;unsigned fs;
    float silence=pitch_default_silence;PitchOutputUnit unit=PitchOutputUnit::Hertz;
    std::unique_ptr<PitchKernel> kernel;
    std::vector<float> pcm,magnitude,phase;
    rhythm_reference_ports::PreparedHopSpectrum spectrum;
    State()=default;
    State(const State& other):method(other.method),frame(other.frame),hop(other.hop),fs(other.fs),silence(other.silence),unit(other.unit),
        kernel(std::make_unique<PitchKernel>(*other.kernel)),pcm(other.pcm),magnitude(other.magnitude),phase(other.phase),spectrum(other.spectrum){}
    void prepare();
    bool candidate(std::span<const float>,float&);
    bool compatible(const State& other) const noexcept {return method==other.method && frame==other.frame && hop==other.hop && fs==other.fs;}
    float frequency(float candidate) const noexcept;
    float convert(float) const noexcept;
};
void PitchPipeline::State::prepare() {
    kernel=std::make_unique<PitchKernel>(method,frame,hop,fs);pcm.assign(frame,0.);
    if(method==PitchMethod::Specacf)kernel->set_tolerance(.85f);
    if(method==PitchMethod::Mcomb){
        auto fft=make_ooura_backend(frame);magnitude.resize(frame/2+1);phase.resize(frame/2+1);
        if(!spectrum.prepare_source({unsigned(frame),unsigned(hop)}, {},fft.get()))throw std::invalid_argument("mcomb frontend rejected");
    }
}
float PitchPipeline::State::frequency(float v) const noexcept {
    if(method==PitchMethod::Mcomb || method==PitchMethod::Fcomb){float scale=float(fs)/float(frame);return scale*(v>0?v:0);}
    return v>0?float(fs)/(v+0.):0.;
}
float PitchPipeline::State::convert(float v) const noexcept {
    if(unit==PitchOutputUnit::Hertz)return v;
    if(unit==PitchOutputUnit::Bin){float scale=float(frame)/float(fs);return (v>0?v:0)*scale;}
    if(v<2. || v>100000.)return 0.;
    float midi=v/6.875;midi=logf(midi)/.6931471805599453;midi*=12;midi-=3;return midi;
}
PitchPipeline::PitchPipeline(std::string_view name,std::size_t frame,std::size_t hop,unsigned fs):state_(std::make_unique<State>()) {
    if(!pitch_method(name,state_->method))throw std::invalid_argument("unknown aubio pitch method");
    state_->frame=frame;state_->hop=hop;state_->fs=fs;state_->prepare();
}
PitchPipeline::~PitchPipeline()=default;
PitchPipeline::PitchPipeline(PitchPipeline&&) noexcept=default;
PitchPipeline& PitchPipeline::operator=(PitchPipeline&&) noexcept=default;
bool PitchPipeline::State::candidate(std::span<const float> in,float& out) {
    if(method==PitchMethod::Mcomb){
        if(!spectrum.process_hop_source(in,magnitude,phase))return false;
        return kernel->process_spectrum(magnitude,phase,out);
    }
    std::move(pcm.begin()+in.size(),pcm.end(),pcm.begin());std::copy(in.begin(),in.end(),pcm.end()-in.size());
    return kernel->process_frame(pcm,out);
}
bool PitchPipeline::process_hop(std::span<const float> in,float& out) {
    if(in.size()!=state_->hop || (state_->method==PitchMethod::Schmitt && !schmitt_input_cast_defined(in)))return false;float candidate=0;if(!state_->candidate(in,candidate))return false;
    detail::fvec_t input(unsigned(in.size()),const_cast<float*>(in.data()));float frequency=state_->frequency(candidate);
    if(10.*log10f(detail::aubio_level_lin(&input))<state_->silence)frequency=0;
    out=state_->convert(frequency);return true;
}
PitchPipeline::PitchPipeline(const PitchPipeline& other):state_(std::make_unique<State>(*other.state_)){}
PitchPipeline& PitchPipeline::operator=(const PitchPipeline& other){if(this!=&other){PitchPipeline copy(other);state_.swap(copy.state_);}return *this;}
bool PitchPipeline::copy_state_from(const PitchPipeline& other) noexcept {
    auto& a=*state_;const auto& b=*other.state_;
    if(!a.compatible(b) || (a.method==PitchMethod::Mcomb && !a.spectrum.state_compatible(b.spectrum)))return false;
    if(!a.kernel->copy_state_from(*b.kernel))return false;
    if(a.method==PitchMethod::Mcomb && !a.spectrum.copy_state_from(b.spectrum))return false;
    std::copy(b.pcm.begin(),b.pcm.end(),a.pcm.begin());std::copy(b.magnitude.begin(),b.magnitude.end(),a.magnitude.begin());
    std::copy(b.phase.begin(),b.phase.end(),a.phase.begin());a.silence=b.silence;a.unit=b.unit;return true;
}
std::size_t PitchPipeline::owned_bytes() const noexcept {
    return sizeof(*this)+sizeof(State)+state_->kernel->owned_bytes()+
        (state_->pcm.capacity()+state_->magnitude.capacity()+state_->phase.capacity())*sizeof(float)+state_->spectrum.workspace_bytes();
}
bool PitchPipeline::required_bytes(std::string_view name,std::size_t n,std::size_t hop,unsigned fs,std::size_t& out) noexcept {
    PitchMethod method;std::size_t kernel=0;
    if(!pitch_method(name,method) || !PitchKernel::required_bytes(method,n,hop,fs,kernel))return false;
    std::size_t bytes=sizeof(PitchPipeline)+sizeof(State)+kernel+n*sizeof(float);
    if(method==PitchMethod::Mcomb){
        OouraBackendFactory factory(n);std::size_t spectrum=0;
        if(!rhythm_reference_ports::PreparedHopSpectrum::storage_bytes_source({unsigned(n),unsigned(hop)}, {},spectrum,&factory))return false;
        if(spectrum>SIZE_MAX-bytes || (n/2+1)>((SIZE_MAX-bytes-spectrum)/(2*sizeof(float))))return false;
        bytes+=spectrum+(n/2+1)*2*sizeof(float);
    }
    out=bytes;return true;
}
bool pitch_output_unit(std::string_view name,PitchOutputUnit& unit) noexcept {
    if(name=="midi" || name=="cent"){unit=PitchOutputUnit::Midi;return true;}
    if(name=="bin"){unit=PitchOutputUnit::Bin;return true;}
    unit=PitchOutputUnit::Hertz;
    return name=="freq" || name=="hertz" || name=="Hertz" || name=="Hz" || name=="f0" || name=="default";
}
unsigned PitchPipeline::set_unit(std::string_view name) noexcept {
    return pitch_output_unit(name,state_->unit)?0:1;
}
unsigned PitchPipeline::set_silence(float value) noexcept {
    if(!(value<=pitch_max_silence && value>=pitch_min_silence))return 1;
    state_->silence=value;
    return 0;
}
void PitchPipeline::set_tolerance(float v) noexcept {if(state_->method!=PitchMethod::Specacf)state_->kernel->set_tolerance(v);}
float PitchPipeline::tolerance() const noexcept {return state_->method==PitchMethod::Specacf?1.f:state_->kernel->tolerance();}
float PitchPipeline::confidence() const noexcept {return state_->method==PitchMethod::Specacf?state_->kernel->tolerance():state_->kernel->confidence();}
float PitchPipeline::silence() const noexcept {return state_->silence;}
void PitchPipeline::reconstruct(){state_->kernel->reconstruct();std::fill(state_->pcm.begin(),state_->pcm.end(),0.f);std::fill(state_->magnitude.begin(),state_->magnitude.end(),0.f);std::fill(state_->phase.begin(),state_->phase.end(),0.f);state_->spectrum.restart();}
}
