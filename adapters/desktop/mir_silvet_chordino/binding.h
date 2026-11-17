// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <mir_silvet_chordino/factory.h>
#include <mir_native_runtime/settings.h>
#include <mir_source_time/source_feature.h>
#include <mir_chordino_ports/spectral_stages.h>
#include <algorithm>
#include <limits>
namespace mir_e_native {
namespace rt=mir_native_runtime;
using Fourier=std::shared_ptr<const mir_fourier::NativeFourierService>;
enum class Operation {Silvet,NnlsChroma,Chordino,Tuning,NnlsPcm,ChordinoPcm,TuningPcm,Cqt,Em,Templates,Resampler,Compressor,Window,Nnls,LogSpectrum,Whiten,Chroma,Dictionary,Salience,Decoder};
struct Entry {const char* kind;Operation operation;const char* library;const char* source_name;};
const Entry& entry(std::string_view);
float scalar(const rt::Settings&,std::string_view,float fallback);
float chordino_sample_rate(const rt::Settings&);
double double_scalar(const rt::Settings&,std::string_view,double fallback);
std::int64_t integer(const rt::Settings&,std::string_view,std::int64_t fallback);
int source_mode(const rt::Settings&);
bool boolean(const rt::Settings&,std::string_view,bool fallback);
std::string text(const rt::Settings&,std::string_view,std::string fallback={});
std::size_t size_setting(const rt::Settings&,std::string_view,std::size_t fallback);
template<class T> const T& input(std::span<const rt::NamedValue> inputs,std::string_view name) {
    const auto found=std::find_if(inputs.begin(),inputs.end(),[&](const auto& value){return value.name==name;});
    if (found==inputs.end()) throw std::invalid_argument("missing native input "+std::string(name));
    const auto* value=std::get_if<T>(&found->value);
    if (!value) throw std::invalid_argument("wrong native input type "+std::string(name));
    return *value;
}
mir_source_time::SourceRealTime timestamp(std::span<const rt::NamedValue>);
template<class Features> rt::EventGroups publish(const Features& features) {
    rt::EventGroups output;
    for (const auto& [group,events]:features) {
        auto& rows=output[group];
        for (const auto& event:events) rows.push_back({event.has_timestamp,event.has_duration,
            {event.timestamp.sec,event.timestamp.nsec},{event.duration.sec,event.duration.nsec},event.values,event.label});
    }
    return output;
}
template<class Features> void append(Features& target,const Features& extra) {
    for (const auto& [group,events]:extra) target[group].insert(target[group].end(),events.begin(),events.end());
}
mir_chordino_ports::ChromaSettings native_chroma_settings(const rt::Settings&);
rt::MethodDescription description(const Entry&,const rt::Settings&);
std::unique_ptr<rt::Processor> make_pipeline(Operation,const rt::Settings&,Fourier);
std::unique_ptr<rt::Processor> make_silvet_stage(Operation,const rt::Settings&,Fourier);
std::unique_ptr<rt::Processor> make_chordino_stage(Operation,const rt::Settings&);
std::vector<rt::PortDescription> stage_inputs(Operation);
std::vector<rt::PortDescription> stage_outputs(Operation,const rt::Settings&);
}
