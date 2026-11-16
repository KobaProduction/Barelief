// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <domain/processing_contracts.h>

namespace rhythm_graph_adapters {
// Shared-front-end adapted operations use explicit sample_rate/fft_size/
// hop_samples, default36000/4096/600. They own no PCM Fourier/window/resampler.
// EssentiaSharedFeatures: raw magnitude0,phase1,unwindowed PCM2 -> complex0,
// RMS1, MelFlux2, InformationGain3, ERB distance bands4, [HFC,complex]5,
// Percival OSS6, trajectory novelty7, Legacy11 features8, eight band powers9,
// trajectory availability UInt64 10, Float64 event offsets seconds [IG,trajectory]
// 11, mean unwindowed PCM power12, real rolling PCM13. maximum_frames sizes
// PCM history as N+(frames-1)*hop: first full frame once, then each new hop.
// Continuing at every actual spectral frame; no overlap is counted twice.
// Integer hop controls PCM snapshot refresh in spectral frames (the builder
// derives it from grid_refresh_seconds). Port13 is available empty/no interval
// between refreshes; only complete selected snapshots materialize the history.
// EssentiaSharedOnsetRate: [frame][HFC,complex]0, rolling PCM1 -> times0,
// rate1,duration2,Float64 snapshot origin3; streaming selects duration rule.
// Explicit reuse form: extracted times0, observed [frame][HFC,complex]1,
// Float64 origin2 with streaming=true formats the same four outputs without
// allocating or executing a second event extraction/fusion/selection kernel.
// EssentiaSharedPulseTempo: OSS0 -> BPM0, canonical lag histogram1, origin2,
// diagnostics3=[uncorrected BPM,octave multiplier,canonical lag,feature0..2].
// Canonical lag units are 1/(44100/128) seconds; histogram/classifier widths
// retain their physical source design. This never resamples/duplicates ODFs.
// EssentiaSharedLegacy: [frame][11/3/8 feature]0, mean-power vector1 -> ticks0,
// intervals1,BPM2,BPM observations3,snapshot origin4.
// EssentiaSharedLoopDecision: rolling PCM0,Percival BPM1,actual OSS history2 ->
// selected rounded BPM0,loop LENGTH fit1,raw BPM2. Real PCM suffix length is
// N+(actual history rows-1)*hop; zero-filled prehistory is never scored.
// EssentiaSharedTrajectory: novelty0 -> latest snapshot events0,origin1.
// EssentiaSharedDanceability: rolling PCM0,actual OSS history1 -> score0,
// UInt64 FluctuationStatus1; this is diagnostic, not a beat detector.
// Snapshots are independent recomputable windows. Local times never imply
// confirmed live events or an availability clock. Caller captures ingress
// availability separately. EssentiaAgreement optionally accepts five finite
// time_offsets_seconds for alignment before selection (out-of-window negative
// events are omitted); raw confidence remains source information-gain scale.
// Independent complete-batch stages, never a second executor or PCM frontend.
// EssentiaOnsetRows: magnitude0/phase1 [frame,1025], method1/5 (complex/RMS);
// method4 consumes explicit log-power rows [frame,40]. Curve0, sample times1, intermediate rows2
// when applicable. Explicit frame_rate=44100/1024 (not transport metadata).
// EssentiaInformationRows: magnitude0 [frame,1025] -> curve0, Float64 times1;
// bins2..232, explicit frame_rate=44100/512. Times are output ODF-grid seconds;
// the source information value retains its five-frame retrospective delay.
// EssentiaNoveltyRows: magnitude0/phase1 -> source PLUS-phase distances0.
// EssentiaErbRows: distances0 -> ERB rows0, center-Hz values1, weights2.
// EssentiaAgreement: five candidate tick vectors0..4 -> ticks0, confidence1,
// selected UInt64 method2, scores3, pairwise information gain4.
// EssentiaCandidateInputs: five ODF vectors0..4 -> unchanged vectors0..4;
// a current-session barrier preserves shared RNG draw order in five separate
// downstream trackers. Each vector has an independent capacity, no kernel state.
// All analytical values Float32, axes indices, fixed source Fs44100/N2048.
// Known PCM Fs and frequency grids must match that source declaration. Explicit
// Hz/index coordinate payloads are validated against k*44100/2048 or k before
// resetting any row state; unknown/index axes never select a different bank.
// Every batch resets row histories; variable row counts retain source EOF.
signal_contracts::Status make_essentia_operation_node(domain::NodeId,std::string_view,
    std::span<const domain::OwnedProcessingContract>,domain::TransformProcessingParameters,
    const signal_contracts::FrameLimits&,std::size_t maximum_owned_metadata,
    domain::ConfiguredProcessingNode&);
}
