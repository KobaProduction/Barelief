// SPDX-License-Identifier: AGPL-3.0-or-later
#include "full_comparison_catalog.h"
#include <core_app/numeric_librosa_rhythm.h>
#include <sstream>
#include <iomanip>

namespace full_comparison::detail {
namespace {
std::string settings(const librosa_rhythm::Config& c) {
    std::ostringstream out;out<<std::setprecision(17)<<std::boolalpha;
    out<<"{\"history_seconds\":"<<c.history_seconds<<",\"tempogram_seconds\":"<<c.tempogram_seconds<<",\"mel_bands\":"<<c.mel_bands
       <<",\"detrend\":"<<c.detrend<<",\"onset_center\":"<<c.onset_center<<",\"lag\":"<<c.lag<<",\"frequency_maximum\":"<<c.frequency_maximum
       <<",\"onset_aggregation\":"<<c.onset_aggregation<<",\"tempo_aggregation\":"<<c.tempo_aggregation<<",\"selected_group\":"<<c.selected_group
       <<",\"start_bpm\":"<<c.start_bpm<<",\"tempo_spread\":"<<c.tempo_spread<<",\"maximum_bpm\":"<<c.maximum_bpm<<",\"tightness\":"<<c.tightness
       <<",\"trim\":"<<c.trim<<",\"selected_acf_evidence\":"<<int(librosa_rhythm::selected_acf_evidence(c))
       <<",\"acf_fft_length\":\""<<(c.power_of_two_acf?"power_of_two":"smooth235")<<"\""
       <<",\"reuse_complete_windows\":"<<c.reuse_pulse_windows<<"}";
    return out.str();
}
Method base(std::string name,const librosa_rhythm::Config& config) {return method("librosa",std::move(name),settings(config));}
void tracking(Composition& c,const librosa_rhythm::Ports& p,const librosa_rhythm::Config& config) {
    auto dp=base("dynamic-beat-path",config);dp.tempo_supported=true;
    dp.outputs={value("bpm","bpm",p.tempo,"bpm"),events("beats","beats",p.beats,"snapshot_mask",p.refresh)};
    dp.outputs[0].snapshot=p.refresh;
    if(config.tempo_aggregation==0)dp.outputs[0].scalar_index=-2;
    add(c,std::move(dp),{p.beats,p.local_scores,p.cumulative_scores,p.backlinks});
    auto pulse=base("predominant-local-pulse",config);add(c,std::move(pulse),{p.pulse});
}
}
void append_librosa(Composition& c,const Config& config) {
    const auto p=librosa_rhythm::append(c.graph,c.frontend,config.frontend,config.librosa,12000);
    c.ready_tempogram=p.fourier_real.node;
    auto onset=base("onset-strength-peaks",config.librosa);onset.outputs={events("onsets","onsets",p.onsets,"snapshot_frames",p.refresh)};
    add(c,std::move(onset),{p.mel,p.log_power,p.feature_history,p.grouped_odf,p.envelope,p.onsets});
    auto backtrack=base("onset-backtrack",config.librosa);backtrack.outputs={events("onsets","onsets",p.backtracked_onsets,"snapshot_frames",p.refresh)};
    add(c,std::move(backtrack),{p.backtracked_onsets});
    auto tempo=base("acf-tempo",config.librosa);tempo.tempo_supported=true;tempo.outputs={value("bpm","bpm",p.tempo,"bpm")};
    tempo.outputs[0].snapshot=p.refresh;
    if(config.librosa.tempo_aggregation==0)tempo.outputs[0].scalar_index=-2;
    add(c,std::move(tempo),{p.acf,p.raw_acf,p.acf_window,p.acf_bpm,p.tempo_evidence,p.tempo,p.candidate_bpm,p.candidate_scores,p.candidate_acf,p.ratios});
    auto fourier=base("fourier-tempogram",config.librosa);add(c,std::move(fourier),{p.fourier_real,p.fourier_imaginary,p.fourier_window,p.fourier_bpm});
    tracking(c,p,config.librosa);
}
}
