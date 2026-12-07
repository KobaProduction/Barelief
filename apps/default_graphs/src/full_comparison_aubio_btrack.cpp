// SPDX-License-Identifier: AGPL-3.0-or-later
#include "full_comparison_catalog.h"
#include <core_app/numeric_adapted_reference_graphs.h>
#include <array>

namespace full_comparison::detail {
namespace {
constexpr std::array aubio_names{"energy","frequency-content","complex","phase","weighted-phase","modified-kullback-leibler","kullback-leibler","spectral-flux","spectral-difference","old-default"};
constexpr std::array btrack_names{"energy-envelope","energy-difference","spectral-difference","positive-spectral-difference","phase-deviation","complex-difference","positive-complex-difference","frequency-content","frequency-difference","positive-frequency-difference"};
void aubio(Composition& c,const Config& config,aubio_adapted::Config settings,std::size_t i) {
    settings.method=static_cast<rhythm_graph_adapters::preset::AubioDescriptor>(i);
    const auto p=aubio_adapted::append(c.graph,c.frontend,config.frontend,settings,aubio_first_id+aubio_variant_stride*domain::NodeId(i));
    auto m=method("aubio",aubio_names[i],"{\"method\":"+std::to_string(i)+",\"tempo_method\":7,\"context_seconds\":8,\"history_seconds\":8}");
    m.tempo_supported=true;m.confidence_meaning="raw aubio context confidence; not probability";
    m.outputs={value("bpm","bpm",at(p.context,4),"bpm"),value("confidence","confidence",at(p.context,5)),
        events("onsets","onsets",at(p.decision,1),"absolute_samples"),events("beats","beats",at(p.context,6),"absolute_samples")};
    m.outputs[2].gate=at(p.decision,2);m.outputs[3].gate=p.context;
    add(c,std::move(m),{p.magnitude,p.descriptor,p.peak,p.silence,p.decision,p.tempo_magnitude,p.tempo_descriptor,p.tempo_peak,p.tempo_silence,p.context,p.onset_history,p.tempo_history});
}
void btrack(Composition& c,const Config& config,std::size_t i) {
    btrack_adapted::Config settings;settings.method=static_cast<rhythm_graph_adapters::preset::BTrackDescriptor>(i);
    const auto p=btrack_adapted::append(c.graph,c.frontend,config.frontend,settings,domain::NodeId(14000+8*i));
    auto m=method("btrack",btrack_names[i],"{\"method\":"+std::to_string(i)+",\"context_seconds\":6,\"minimum_bpm\":80,\"maximum_bpm\":160}");
    m.tempo_supported=true;m.confidence_meaning="raw cumulative predictor score; not probability";
    m.outputs={value("bpm","bpm",at(p.decision,1),"bpm"),value("confidence","confidence",at(p.decision,3)),
        value("ready","readiness",at(p.decision,8)),events("beats","beats",p.decision,"decision_flag")};
    add(c,std::move(m),{p.onset,p.history,p.grid_snapshot,p.resampled,p.comb,p.decision});
}
aubio_adapted::Config aubio_settings(Composition& composition,const Config& config) noexcept {
    aubio_adapted::Config settings;
    auto& arm=composition.configuration.aubio_acf;
    if(arm==AubioAcfArm::Automatic)
        arm=config.aubio_btrack_pair && aubio_adapted::supports_private_autocorrelation(config.frontend,settings)?
            AubioAcfArm::DueOnly:AubioAcfArm::EveryWindow;
    settings.due_only_autocorrelation=arm==AubioAcfArm::DueOnly;
    settings.progressive_autocorrelation=arm==AubioAcfArm::Progressive;
    return settings;
}
}
void append_aubio_btrack(Composition& c,const Config& config) {
    const auto settings=aubio_settings(c,config);
    for(std::size_t i=0;i<aubio_names.size();++i)aubio(c,config,settings,i);
    for(std::size_t i=0;i<btrack_names.size();++i)btrack(c,config,i);
}
}
