#pragma once
#include <core_app/numeric_snapshot_extent.h>

namespace librosa_rhythm {
using rhythm_frontend::Port;
enum class AcfEvidence {Auto,Real,ComplexMagnitude};
// Cold composition settings. Frame and lag counts are derived from the actual
// shared profile; the compact observer does not determine this history.
struct Config {
    double history_seconds=12, tempogram_seconds=8;
    std::uint32_t mel_bands=128,lag=1,frequency_maximum=1;
    bool onset_center=false,detrend=false;
    // Auto selects Real for rectified ODF and ComplexMagnitude for signed
    // detrended ODF. The separately published raw ACF remains signed Real.
    AcfEvidence acf_evidence=AcfEvidence::Auto;
    // Mean=0, Median=1, Sum=2. Empty groups select all Mel features.
    std::uint32_t onset_aggregation=0,selected_group=0;
    std::vector<std::vector<std::uint32_t>> groups;
    // Per-frame=0, Mean=1, Median=2. Supplied prior has one entry per ACF lag.
    std::uint32_t tempo_aggregation=1;
    float start_bpm=120,tempo_spread=1,maximum_bpm=320,tightness=100;
    bool trim=true;
    Port log_prior; // Optional explicit ACF log-prior vector; node<0 disables it.
    domain::NumericArray ratio_factors{{.5f,1.f,2.f}};
    // Additional settings use existing public operations and their validators.
    domain::TransformProcessingParameters peak_settings;
    // Optional zero-padding geometry for the signed linear ACF. Window and lag grid are unchanged.
    bool power_of_two_acf=false;
    bool reuse_pulse_windows=false;
};
struct Ports {
    Port mel,log_power,feature_history,filled_frames,refresh;
    Port grouped_odf,envelope,onsets,backtracked_onsets;
    Port acf,raw_acf,acf_window,acf_bpm,tempo_evidence;
    Port fourier_real,fourier_imaginary,fourier_window,fourier_bpm;
    Port tempo,candidate_bpm,candidate_scores,candidate_acf,ratios,beats,local_scores,cumulative_scores,backlinks,pulse;
};
using SnapshotExtent=rhythm_frontend::SnapshotExtent;
// Read synchronously from Ports::refresh. Event indices and output rows use
// origin+i*hop/Fs; key this extent by the refresh frame's complete provenance.
// The processed PCM extent also includes the newest full N-sample window.
bool snapshot_extent(const graph_core::frames::NumericView&,const rhythm_frontend::Profile&,SnapshotExtent&) noexcept;
AcfEvidence selected_acf_evidence(const Config&) noexcept;
// Requires a nonempty Float32 tempo grid strictly below maximum_bpm and no
// selectable lag1. DP capacity covers every admitted lag, independent of history.
bool valid_config(const Config&,const rhythm_frontend::Profile&) noexcept;
Ports endpoints(domain::NodeId first_id=12000) noexcept;
// One bounded latest snapshot per grid refresh. All event indices and score
// rows refer to that snapshot, and may be revised at the next refresh.
// Only explicit shared raw power is consumed. No PCM convenience/STFT path.
// Physical frontend mismatch is rejected before graph mutation; family cadence
// and history may be configured independently of the frontend observer.
// Reserves IDs [first_id,first_id+15].
Ports append(examples::Builder&,const rhythm_frontend::Ports&,const rhythm_frontend::Profile& = {},
             const Config& = {},domain::NodeId first_id=12000);
examples::Builder make(const rhythm_frontend::Profile& = {},const Config& = {},
    std::uint32_t source_rate=48000,std::uint32_t packet_samples=4096);
}
