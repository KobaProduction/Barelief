// SPDX-License-Identifier: GPL-2.0-or-later
#include "binding.h"
#include <mir_silvet_ports/pipeline.h>
#include <mir_chordino_ports/pipeline.h>
#include <mir_chordino_ports/spectrum_input.h>
#include <cmath>
namespace mir_e_native {
namespace {
using Features=mir_source_time::SourceFeatureSet;
void check_mode(float mode) {
    if (!std::isfinite(mode) || double(mode)+0.5<double(INT32_MIN) || double(mode)+0.5>double(INT32_MAX))
        throw rt::SourceError("SourceUndefinedDomain","Silvet mode cannot be converted to source int");
}
class Silvet final:public rt::Processor {
    std::size_t block_;
    mir_silvet_ports::Pipeline pipeline_;
public:
    Silvet(const rt::Settings& settings,Fourier fourier)
        :block_(size_setting(settings,"block",1024)),pipeline_(scalar(settings,"sampleRate",44100),std::move(fourier)) {
        auto mode=scalar(settings,"mode",1);check_mode(mode);pipeline_.setParameter("mode",mode);
        auto instrument=scalar(settings,"instrument",0);long index=std::lrintf(instrument);
        if (index<0 || std::size_t(index)>=pipeline_.instrument_names().size()) throw rt::SourceError("SourceUndefinedDomain","Silvet instrument index outside source model bank");
        pipeline_.setParameter("instrument",instrument);pipeline_.setParameter("finetune",scalar(settings,"finetune",0));
        if (!pipeline_.initialise(size_setting(settings,"channels",1),size_setting(settings,"step",block_),block_)) throw rt::SourceError("Initialise","Silvet source initialise rejected geometry/rate");
    }
    std::vector<rt::Output> process(std::span<const rt::NamedValue> values,rt::Event event) override {
        Features features;
        if (!values.empty()) {
            const auto& pcm=input<rt::Float32Vector>(values,"pcm");
            if (pcm.size()!=block_) throw std::invalid_argument("Silvet native PCM block shape");
            if (!block_) throw rt::SourceError("SourceUndefinedDomain","Silvet process takes &flattened[0] for zero block");
            const float* frame=pcm.data();features=pipeline_.process(&frame,timestamp(values));
        }
        if (event==rt::Event::EndOfStream) append(features,pipeline_.getRemainingFeatures());
        return {{"features",publish(features),{}}};
    }
    void reset_native() override {pipeline_.reset();}
};
mir_chordino_ports::ChromaSettings chroma_settings(const rt::Settings& settings) {return native_chroma_settings(settings);}
mir_chordino_ports::EntryPoint point(Operation operation) {
    if (operation==Operation::Chordino || operation==Operation::ChordinoPcm) return mir_chordino_ports::EntryPoint::Chordino;
    if (operation==Operation::Tuning || operation==Operation::TuningPcm) return mir_chordino_ports::EntryPoint::Tuning;
    return mir_chordino_ports::EntryPoint::NnlsChroma;
}
bool pcm_input(Operation operation) {return operation==Operation::NnlsPcm || operation==Operation::ChordinoPcm || operation==Operation::TuningPcm;}
class Chordino final:public rt::Processor {
    std::size_t block_;
    mir_chordino_ports::Pipeline pipeline_;
    std::unique_ptr<mir_chordino_ports::SpectrumInput> host_;
public:
    Chordino(Operation operation,const rt::Settings& settings,Fourier fourier)
        :block_(size_setting(settings,"block",16384)),pipeline_(chordino_sample_rate(settings),point(operation),chroma_settings(settings)) {
        auto custom=mir_chordino_ports::parse_chord_dictionary(text(settings,"chordDictionary"));
        if (block_<4 || block_>INT32_MAX/80) throw rt::SourceError("SourceUndefinedDomain","NNLS source kernel oversampled lookup/integer product domain");
        if (!pipeline_.initialize(size_setting(settings,"channels",1),size_setting(settings,"step",2048),block_,custom)) throw rt::SourceError("Initialise","NNLS source initialise rejected geometry");
        if (pcm_input(operation)) host_=std::make_unique<mir_chordino_ports::SpectrumInput>(scalar(settings,"sampleRate",44100),block_,std::move(fourier));
    }
    std::vector<rt::Output> process(std::span<const rt::NamedValue> values,rt::Event event) override {
        mir_chordino_ports::FeatureSet features;
        if (!values.empty()) features=process_frame(values);
        if (event==rt::Event::EndOfStream) append(features,pipeline_.remaining_features());
        return {{"features",publish(features),{}}};
    }
    void reset_native() override {pipeline_.reset();}
private:
    mir_chordino_ports::FeatureSet process_frame(std::span<const rt::NamedValue> values) {
        auto time=timestamp(values);
        if (host_) {
            const auto& pcm=input<rt::Float32Vector>(values,"pcm");
            if (pcm.size()!=block_) throw std::invalid_argument("NNLS native PCM block shape");
            return pipeline_.process(host_->spectrum(pcm),host_->timestamp(time));
        }
        const auto& spectrum=input<rt::Float32Vector>(values,"spectrum");
        if (spectrum.size()!=block_+2) throw std::invalid_argument("NNLS native interleaved spectrum shape");
        return pipeline_.process(spectrum,time);
    }
};
}
std::unique_ptr<rt::Processor> make_pipeline(Operation operation,const rt::Settings& settings,Fourier fourier) {
    if (operation==Operation::Silvet) return std::make_unique<Silvet>(settings,std::move(fourier));
    return std::make_unique<Chordino>(operation,settings,std::move(fourier));
}
}
