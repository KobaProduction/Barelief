// SPDX-License-Identifier: GPL-2.0-or-later
#include "binding.h"
#include <mir_reference_ports/source_catalogue.h>
#include <array>
namespace mir_e_native {
namespace {
constexpr std::array entries{
    Entry{"mir.silvet.pipeline",Operation::Silvet,"silvet","Silvet process/getRemainingFeatures"},
    Entry{"mir.nnls_chroma.pipeline",Operation::NnlsChroma,"nnls_chroma","NNLSChroma process/getRemainingFeatures"},
    Entry{"mir.nnls_chroma.chordino",Operation::Chordino,"nnls_chroma","Chordino process/getRemainingFeatures"},
    Entry{"mir.nnls_chroma.tuning",Operation::Tuning,"nnls_chroma","Tuning process/getRemainingFeatures"},
    Entry{"mir.nnls_chroma.pcm",Operation::NnlsPcm,"nnls_chroma","NNLSChroma source frequency host profile"},
    Entry{"mir.nnls_chroma.chordino_pcm",Operation::ChordinoPcm,"nnls_chroma","Chordino source frequency host profile"},
    Entry{"mir.nnls_chroma.tuning_pcm",Operation::TuningPcm,"nnls_chroma","Tuning source frequency host profile"},
    Entry{"mir.silvet.cqt",Operation::Cqt,"silvet","Source CQSpectrogram Live/HQ profile"},
    Entry{"mir.silvet.em",Operation::Em,"silvet","Source PLCA EM iterate and distributions"},
    Entry{"mir.silvet.templates",Operation::Templates,"silvet","Source instrument pack and Live model reduction"},
    Entry{"mir.silvet.resampler",Operation::Resampler,"silvet","Source Kaiser/sinc polyphase Resampler"},
    Entry{"mir.silvet.compressor",Operation::Compressor,"silvet","Source FlattenDynamics native DSP"},
    Entry{"mir.silvet.window",Operation::Window,"silvet","Source Double periodic Window"},
    Entry{"mir.nnls_chroma.nnls",Operation::Nnls,"nnls_chroma","Shared Lawson/Hanson Float32 NNLS"},
    Entry{"mir.nnls_chroma.log_spectrum",Operation::LogSpectrum,"nnls_chroma","Log kernel, spectrum and source tuning state"},
    Entry{"mir.nnls_chroma.tune_whiten",Operation::Whiten,"nnls_chroma","Source tuning interpolation and whitening"},
    Entry{"mir.nnls_chroma.chroma",Operation::Chroma,"nnls_chroma","Source semitone, treble and bass inference"},
    Entry{"mir.nnls_chroma.chord_dictionary",Operation::Dictionary,"nnls_chroma","Source chord dictionary transposition"},
    Entry{"mir.nnls_chroma.chord_salience",Operation::Salience,"nnls_chroma","Source normalized chord salience"},
    Entry{"mir.nnls_chroma.chord_decoder",Operation::Decoder,"nnls_chroma","Source temporal Viterbi chord decoder"}};
bool pipeline(Operation op) {return unsigned(op)<=unsigned(Operation::TuningPcm);}
bool silvet_stage(Operation op) {return op>=Operation::Cqt && op<=Operation::Window;}
class Factory final:public rt::Factory {
    Fourier fourier_;
public:
    explicit Factory(Fourier fourier):fourier_(std::move(fourier)){}
    rt::MethodDescription describe(std::string_view kind) const override {return description(entry(kind),{});}
    rt::MethodDescription describe(std::string_view kind,const rt::Settings& settings) const override {return description(entry(kind),settings);}
    std::unique_ptr<rt::Processor> create(std::string_view kind,const rt::Settings& settings) const override {
        auto operation=entry(kind).operation;
        if (pipeline(operation)) return make_pipeline(operation,settings,fourier_);
        if (silvet_stage(operation)) return make_silvet_stage(operation,settings,fourier_);
        return make_chordino_stage(operation,settings);
    }
};
}
const Entry& entry(std::string_view kind) {
    const auto found=std::find_if(entries.begin(),entries.end(),[&](const auto& value){return value.kind==kind;});
    if (found==entries.end()) throw std::invalid_argument("unregistered native E method");
    return *found;
}
std::vector<rt::Registration> registrations(Fourier fourier) {
    auto factory=std::make_shared<Factory>(std::move(fourier));std::vector<rt::Registration> result;
    for (const auto& value:entries) result.push_back({value.kind,factory});
    return result;
}
}
