#pragma once
#include <core_app/numeric_shared_rhythm_frontend.h>
#include <array>

namespace madmom_unified {
// All durations describe the actual frontend clock, never the former 200 Hz grid.
struct Config {
    double history_seconds=10,minimum_history_seconds=1;
    float minimum_bpm=40,maximum_bpm=250,crf_minimum_bpm=20,crf_maximum_bpm=240;
    float bands_per_octave=24,minimum_hz=30,maximum_hz=17000;
    float activation_smoothing_seconds=.14f,crf_smoothing_seconds=.09f;
    double histogram_smoothing_seconds=.045,crf_histogram_smoothing_seconds=.035;
    float look_ahead_seconds=10,look_aside=.2f,interval_sigma=.18f,alpha=.79f;
    float peak_threshold=.5f;
    double peak_pre_seconds=.005,peak_post_seconds=.005,phase_mask_seconds=.015;
    std::size_t crf_candidates=5;
    bool spectral_variants=true;
};
struct Ports {
    // history is one time-by-one matrix; snapshot is its scalar-vector view.
    rhythm_frontend::Port bands,log_bands,superflux,history,snapshot,activation_peaks;
    rhythm_frontend::Port fixed,local,crf,comb_tempo,acf_tempo;
    std::array<rhythm_frontend::Port,12> spectral_novelty;
};
// IDs [first_id,first_id+255] are reserved. Outputs of all window methods are
// revisable snapshots: seconds/indices are local to the matching snapshot.
// SpectralNovelty ports1..4 and decoder ports expose the existing diagnostics.
Ports append(examples::Builder&,const rhythm_frontend::Ports&,const rhythm_frontend::Profile& = {},
             const Config& = {},domain::NodeId first_id=20000);
examples::Builder make(const rhythm_frontend::Profile& = {},const Config& = {},
                       std::uint32_t source_rate=48000,std::uint32_t packet_samples=4096);
NumericExampleGraph example(const rhythm_frontend::Profile& = {},const Config& = {});
}
