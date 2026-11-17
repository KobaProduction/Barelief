// SPDX-License-Identifier: GPL-2.0-or-later
#include "binding.h"
#include <mir_silvet_ports/native_stages.h>
#include <mir_silvet_ports/source_resampler.h>
#include <cmath>
namespace mir_e_native {
int source_mode(const rt::Settings& settings) {
    float mode=scalar(settings,"mode",1);double rounded=mode+0.5;
    if (!std::isfinite(rounded) || rounded<INT32_MIN || rounded>INT32_MAX) throw rt::SourceError("SourceUndefinedDomain","Silvet source mode integer conversion");
    return int(rounded);
}
namespace {
class Cqt final:public rt::Processor {
    mir_silvet_ports::SourceCqt cqt_;
public:
    Cqt(const rt::Settings& settings,Fourier service):cqt_(mir_silvet_ports::Pipeline::ProcessingMode(source_mode(settings)),std::move(service)){}
    std::vector<rt::Output> process(std::span<const rt::NamedValue> values,rt::Event event) override {
        rt::Float64Matrix output;
        if (!values.empty()) output=cqt_.process(input<rt::Float64Vector>(values,"samples"));
        if (event==rt::Event::EndOfStream) {auto tail=cqt_.remaining_output();output.insert(output.end(),tail.begin(),tail.end());}
        return {{"spectrogram",std::move(output),{}}};
    }
    void reset_native() override {throw rt::SourceError("UnsupportedReset","CQSpectrogram has no source reset method");}
};
mir_silvet_ports::SourceInstrumentSettings instrument_settings(const rt::Settings& settings) {
    return {source_mode(settings),std::size_t(std::lrintf(scalar(settings,"instrument",0)))};
}
std::optional<float> sparsity(const rt::Settings& settings,const char* key) {
    if(!settings.contains(key))return {};
    return scalar(settings,key,0);
}
class Em final:public rt::Processor {
    mir_silvet_ports::SourceEm em_;
public:
    explicit Em(const rt::Settings& settings):em_(instrument_settings(settings),boolean(settings,"useShifts",source_mode(settings)==1),
        sparsity(settings,"pitchSparsity"),sparsity(settings,"sourceSparsity")) {}
    std::vector<rt::Output> process(std::span<const rt::NamedValue> values,rt::Event) override {
        if(values.empty())return {};
        auto result=em_.process(input<rt::Float64Vector>(values,"column"));
        rt::Value shifts=result.shifts?rt::Value(std::move(*result.shifts)):rt::Value(rt::None{});
        return {{"pitches",std::move(result.pitches),{}},{"estimate",std::move(result.estimate),{}},
            {"sources",std::move(result.sources),{}},{"shifts",std::move(shifts),{}}};
    }
    void reset_native() override {throw rt::SourceError("UnsupportedReset","EM has no source reset method");}
};
class Templates final:public rt::Processor {
    mir_silvet_ports::SourceTemplates pack_;
public:
    explicit Templates(const rt::Settings& settings):pack_(mir_silvet_ports::source_templates(instrument_settings(settings))) {}
    std::vector<rt::Output> process(std::span<const rt::NamedValue>,rt::Event) override {
        return {{"name",pack_.name,{}},{"models",pack_.models,{}},{"noteBounds",pack_.bounds,{}},
            {"polyphony",std::int32_t(pack_.polyphony),{}},{"threshold",pack_.threshold,{}}};
    }
    void reset_native() override {throw rt::SourceError("UnsupportedReset","immutable source pack");}
};
template<class Stage> std::unique_ptr<rt::Processor> instrument_stage(const rt::Settings& settings) {
    try{return std::make_unique<Stage>(settings);}
    catch(const std::out_of_range& error){throw rt::SourceError("SourceUndefinedDomain",error.what());}
}
std::unique_ptr<mir_silvet_ports::cq::Resampler> resampler(const rt::Settings& settings) {
    auto source=integer(settings,"sourceRate",44100),target=integer(settings,"targetRate",44100);
    if (source<1 || target<1 || source>INT32_MAX || target>INT32_MAX) throw rt::SourceError("SourceUndefinedDomain","source Resampler integer rates must be positive");
    const auto snr=double_scalar(settings,"snr",100);
    const auto bandwidth=double_scalar(settings,"bandwidth",0.02);
    try {return std::make_unique<mir_silvet_ports::cq::Resampler>(int(source),int(target),snr,bandwidth);}
    catch(const std::invalid_argument& error){throw rt::SourceError("SourceUndefinedDomain",error.what());}
}
class Resampler final:public rt::Processor {
    std::unique_ptr<mir_silvet_ports::cq::Resampler> resampler_;
public:
    explicit Resampler(const rt::Settings& settings):resampler_(resampler(settings)){}
    std::vector<rt::Output> process(std::span<const rt::NamedValue> values,rt::Event) override {
        if (values.empty()) return {};
        const auto& samples=input<rt::Float64Vector>(values,"samples");
        if (samples.size()>INT32_MAX) throw rt::SourceError("SourceUndefinedDomain","source Resampler sample count is int");
        return {{"samples",resampler_->process(samples.data(),int(samples.size())),{}},{"latency",std::int32_t(resampler_->getLatency()),{}}};
    }
    void reset_native() override {throw rt::SourceError("UnsupportedReset","Resampler has no source reset method");}
};
int compressor_rate(const rt::Settings& settings) {
    const auto rate=integer(settings,"sampleRate",44100);
    std::size_t storage=0;
    if(rate<INT32_MIN || rate>INT32_MAX || !mir_silvet_ports::SourceCompressor::storage_bytes(int(rate),storage))
        throw rt::SourceError("SourceUndefinedDomain","Silvet compressor derived history is outside the source integer or allocation domain");
    return int(rate);
}
class Compressor final:public rt::Processor {
    mir_silvet_ports::SourceCompressor compressor_;
public:
    explicit Compressor(const rt::Settings& settings):compressor_(compressor_rate(settings)){}
    std::vector<rt::Output> process(std::span<const rt::NamedValue> values,rt::Event) override {
        if (values.empty()) return {};
        auto result=compressor_.process(input<rt::Float32Vector>(values,"samples"));
        return {{"samples",std::move(result.samples),{}},{"gain",result.gain,{}}};
    }
    void reset_native() override {compressor_.reset();}
};
class Window final:public rt::Processor {
    int type_;
public:
    explicit Window(const rt::Settings& settings):type_(int(integer(settings,"type",mir_silvet_ports::source_default_window_type()))) {}
    std::vector<rt::Output> process(std::span<const rt::NamedValue> values,rt::Event) override {
        const auto& samples=input<rt::Float64Vector>(values,"samples");
        if (samples.size()>INT32_MAX) throw rt::SourceError("SourceUndefinedDomain","source Window size is int");
        auto result=mir_silvet_ports::source_window(type_,samples);
        return {{"samples",std::move(result.samples),{}},{"coefficients",std::move(result.coefficients),{}}};
    }
    void reset_native() override {throw rt::SourceError("UnsupportedReset","source Window has no reset method");}
};
}
std::unique_ptr<rt::Processor> make_silvet_stage(Operation operation,const rt::Settings& settings,Fourier service) {
    switch (operation) {
    case Operation::Cqt:return std::make_unique<Cqt>(settings,std::move(service));
    case Operation::Em:return instrument_stage<Em>(settings);
    case Operation::Templates:return instrument_stage<Templates>(settings);
    case Operation::Resampler:return std::make_unique<Resampler>(settings);
    case Operation::Compressor:return std::make_unique<Compressor>(settings);
    default:return std::make_unique<Window>(settings);
    }
}
}
