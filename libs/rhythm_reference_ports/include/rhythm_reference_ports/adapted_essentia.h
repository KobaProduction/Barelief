// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <rhythm_reference_ports/spectral_onset.h>
#include <rhythm_reference_ports/global_onset.h>
#include <rhythm_reference_ports/erb_filter_bank.h>
#include <rhythm_reference_ports/triangular_spectral_bands.h>
#include <rhythm_reference_ports/pulse_onset_filter.h>
#include <dsp_kernels/recursive_filter.h>
#include <rhythm_reference_ports/pulse_correlation.h>
#include <rhythm_reference_ports/lag_tempo_consensus.h>
#include <rhythm_reference_ports/buffered_band_flux.h>
#include <rhythm_reference_ports/band_tempo_features.h>
#include <rhythm_reference_ports/spectral_band_ratios.h>
#include <rhythm_reference_ports/onset_events.h>
#include <rhythm_reference_ports/comb_period_phase.h>
#include <rhythm_reference_ports/period_phase_ticks.h>
#include <rhythm_reference_ports/lag_observation_pool.h>
#include <rhythm_reference_ports/tick_sequence_refinement.h>
#include <rhythm_reference_ports/lag_tempo_vote.h>
#include <rhythm_reference_ports/frame_silence_policy.h>
#include <dsp_kernels/tempogram.h>
#include <array>

