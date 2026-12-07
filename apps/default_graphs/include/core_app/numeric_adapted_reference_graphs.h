// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <core_app/numeric_shared_rhythm_frontend.h>
#include <rhythm_graph_adapters/preset_geometry.h>
#include <optional>

namespace aubio_adapted {
struct Config {
    rhythm_graph_adapters::preset::AubioDescriptor method=rhythm_graph_adapters::preset::AubioDescriptor::FrequencyContent;
    rhythm_graph_adapters::preset::AubioDescriptor tempo_method=rhythm_graph_adapters::preset::AubioDescriptor::SpectralFlux;
    // Absent overrides select the corresponding source recipe, with the
    // whitening frame period replaced by the explicit frontend hop/Fs.
    std::optional<rhythm_graph_adapters::preset::AubioRecipe> onset,tempo;
    double context_seconds=8,history_seconds=8;
    float preferred_bpm=120,context_variance_seconds=.0453f,min_period_seconds=.3f;
    std::size_t picker_pre=1,picker_post=5;
    unsigned tatums_per_beat=4;
    bool due_only_autocorrelation=false; // W480/P12, owned by context sequence
    bool progressive_autocorrelation=false; // Exclusive W480/P12 sliced variant
};
struct Ports {
    rhythm_frontend::Port magnitude,descriptor,peak,silence,decision,tempo_magnitude,tempo_descriptor,tempo_peak,tempo_silence,context;
    rhythm_frontend::Port onset_history,tempo_history;
};
bool supports_private_autocorrelation(const rhythm_frontend::Profile&,const Config&) noexcept;
// Equal complete stages fan out one producer; returned Ports can alias.
// Resolve logical endpoints through Ports instead of assuming private stage IDs.
// IDs[first_id,first_id+15]; context ports0..13 retain the decomposed source
// contract: scheduled,silent,tactus,period_samples,BPM,raw_confidence,beat_sample,
// tatum_sample,tatum_poll,history,ACF,comb,phase_response,scheduled_offsets.
Ports append(examples::Builder&,const rhythm_frontend::Ports&,const rhythm_frontend::Profile& = {},const Config& = {},domain::NodeId first_id=12000);
examples::Builder make(const rhythm_frontend::Profile& = {},const Config& = {},std::uint32_t source_rate=48000,std::uint32_t packet_samples=4096);
NumericExampleGraph example(const rhythm_frontend::Profile& = {},const Config& = {});
}
namespace btrack_adapted {
struct Config {
    rhythm_graph_adapters::preset::BTrackDescriptor method=rhythm_graph_adapters::preset::BTrackDescriptor::PositiveComplexDifference;
    double context_seconds=6;
    float minimum_bpm=80,maximum_bpm=160,preferred_bpm=120,alpha=.9f,tightness=5;
    bool tempo_update_receipt=false;
};
struct Ports {rhythm_frontend::Port onset,history,grid_snapshot,resampled,comb,decision;};
// Onset ports0/1/2: raw ODF, adjusted predictor ODF, the same prepared adjusted
// value for history ingest. Port order preserves predictor-before-grid updates.
// Generic NumberAccumulator history is borrowed; grid snapshots are owning.
// Decision port4 (full scores) is available only on explicit refresh frames.
// IDs[first_id,first_id+7]. Every frame reaches predictor; expensive ODF-window
// resampling/ACF/comb uses profile.grid_refresh_seconds. Decision holds only a
// completed past observation. No new PCM FFT and no implicit source frontend.
Ports append(examples::Builder&,const rhythm_frontend::Ports&,const rhythm_frontend::Profile& = {},const Config& = {},domain::NodeId first_id=13000);
examples::Builder make(const rhythm_frontend::Profile& = {},const Config& = {},std::uint32_t source_rate=48000,std::uint32_t packet_samples=4096);
NumericExampleGraph example(const rhythm_frontend::Profile& = {},const Config& = {});
}
