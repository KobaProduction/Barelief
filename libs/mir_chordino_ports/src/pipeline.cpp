// SPDX-License-Identifier: GPL-2.0-or-later
// Native lifecycle decomposition of NNLSBase/NNLSChroma/Chordino/Tuning, 4c5f214a.
#include "mir_chordino_ports/pipeline.h"
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
namespace mir_chordino_ports {
Pipeline::Pipeline(float sample_rate,EntryPoint entry,const ChromaSettings& settings)
    :sample_rate_(sample_rate),entry_(entry),settings_(settings),dictionary_(log_bins*semitones,0) {}
namespace {
void preflight_source_initialization(float rate,std::size_t block) {
    if (!std::isfinite(rate) || double(rate)<std::numeric_limits<int>::min() || double(rate)>std::numeric_limits<int>::max())
        throw std::domain_error("NNLS sample rate has undefined source integer conversion");
    if (block<4 || block>std::numeric_limits<int>::max()/80)
        throw std::domain_error("NNLS source kernel oversampled lookup/integer product domain");
}
}

bool Pipeline::initialize(std::size_t channels,std::size_t step,std::size_t block,
                          std::span<const ChordTemplate> custom) {
    preflight_source_initialization(sample_rate_,block);
    // Native initialise does not reset histories, and note dictionary accumulates on reinitialise.
    add_note_dictionary(dictionary_,settings_.shape);
    append_whitening_window(window_);
    if (channels!=1) return false;
    block_=block;step_=step;tuning.frames=0;
    kernel_=make_log_kernel(static_cast<int>(sample_rate_),static_cast<int>(block));
    if (entry_==EntryPoint::Chordino) {
        auto additional=make_chord_dictionary(settings_.boost_no_chord,settings_.harte_syntax,custom);
        chords_.labels=additional.labels;
        chords_.profiles.insert(chords_.profiles.end(),additional.profiles.begin(),additional.profiles.end());
        chords_.notes.insert(chords_.notes.end(),additional.notes.begin(),additional.notes.end());
    }
    return true;
}
void Pipeline::reset() {tuning.reset();spectra_.clear();local_tunings_.clear();}
FeatureSet Pipeline::process(std::span<const float> spectrum,SourceRealTime timestamp) {
    auto log=log_spectrum(kernel_,spectrum,settings_.rollon);
    float local=tuning.push(log);
    local_tunings_.push_back(local);
    spectra_.push_back({true,false,timestamp,{},std::move(log),{}});
    if (entry_==EntryPoint::NnlsChroma) return {{0,{spectra_.back()}}};
    if (entry_==EntryPoint::Tuning) return {{1,{{true,false,timestamp,{},
        {float(440*std::pow(2,local/12))},{}}}}};
    return {};
}
FeatureSet Pipeline::remaining_features() const {
    if (spectra_.empty()) return {};
    if (entry_==EntryPoint::NnlsChroma) return chroma_features();
    if (entry_==EntryPoint::Tuning) return tuning_features();
    return chord_features();
}
std::vector<ChromaFrame> Pipeline::chroma_frames(bool normalize) const {
    std::vector<ChromaFrame> result;
    float global=tuning.global();
    auto settings=settings_;
    if (!normalize) settings.normalization=0;
    for (std::size_t i=0;i<spectra_.size();++i) {
        auto whitened=tune_and_whiten(spectra_[i].values,settings_.local_tuning?local_tunings_[i]:global,
                                      settings_.whitening,window_);
        result.push_back(infer_chroma(whitened,dictionary_,settings));
    }
    return result;
}
FeatureSet Pipeline::chroma_features() const {
    FeatureSet result;
    auto frames=chroma_frames(true);
    float global=tuning.global();
    for (std::size_t i=0;i<spectra_.size();++i) {
        auto tuned=tune_and_whiten(spectra_[i].values,settings_.local_tuning?local_tunings_[i]:global,
                                   settings_.whitening,window_);
        std::array<std::vector<float>,5> outputs{std::move(tuned),frames[i].semitone,
            frames[i].treble,frames[i].bass,frames[i].both};
        for (int output=0;output<5;++output)
            result[output+1].push_back({true,false,spectra_[i].timestamp,{},std::move(outputs[output]),{}});
    }
    return result;
}
FeatureSet Pipeline::tuning_features() const {
    float hz=tuning.global_hz();
    char label[50];std::snprintf(label,sizeof(label),"%0.1f Hz",hz);
    return {{0,{{true,true,SourceRealTime::from_frames(0,std::lrintf(sample_rate_)),
        spectra_.back().timestamp,{hz},label}}}};
}
}
