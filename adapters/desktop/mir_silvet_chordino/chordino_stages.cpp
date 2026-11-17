// SPDX-License-Identifier: GPL-2.0-or-later
#include "binding.h"
#include <mir_chordino_ports/chord_stages.h>
#include <mir_nnls_math/nnls.h>
#include <array>
#include <cmath>
namespace mir_e_native {
mir_chordino_ports::ChromaSettings native_chroma_settings(const rt::Settings& settings) {
    mir_chordino_ports::ChromaSettings result;
    constexpr std::array names{"useNNLS","whitening","s","rollon","boostn","tuningmode","chromanormalize","usehartesyntax","preset"};
    for (auto name:names) if (rt::find_setting(settings,name)) mir_chordino_ports::set_parameter(result,name,scalar(settings,name,0));
    return result;
}
namespace {
namespace source=mir_chordino_ports;
void bins(std::span<const float> values,std::size_t count) {
    if (values.size()!=count) throw rt::SourceError("SourceGeometry","source feature vector width differs");
}
source::ChordDictionary dictionary(const rt::Settings& settings) {
    auto parameters=native_chroma_settings(settings);
    auto custom=source::parse_chord_dictionary(text(settings,"chordDictionary"));
    return source::make_chord_dictionary(parameters.boost_no_chord,parameters.harte_syntax,custom);
}
class Nnls final:public rt::Processor {
public:
    std::vector<rt::Output> process(std::span<const rt::NamedValue> values,rt::Event) override {
        auto rows=input<std::int32_t>(values,"rows"),columns=input<std::int32_t>(values,"columns");
        const auto& matrix=input<rt::Float32Vector>(values,"matrix");const auto& target=input<rt::Float32Vector>(values,"target");
        if (rows>0 && columns>0 && (matrix.size()<std::size_t(rows)*columns || target.size()<std::size_t(rows))) throw rt::SourceError("SourceGeometry","NNLS column-major storage is too small");
        auto result=mir_nnls_math::solve_nnls(matrix,rows,columns,target);
        return {{"activation",std::move(result.activation),{}},{"dual",std::move(result.dual),{}},{"residual",result.residual,{}},{"mode",std::int32_t(result.mode),{}}};
    }
    void reset_native() override {throw rt::SourceError("UnsupportedReset","source NNLS has no reset method");}
};
class LogSpectrum final:public rt::Processor {
    std::size_t block_;
    source::SparseLogKernel kernel_;
    source::TuningState tuning_;
    float rollon_;
public:
    explicit LogSpectrum(const rt::Settings& settings):block_(size_setting(settings,"block",16384)),rollon_(scalar(settings,"rollon",0)) {
        if (block_<4 || block_>INT32_MAX/80) throw rt::SourceError("SourceUndefinedDomain","source log-kernel block integer/oversampled lookup domain");
        kernel_=source::make_log_kernel(int(chordino_sample_rate(settings)),int(block_));
    }
    std::vector<rt::Output> process(std::span<const rt::NamedValue> values,rt::Event) override {
        if (values.empty()) return {};
        const auto& spectrum=input<rt::Float32Vector>(values,"spectrum");bins(spectrum,2*(block_/2+1));
        auto output=source::log_spectrum(kernel_,spectrum,rollon_);float local=tuning_.push(output);
        return {{"spectrum",std::move(output),{}},{"localTuning",local,{}},{"globalTuning",tuning_.global(),{}}};
    }
    void reset_native() override {tuning_.reset();}
};
class Whiten final:public rt::Processor {
    std::vector<float> window_=source::make_whitening_window();
    float whitening_;
public:
    explicit Whiten(const rt::Settings& settings):whitening_(scalar(settings,"whitening",1)){}
    std::vector<rt::Output> process(std::span<const rt::NamedValue> values,rt::Event) override {
        const auto& spectrum=input<rt::Float32Vector>(values,"spectrum");bins(spectrum,source::log_bins);
        float tuning=input<float>(values,"normalizedTuning");double shift=std::floor(tuning*3);
        if (!(shift>=-2 && shift<=2)) throw rt::SourceError("SourceUndefinedDomain","source tuning interpolation indices exceed log-spectrum storage");
        return {{"spectrum",source::tune_and_whiten(spectrum,tuning,whitening_,window_),{}}};
    }
    void reset_native() override {throw rt::SourceError("UnsupportedReset","source whitening function has no reset");}
};
class Chroma final:public rt::Processor {
    source::ChromaSettings settings_;
    std::vector<float> dictionary_;
public:
    explicit Chroma(const rt::Settings& settings):settings_(native_chroma_settings(settings)),dictionary_(source::make_note_dictionary(settings_.shape)){}
    std::vector<rt::Output> process(std::span<const rt::NamedValue> values,rt::Event) override {
        const auto& spectrum=input<rt::Float32Vector>(values,"spectrum");bins(spectrum,source::log_bins);
        auto frame=source::infer_chroma(spectrum,dictionary_,settings_);
        return {{"semitone",std::move(frame.semitone),{}},{"treble",std::move(frame.treble),{}},{"bass",std::move(frame.bass),{}},{"both",std::move(frame.both),{}}};
    }
    void reset_native() override {throw rt::SourceError("UnsupportedReset","source chroma function has no reset");}
};
rt::Float32Matrix profiles(const source::ChordDictionary& dictionary) {
    rt::Float32Matrix result;
    for (std::size_t i=0;i<dictionary.labels.size();++i) result.emplace_back(dictionary.profiles.begin()+24*i,dictionary.profiles.begin()+24*(i+1));
    return result;
}
rt::Int32Matrix notes(const source::ChordDictionary& dictionary) {
    rt::Int32Matrix result;
    for (const auto& row:dictionary.notes) result.emplace_back(row.begin(),row.end());
    return result;
}
class Dictionary final:public rt::Processor {
public:
    std::vector<rt::Output> process(std::span<const rt::NamedValue> values,rt::Event) override {
        auto custom=source::parse_chord_dictionary(input<std::string>(values,"dictionary"));
        auto result=source::make_chord_dictionary(input<float>(values,"boostNoChord"),input<float>(values,"harteSyntax"),custom);
        return {{"labels",result.labels,{}},{"profiles",profiles(result),{}},{"notes",notes(result),{}}};
    }
    void reset_native() override {throw rt::SourceError("UnsupportedReset","source dictionary constructor has no reset");}
};
class Salience final:public rt::Processor {
    source::ChordDictionary dictionary_;
public:
    explicit Salience(const rt::Settings& settings):dictionary_(dictionary(settings)){}
    std::vector<rt::Output> process(std::span<const rt::NamedValue> values,rt::Event) override {
        const auto& spectrum=input<rt::Float32Vector>(values,"spectrum");bins(spectrum,24);
        return {{"probability",source::chord_salience(spectrum,dictionary_),{}}};
    }
    void reset_native() override {throw rt::SourceError("UnsupportedReset","source salience function has no reset");}
};
void observation_geometry(const rt::Float64Matrix& observation) {
    if (observation.empty()) return;
    if (observation.front().empty()) throw rt::SourceError("SourceUndefinedDomain","source decoder requires at least one state");
    for (const auto& row:observation) if (row.size()!=observation.front().size()) throw rt::SourceError("SourceGeometry","source decoder matrix is ragged");
}
class Decoder final:public rt::Processor {
public:
    std::vector<rt::Output> process(std::span<const rt::NamedValue> values,rt::Event) override {
        const auto& observation=input<rt::Float64Matrix>(values,"observation");observation_geometry(observation);
        auto result=source::decode_chords(observation);
        rt::Int32Vector path(result.path.begin(),result.path.end());
        return {{"path",std::move(path),{}},{"delta",std::move(result.delta),{}},{"change",std::move(result.change),{}},{"logLikelihood",std::move(result.log_likelihood),{}},{"scale",std::move(result.scale),{}}};
    }
    void reset_native() override {throw rt::SourceError("UnsupportedReset","source decoder function has no reset");}
};
}
std::unique_ptr<rt::Processor> make_chordino_stage(Operation operation,const rt::Settings& settings) {
    switch (operation) {
    case Operation::Nnls:return std::make_unique<Nnls>();
    case Operation::LogSpectrum:return std::make_unique<LogSpectrum>(settings);
    case Operation::Whiten:return std::make_unique<Whiten>(settings);
    case Operation::Chroma:return std::make_unique<Chroma>(settings);
    case Operation::Dictionary:return std::make_unique<Dictionary>();
    case Operation::Salience:return std::make_unique<Salience>(settings);
    default:return std::make_unique<Decoder>();
    }
}
}