namespace rhythm_reference_ports {
// Physical shared FFT grid; no source-recipe defaults or hidden PCM frontend.
struct AdaptedEssentiaConfig {
    float sample_rate=36000;
    std::size_t fft_size=4096,hop_samples=600;
    float information_low_hz=40,information_high_hz=5000;
    ErbFilterBankConfig erb{36000,80,18000,1,40};
    float mel_low_hz=0,mel_high_hz=4000;
    std::size_t mel_bands=40;
    float frame_rate() const noexcept {return sample_rate/float(hop_samples);}
};
bool valid_adapted_essentia(AdaptedEssentiaConfig) noexcept;
// One frame in, all reusable family features out. Raw (unnormalised) linear
// magnitude + atan2 phase include DC/Nyquist. No Fourier plan is owned here.
// ODFs: complex, RMS, MelFlux, InformationGain. Beat-emphasis remains the
// separate offline ERB-row postprocessor. IG describes input frame minus five;
// trajectory first becomes available at input frame two. Consumers retain those
// event offsets separately from observation/availability, on the SAME cadence.
class PreparedAdaptedEssentiaFeatures {
public:
    static bool storage_bytes(AdaptedEssentiaConfig,std::size_t&) noexcept;
    bool prepare(AdaptedEssentiaConfig={});
    void reset() noexcept;
    bool process(std::span<const float> magnitude,std::span<const float> phase) noexcept;
    std::size_t workspace_bytes() const noexcept;
    std::span<const float> odfs() const noexcept {return ready_?std::span<const float>(odfs_):std::span<const float>{};}
    std::span<const float> erb() const noexcept {return ready_?std::span<const float>(erb_values_):std::span<const float>{};}
    std::span<const float> legacy() const noexcept {return ready_?std::span<const float>(legacy_):std::span<const float>{};}
    std::span<const float> band_power() const noexcept {return ready_?std::span<const float>(band_power_):std::span<const float>{};}
    float hfc() const noexcept {return ready_?legacy_[0]:0;}
    float pulse() const noexcept {return ready_?pulse_value_:0;}
    float trajectory() const noexcept {return ready_?trajectory_value_:0;}
    bool trajectory_available() const noexcept {return ready_ && frames_>=3;}
private:
    bool configure(AdaptedEssentiaConfig);
    bool prepare_mel(AdaptedEssentiaConfig);
    bool prepare_pulse(AdaptedEssentiaConfig);
    bool prepare_trajectory(AdaptedEssentiaConfig);
    bool spectral(std::span<const float>,std::span<const float>) noexcept;
    bool bands(std::span<const float>,std::span<const float>) noexcept;
    bool pulse_frame(std::span<const float>) noexcept;
    bool trajectory_frame(std::span<const float>) noexcept;
    AdaptedEssentiaConfig config_;
    PreparedSpectralOnset complex_,rms_,hfc_;
    PreparedInformationGain information_;
    PreparedPolarNovelty novelty_;
    PreparedErbFilterBank erb_;
    PreparedTriangularSpectralBands mel_,trajectory_bands_;
    dsp_kernels::PreparedSpectralDescriptor mel_flux_;
    dsp_kernels::PreparedSpectralDescriptor pulse_difference_;
    dsp_kernels::PreparedRecursiveFilter pulse_filter_;
    PreparedBufferedBandFlux trajectory_flux_;
    PreparedFrequencyBandEnergy frequency_;
    PreparedBandTempoFeatures scaled_;
    std::array<float,4> odfs_{};
    std::array<float,11> legacy_{};
    std::array<float,8> band_power_{};
    std::vector<float> squared_magnitude_,distances_,erb_values_,mel_values_,trajectory_values_,trajectory_history_;
    std::vector<float> pulse_scaled_,pulse_compressed_;
    std::size_t frames_=0;
    float previous_hfc_=0,pulse_value_=0,trajectory_value_=0;
    bool ready_=false;
};
// Already-extracted [frame][HFC,complex] rows. Standard duration is supplied in
// REAL PCM samples; streaming duration is real observed ODF frames / frame_rate.
class PreparedAdaptedOnsetRate {
public:
    static bool storage_bytes(std::size_t,float,std::size_t&) noexcept;
    bool prepare(std::size_t maximum_frames,float frame_rate);
    bool process(dsp_kernels::FloatMatrixSource,std::size_t frames,bool streaming,
                 std::size_t pcm_samples,float sample_rate) noexcept;
    float rate() const noexcept {return ready_?rate_:0;}
    float duration_seconds() const noexcept {return ready_?duration_:0;}
    std::span<const float> times() const noexcept {return ready_?std::span<const float>(times_).first(count_):std::span<const float>{};}
    std::size_t workspace_bytes() const noexcept;
private:
    static bool read_feature(const void*,std::size_t,std::span<float>) noexcept;
    bool load(dsp_kernels::FloatMatrixSource,std::size_t) noexcept;
    PreparedOnsetEvents events_;
    std::vector<float> hfc_,complex_,times_;
    std::vector<std::uint8_t> decisions_;
    std::size_t frames_=0,count_=0;
    float frame_rate_=0,rate_=0,duration_=0;
    bool ready_=false;
};
// Percival's complete OSS framing/correlation/lag consensus on the supplied
// shared spectral ODF. Window/hop are ODF frames, chosen from seconds by caller.
// Correlation lags are converted to source lag coordinates before its fixed
// Gaussian/classifier; no ODF frames or evidence are synthesized. Histogram
// coordinates are canonical source lags, not current ODF frame ordinals.
class PreparedAdaptedPulseTempo {
public:
    static bool storage_bytes(std::size_t window,float rate,float low,float high,std::size_t&) noexcept;
    bool prepare(std::size_t window,std::size_t hop,float frame_rate,float low=50,float high=210);
    bool process(std::span<const float>) noexcept;
    const LagTempoConsensusResult& result() const noexcept {return result_;}
    std::span<const float> histogram() const noexcept {return consensus_.histogram();}
    std::size_t workspace_bytes() const noexcept;
private:
    dsp_kernels::PreparedTemporalWindow window_;
    PreparedPulseCorrelation correlation_;
    PreparedLagTempoConsensus consensus_;
    LagTempoConsensusResult result_;
    std::vector<float> frame_;
    float lag_scale_=1;
};
struct AdaptedLegacyConfig {
    float sample_rate=36000;
    std::size_t hop_samples=600,features=11,period_window=480,evaluation_hop=12;
    int minimum_bpm=40,maximum_bpm=208;
    std::size_t maximum_ticks=4096,maximum_matches=65536;
};
// Full TempoTap -> per-frame TempoTapTicks -> repeated Pool observations ->
// refinement -> BPM vote. Accepts prepared 11/3/8 feature layouts, never PCM.
class PreparedAdaptedLegacyRhythm {
public:
    static bool storage_bytes(std::size_t maximum_frames,AdaptedLegacyConfig,std::size_t&) noexcept;
    bool prepare(std::size_t maximum_frames,AdaptedLegacyConfig={});
    bool process(dsp_kernels::FloatMatrixSource,std::span<const float> unwindowed_mean_power,std::size_t frames) noexcept;
    std::span<const float> ticks() const noexcept {return ready_?refinement_.ticks():std::span<const float>{};}
    std::span<const float> intervals() const noexcept {return ready_?refinement_.intervals():std::span<const float>{};}
    std::span<const float> bpm_estimates() const noexcept {return ready_?vote_.estimates():std::span<const float>{};}
    float bpm() const noexcept {return ready_?vote_.bpm():0;}
    std::size_t workspace_bytes() const noexcept;
private:
    bool configure(std::size_t,AdaptedLegacyConfig);
    bool track() noexcept;
    void reset() noexcept;
    bool finish(std::size_t) noexcept;
    AdaptedLegacyConfig config_;
    PreparedFeaturePeriodTracker periods_;
    PreparedPeriodPhaseTicks ticks_;
    PreparedLagObservationPool pool_;
    PreparedTickSequenceRefinement refinement_;
    PreparedLagTempoVote vote_;
    PreparedFrameSilencePolicy silence_;
    std::vector<float> features_,candidates_;
    std::size_t maximum_frames_=0,count_=0;
    bool ready_=false;
};
}
