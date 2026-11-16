// SPDX-License-Identifier: AGPL-3.0-or-later
#include "full_comparison_catalog.h"
#include <core_app/numeric_madmom_unified_graph.h>
#include <array>

namespace full_comparison::detail {
namespace {
Method base(std::string name) {return method("madmom",std::move(name),"{\"history_seconds\":10,\"minimum_history_seconds\":1,\"spectral_phase_step\":3.1415927410125732}");}
void decoder(Composition& c,std::string name,Port source,Port snapshot) {
    auto m=base(std::move(name));m.outputs={events("beats","beats",source,"snapshot_seconds",snapshot)};add(c,std::move(m),{source});
}
void tempos(Composition& c,const madmom_unified::Ports& p) {
    auto comb=base("comb-tempo");comb.tempo_supported=true;
    comb.outputs={value("bpm","bpm",p.comb_tempo,"bpm")};comb.outputs[0].scalar_index=0;comb.outputs[0].snapshot=p.snapshot;add(c,std::move(comb),{p.comb_tempo});
    auto acf=base("acf-tempo");acf.tempo_supported=true;
    acf.outputs={value("bpm","bpm",p.acf_tempo,"bpm")};acf.outputs[0].scalar_index=0;acf.outputs[0].snapshot=p.snapshot;add(c,std::move(acf),{p.acf_tempo});
}
}
void append_madmom(Composition& c,const Config& config) {
    const auto p=madmom_unified::append(c.graph,c.frontend,config.frontend,{},20000);
    auto flux=base("superflux");add(c,std::move(flux),{p.bands,p.log_bands,p.superflux,p.history,p.snapshot});
    auto peaks=base("activation-peaks");peaks.outputs={events("onsets","onsets",p.activation_peaks,"snapshot_frames",p.snapshot)};
    add(c,std::move(peaks),{p.activation_peaks});
    decoder(c,"fixed",p.fixed,p.snapshot);decoder(c,"local",p.local,p.snapshot);decoder(c,"crf",p.crf,p.snapshot);
    tempos(c,p);
    constexpr std::array names{"high-frequency-content","squared-difference","positive-difference","maximum-difference","phase-masked-difference","modified-kullback-leibler","phase-deviation","weighted-phase-deviation","normalized-weighted-phase-deviation","complex-difference","rectified-complex-difference","aligned-difference"};
    for(std::size_t i=0;i<p.spectral_novelty.size();++i){auto m=base(names[i]);add(c,std::move(m),{p.spectral_novelty[i]});}
}
}
