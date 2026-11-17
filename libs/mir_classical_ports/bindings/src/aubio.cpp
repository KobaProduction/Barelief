// SPDX-License-Identifier: AGPL-3.0-or-later
#include <mir_classical_bindings/factories.h>
#include <mir_classical_ports/aubio/pitch.h>
#include <mir_classical_ports/aubio/onset.h>
#include <mir_classical_ports/aubio/notes.h>
#include <mir_classical_ports/aubio/spectral.h>
#include <mir_classical_ports/aubio/fourier.h>
#include "parameters.h"
namespace mir_classical_bindings {
namespace {
using namespace detail;namespace a=mir_classical_ports::aubio;
constexpr std::string_view revision="ad5cf975aed08cc4562dd008cf9f83b12b82ffb8";
constexpr std::string_view pitch_names[]={"schmitt","fcomb","mcomb","yin","yinfast","yinfft","specacf","default"};
constexpr std::string_view onset_names[]={"energy","hfc","complex","phase","wphase","kl","mkl","specdiff","specflux","default","old_default","complexdomain"};
constexpr std::string_view statistic_names[]={"centroid","spread","skewness","kurtosis","slope","decrease","rolloff"};
enum class Kind {Pitch,Onset,Notes,Descriptor,Statistic,Tss,Whitening,Picker};
struct Method {Kind kind;std::string_view name;};
bool contains(std::span<const std::string_view> names,std::string_view name){return std::find(names.begin(),names.end(),name)!=names.end();}
Method method(std::string_view kind){
    auto name=suffix(kind,"mir.aubio.");
    struct Group {std::string_view prefix;std::span<const std::string_view> names;Kind kind;};
    static constexpr Group groups[]={{"pitch.",pitch_names,Kind::Pitch},{"onset.",onset_names,Kind::Onset},{"onset.",statistic_names,Kind::Onset},{"specdesc.",onset_names,Kind::Descriptor},{"statistics.",statistic_names,Kind::Statistic}};
    for(auto group:groups)if(name.starts_with(group.prefix)){
        auto method_name=name.substr(group.prefix.size());if(contains(group.names,method_name))return {group.kind,method_name};
    }
    static constexpr std::pair<std::string_view,Kind> direct[]={{"notes.default",Kind::Notes},{"tss",Kind::Tss},{"spectral_whitening",Kind::Whitening},{"peakpicker",Kind::Picker}};
    for(auto item:direct)if(name==item.first)return {item.second,name};reject("unknown aubio method");
}
struct Geometry {
    unsigned frame,hop,rate;
    explicit Geometry(const Settings& s):frame(source_unsigned(s,"frame_size")),hop(source_unsigned(s,"hop_size")),rate(source_unsigned(s,"sample_rate")){
        if(frame<1 || frame>INT_MAX || hop<1 || hop>frame || rate<1 || rate>INT_MAX)reject("source PCM geometry rejected");
    }
    std::size_t bins() const noexcept {return std::size_t(frame)/2+1;}
};
struct SpectralGeometry {
    unsigned frame,hop,rate;
    explicit SpectralGeometry(const Settings& s,bool needs_rate):frame(source_unsigned(s,"frame_size")),hop(source_unsigned(s,"hop_size")),rate(needs_rate?source_unsigned(s,"sample_rate"):0){}
    std::size_t bins() const noexcept {return std::size_t(frame)/2+1;}
};
class Pitch final:public FrameProcessorWithoutFlush {
public:
    Pitch(std::string_view name,const Settings& s):Pitch(name,s,Geometry(s)){}
    std::vector<Output> advance(std::span<const NamedValue> values,Event) override {
        const auto& pcm=input<Float32Vector>(values,"pcm");float result=0;if(!pitch_.process_hop(pcm,result))reject("aubio pitch hop rejected");
        return {scalar("pitch",result),scalar("confidence",pitch_.confidence())};
    }
    void reset_native() override {reject("aubio pitch has no reset; recreate source lifetime");}
private:
    Pitch(std::string_view name,const Settings& s,const Geometry& g):pitch_(name,g.frame,g.hop,g.rate){
        if(pitch_.set_unit(setting<std::string>(s,"unit","default")))reject("aubio pitch unit rejected");
        if(pitch_.set_silence(setting<float>(s,"silence",a::pitch_default_silence)))reject("aubio pitch silence rejected");
        auto it=s.find("tolerance");if(it!=s.end())pitch_.set_tolerance(setting<float>(s,"tolerance",0.f));
    }
    a::PitchPipeline pitch_;
};
class Notes final:public FrameProcessorWithoutFlush {
public:
    explicit Notes(const Settings& s):Notes(s,Geometry(s)){}
    std::vector<Output> advance(std::span<const NamedValue> values,Event) override {
        const auto& pcm=input<Float32Vector>(values,"pcm");std::array<float,3> out;if(!notes_.process_hop(pcm,out))reject("aubio notes hop rejected");
        return {scalar("note_on",out[0]),scalar("velocity",out[1]),scalar("note_off",out[2])};
    }
    void reset_native() override {reject("aubio notes has no reset; recreate source lifetime");}
private:
    Notes(const Settings& s,const Geometry& g):notes_(g.frame,g.hop,g.rate){
        if(notes_.set_silence(setting<float>(s,"silence",-70.f)) || notes_.set_minimum_interval_ms(setting<float>(s,"minimum_interval_ms",30.f)) || notes_.set_release_drop(setting<float>(s,"release_drop",10.f)))reject("aubio notes controls rejected");
    }
    a::NotesPipeline notes_;
};
class Onset final:public FrameProcessorWithoutFlush {
public:
    Onset(std::string_view name,const Settings& s){Geometry g(s);a::OnsetConfig config;config.spectrum={unsigned(g.frame),unsigned(g.hop)};config.sample_rate=g.rate;
        if(!a::onset_source_config(name,config))reject("onset source method rejected");a::OouraBackendFactory fft(g.frame);
        if(!onset_.prepare_source(config,&fft))reject("onset frontend rejected");controls(s);
    }
    std::vector<Output> advance(std::span<const NamedValue> values,Event) override {
        const auto& pcm=input<Float32Vector>(values,"pcm");a::OnsetObservation out;if(!onset_.process_hop_source(pcm,out))reject("aubio onset hop rejected");
        return {scalar("onset",out.onset.peak_position),scalar("descriptor",out.descriptor),scalar("thresholded",out.peak.thresholded),
            scalar("last_sample",onset_.last_onset_sample_source()),scalar("last_seconds",onset_.last_onset_seconds_source()),scalar("last_milliseconds",onset_.last_onset_milliseconds_source())};
    }
    void reset_native() override {onset_.reset();} // Native clocks only; not analytical restart.
private:
    void controls(const Settings& s){
        if(!onset_.set_threshold_source(setting<float>(s,"threshold",onset_.threshold())) || !onset_.set_silence_source(setting<float>(s,"silence",onset_.silence_db())) ||
            !onset_.set_compression_source(setting<float>(s,"compression",onset_.compression_source())) || !onset_.set_whitening_source(source_flag(s,"whitening",onset_.whitening_enabled()?1u:0u)))reject("onset controls rejected");
        if(!onset_.set_delay_samples_source(setting<std::uint32_t>(s,"delay_samples",std::uint32_t(onset_.delay_samples()))) ||
            !onset_.set_minimum_interval_samples_source(setting<std::uint32_t>(s,"minimum_interval_samples",std::uint32_t(onset_.minimum_interval_samples()))))reject("onset clock controls rejected");
    }
    a::OnsetPipeline onset_;
};
class Descriptor final:public FrameProcessorWithoutFlush {
public:
    Descriptor(std::string_view name,const Settings& s){auto bins=std::size_t(source_unsigned(s,"frame_size"))/2+1;rhythm_reference_ports::OnsetRecipe method;if(!a::onset_method(name,method) || !descriptor_.prepare(bins,method))reject("descriptor source geometry rejected");}
    std::vector<Output> advance(std::span<const NamedValue> values,Event) override {
        float result=0;if(!descriptor_.process_source(input<Float32Vector>(values,"magnitude"),input<Float32Vector>(values,"phase"),result))reject("source descriptor input rejected");return {scalar("descriptor",result)};
    }
    void reset_native() override {reject("aubio specdesc has no reset; recreate source lifetime");}
private:a::OnsetDescriptor descriptor_;
};
class Statistic final:public FrameProcessorWithoutFlush {
public:
    explicit Statistic(std::string_view name):method_(a::SpectralStatistic(std::find(std::begin(statistic_names),std::end(statistic_names),name)-std::begin(statistic_names))){}
    std::vector<Output> advance(std::span<const NamedValue> values,Event) override {
        float result=0;if(!a::spectral_statistic(method_,input<Float32Vector>(values,"magnitude"),result))reject("source statistic rejected");return {scalar("descriptor",result)};
    }
    void reset_native() override {reject("statistic has no native reset");}
private:a::SpectralStatistic method_;
};
class Tss final:public FrameProcessorWithoutFlush {
public:
    explicit Tss(const Settings& s):Tss(s,SpectralGeometry(s,false)){}
    std::vector<Output> advance(std::span<const NamedValue> values,Event) override {
        const auto& magnitude=input<Float32Vector>(values,"magnitude");const auto& phase=input<Float32Vector>(values,"phase");
        Float32Vector tm(bins_),tp(bins_),sm(bins_),sp(bins_);if(!tss_.process(magnitude,phase,tm,tp,sm,sp))reject("TSS source extent rejected");
        return {indexed("transient_norm",std::move(tm)),indexed("transient_phas",std::move(tp)),indexed("steady_norm",std::move(sm)),indexed("steady_phas",std::move(sp))};
    }
    void reset_native() override {reject("TSS has no reset; recreate source lifetime");}
private:
    Tss(const Settings& s,const SpectralGeometry& g):bins_(g.bins()),tss_(g.frame,g.hop){tss_.set_threshold(setting<float>(s,"threshold",.25f));tss_.set_alpha(setting<float>(s,"alpha",3.f));tss_.set_beta(setting<float>(s,"beta",4.f));}
    std::size_t bins_;a::TransientSteadySeparation tss_;
};
class Whitening final:public FrameProcessorWithoutFlush {
public:
    explicit Whitening(const Settings& s){SpectralGeometry g(s,true);rhythm_reference_ports::SpectralWhiteningConfig config;config.frame_period_s=float(g.hop)/float(g.rate);config.relax_time_s=setting<float>(s,"relax_time",250.f);config.floor=setting<float>(s,"floor",1.e-4f);
        if(!whitening_.prepare_source(g.bins(),config))reject("whitening source controls rejected");}
    std::vector<Output> advance(std::span<const NamedValue> values,Event) override {
        const auto& magnitude=input<Float32Vector>(values,"magnitude");const auto& phase=input<Float32Vector>(values,"phase");size_is(phase.size(),magnitude.size());
        Float32Vector result(magnitude.size());if(!whitening_.process_source(magnitude,result))reject("whitening source extent rejected");return {indexed("whitened_norm",std::move(result)),indexed("whitened_phas",phase)};
    }
    void reset_native() override {whitening_.reset();}
private:a::AdaptiveWhitening whitening_;
};
class Picker final:public FrameProcessorWithoutFlush {
public:
    explicit Picker(const Settings& s){if(!picker_.prepare_source() || !picker_.set_threshold_source(setting<float>(s,"threshold",.1f)))reject("peakpicker source threshold rejected");}
    std::vector<Output> advance(std::span<const NamedValue> values,Event) override {
        auto novelty=input<float>(values,"novelty");rhythm_reference_ports::AdaptivePeakObservation out;if(!picker_.process_source(novelty,out))reject("peakpicker source novelty rejected");return {scalar("position",out.position),scalar("thresholded",out.thresholded)};
    }
    void reset_native() override {reject("peakpicker has no reset; recreate source lifetime");}
private:a::PeakPicker picker_;
};
std::unique_ptr<mir_native_runtime::Processor> create(Method m,const Settings& s){
    switch(m.kind){case Kind::Pitch:return std::make_unique<Pitch>(m.name,s);case Kind::Onset:return std::make_unique<Onset>(m.name,s);case Kind::Notes:return std::make_unique<Notes>(s);case Kind::Descriptor:return std::make_unique<Descriptor>(m.name,s);case Kind::Statistic:return std::make_unique<Statistic>(m.name);case Kind::Tss:return std::make_unique<Tss>(s);case Kind::Whitening:return std::make_unique<Whitening>(s);case Kind::Picker:return std::make_unique<Picker>(s);}reject("unreachable method");
}
std::vector<PortDescription> inputs(Kind kind){
    if(kind==Kind::Picker)return {{"novelty",ValueType::Float32}};
    if(kind==Kind::Pitch || kind==Kind::Onset || kind==Kind::Notes)return {{"pcm",ValueType::Float32Vector}};
    if(kind==Kind::Statistic)return {{"magnitude",ValueType::Float32Vector}};
    return {{"magnitude",ValueType::Float32Vector},{"phase",ValueType::Float32Vector}};
}
std::vector<PortDescription> outputs(Kind kind){
    switch(kind){
        case Kind::Pitch:return {{"pitch",ValueType::Float32},{"confidence",ValueType::Float32}};
        case Kind::Onset:return {{"onset",ValueType::Float32},{"descriptor",ValueType::Float32},{"thresholded",ValueType::Float32},{"last_sample",ValueType::UInt32},{"last_seconds",ValueType::Float32},{"last_milliseconds",ValueType::Float32}};
        case Kind::Notes:return {{"note_on",ValueType::Float32},{"velocity",ValueType::Float32},{"note_off",ValueType::Float32}};
        case Kind::Tss:return {{"transient_norm",ValueType::Float32Vector},{"transient_phas",ValueType::Float32Vector},{"steady_norm",ValueType::Float32Vector},{"steady_phas",ValueType::Float32Vector}};
        case Kind::Whitening:return {{"whitened_norm",ValueType::Float32Vector},{"whitened_phas",ValueType::Float32Vector}};
        case Kind::Picker:return {{"position",ValueType::Float32},{"thresholded",ValueType::Float32}};
        default:return {{"descriptor",ValueType::Float32}};
    }
}
class Family final:public Factory {
public:
    MethodDescription describe(std::string_view kind) const override {
        auto m=method(kind);bool stateful=m.kind!=Kind::Statistic;bool reset=m.kind==Kind::Onset || m.kind==Kind::Whitening;
        return description(kind,"aubio",std::string(kind.substr(10)),std::string(revision),inputs(m.kind),outputs(m.kind),stateful,reset);
    }
    std::unique_ptr<mir_native_runtime::Processor> create(std::string_view kind,const Settings& s) const override {return mir_classical_bindings::create(method(kind),s);}
};
}
namespace {
void append_statistics(std::vector<mir_native_runtime::Registration>& result,const std::shared_ptr<const mir_native_runtime::Factory>& factory){
    for(auto name:statistic_names){result.push_back({"mir.aubio.statistics."+std::string(name),factory});result.push_back({"mir.aubio.onset."+std::string(name),factory});}
}
}
std::vector<mir_native_runtime::Registration> aubio_registrations(){
    auto factory=std::make_shared<Family>();std::vector<mir_native_runtime::Registration> result;
    for(auto name:pitch_names)result.push_back({"mir.aubio.pitch."+std::string(name),factory});
    for(auto name:onset_names){result.push_back({"mir.aubio.onset."+std::string(name),factory});result.push_back({"mir.aubio.specdesc."+std::string(name),factory});}
    append_statistics(result,factory);
    for(auto name:{"notes.default","tss","spectral_whitening","peakpicker"})result.push_back({"mir.aubio."+std::string(name),factory});return result;
}
}
