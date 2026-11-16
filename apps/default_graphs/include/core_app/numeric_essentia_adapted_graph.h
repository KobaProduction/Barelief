// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <core_app/numeric_shared_rhythm_frontend.h>
#include <array>
namespace essentia_adapted {
struct Options {
    double context_seconds=8,pulse_window_seconds=6,legacy_period_seconds=8;
    bool diagnostics=true,tempo_helpers=true;
};
struct Ports {
    rhythm_frontend::Port features,event_offsets,pcm_snapshot,readiness;
    std::array<rhythm_frontend::Port,5> odfs,candidates;
    rhythm_frontend::Port degara,multifeature,agreement;
    std::array<rhythm_frontend::Port,3> legacy; // 11,3,8 layouts
    rhythm_frontend::Port onset_rate_standard,onset_rate_streaming,pulse_tempo,pulse_diagnostics,loop_tempo,trajectory;
    rhythm_frontend::Port global_information,global_emphasis;
    rhythm_frontend::Port novelty_histogram,fixed_candidates,harmonic_candidates,tempo_changes,beat_histogram,danceability;
};
// Appends the WHOLE existing classical family to the supplied raw shared
// frontend. No PCM FFT/window/resampler is created here. Snapshot outputs use
// local seconds; latest rolling source origin is available on the history axis.
// IDs [first_id,first_id+255] are reserved. Context is seconds, update cadence
// is profile.grid_refresh_seconds; all frame features consume every STFT row.
Ports append(examples::Builder&,const rhythm_frontend::Ports&,const rhythm_frontend::Profile& = {},
             const Options& = {},domain::NodeId first_id=20000);
// Standalone PC graph, one external source id1 (same source as frontend::make).
NumericExampleGraph example(const rhythm_frontend::Profile& = {},const Options& = {});
}
