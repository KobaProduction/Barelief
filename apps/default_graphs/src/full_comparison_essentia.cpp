// SPDX-License-Identifier: AGPL-3.0-or-later
#include "full_comparison_catalog.h"
#include <core_app/numeric_essentia_adapted_graph.h>
#include <array>

namespace full_comparison::detail {
namespace {
Method base(std::string name) {return method("essentia",std::move(name),"{\"context_seconds\":8,\"pulse_window_seconds\":6,\"legacy_period_seconds\":8,\"diagnostics\":true,\"tempo_helpers\":true}");}
void diagnostic(Composition& c,std::string name,Port source) {add(c,base(std::move(name)),{source});}
void tempo(Composition& c,std::string name,Port source,Port history) {
    auto m=base(std::move(name));m.tempo_supported=true;m.outputs={value("bpm","bpm",source,"bpm")};m.outputs[0].snapshot=history;add(c,std::move(m),{source});
}
void snapshot(Composition& c,std::string name,Port source,Port history,std::string semantic="beats",double offset=0) {
    auto m=base(std::move(name));m.outputs={events(semantic,semantic,source,"snapshot_seconds",history)};
    m.outputs[0].event_offset_seconds=offset;add(c,std::move(m),{source});
}
void summary(Composition& c,std::string name,Port source,Port beats,Port history) {
    auto m=base(std::move(name));m.tempo_supported=true;m.confidence_meaning="raw source beat interval confidence; not probability";
    m.outputs={value("bpm","bpm",source,"bpm"),value("confidence","confidence",at(source,1)),events("beats","beats",beats,"snapshot_seconds",history)};
    m.outputs[0].snapshot=history;m.outputs[1].snapshot=history;
    add(c,std::move(m),{source});
}
void legacy(Composition& c,const essentia_adapted::Ports& p) {
    constexpr std::array names{"legacy-11","legacy-3","legacy-8"};
    for(std::size_t i=0;i<3;++i){auto m=base(names[i]);m.tempo_supported=true;
        m.outputs={value("bpm","bpm",at(p.legacy[i],2),"bpm"),events("beats","beats",p.legacy[i],"snapshot_seconds",p.odfs[0])};
        m.outputs[0].snapshot=p.odfs[0];
        add(c,std::move(m),{p.legacy[i]});}
}
void helpers(Composition& c,const essentia_adapted::Ports& p) {
    auto novelty=base("novelty-tempo-histogram");novelty.tempo_supported=true;
    novelty.outputs={value("bpm","bpm",p.novelty_histogram,"bpm"),events("beats","beats",at(p.novelty_histogram,5),"snapshot_seconds",p.odfs[0])};
    novelty.outputs[0].snapshot=p.odfs[0];add(c,std::move(novelty),{p.novelty_histogram});
    diagnostic(c,"fixed-tempo-candidates",p.fixed_candidates);diagnostic(c,"harmonic-tempo-candidates",p.harmonic_candidates);
    diagnostic(c,"tempo-change-sections",p.tempo_changes);diagnostic(c,"beat-interval-histogram",p.beat_histogram);
    diagnostic(c,"danceability",p.danceability);
}
}
void append_essentia(Composition& c,const Config& config) {
    const auto p=essentia_adapted::append(c.graph,c.frontend,config.frontend,{},21000);
    diagnostic(c,"shared-features",p.features);
    constexpr std::array names{"complex","rms-flux","mel-flux","global-beat-emphasis","global-information-gain"};
    for(std::size_t i=0;i<5;++i){diagnostic(c,std::string("odf-")+names[i],p.odfs[i]);
        snapshot(c,std::string("candidate-")+names[i],p.candidates[i],p.odfs[0],"beats",i==4?-5.*config.frontend.hop_samples/config.frontend.sample_rate:0.);}
    summary(c,"degara",p.degara,p.candidates[0],p.odfs[0]);summary(c,"multifeature",p.multifeature,p.agreement,p.odfs[0]);
    snapshot(c,"agreement",p.agreement,p.odfs[0]);legacy(c,p);
    snapshot(c,"onset-rate-standard",p.onset_rate_standard,p.odfs[0],"onsets");snapshot(c,"onset-rate-streaming",p.onset_rate_streaming,p.odfs[0],"onsets");
    tempo(c,"percival-pulse",p.pulse_tempo,p.odfs[0]);tempo(c,"loop-tempo",p.loop_tempo,p.odfs[0]);
    snapshot(c,"trajectory-superflux",p.trajectory,p.odfs[0],"onsets");
    helpers(c,p);
}
}
