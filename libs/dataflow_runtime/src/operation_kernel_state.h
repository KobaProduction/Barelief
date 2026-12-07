#pragma once
#include <domain/numeric/array_math.h>
#include <domain/numeric/array_concat.h>
#include "music_execution.h"
#include "prepared_node.h"
#include "tempo_evidence_execution.h"
#include "streaming_rhythm_publication.h"
#include "rhythm_accent_source.h"
#include <dsp_kernels/dsp.h>
#include <dsp_kernels/musical_features.h>
#include <dsp_kernels/frequency_profile.h>
#include <dsp_kernels/rhythm.h>
#include <dsp_kernels/onset_strength.h>
#include <dsp_kernels/spectral_descriptors.h>
#include <dsp_kernels/mel_filter_bank.h>
#include <dsp_kernels/fourier_backend.h>
#include <dsp_kernels/detail/prepared_reference_fourier.h>
#include <dsp_kernels/power_to_db.h>
namespace dataflow_runtime::detail {


struct OperationKernelState {
    std::optional<dsp_kernels::rhythm::Analyzer> rhythm;
    StreamingRhythmSlot streaming_rhythm;
    const dsp_kernels::rhythm::SampleRelativeEnergyPhaseInput* sample_phase=nullptr;
    RhythmAccentSourceSlot rhythm_accents;
    std::optional<PreparedTempoEvidenceOperation> tempo;
    std::optional<dsp_kernels::PreparedOnsetStrength> onset_strength;
    bool onset_features=false,rhythm_peak_amplitudes=false;
    std::vector<float> onset_envelope;
    std::vector<float> onset_history,onset_current;
    std::size_t onset_position=0,onset_filled=0,onset_lag=0;
    std::optional<dsp_kernels::MelFilterBank> mel;
    std::optional<dsp_kernels::PreparedPowerToDb> db;
    bool db_needs_peak=false;
    double rhythm_sample_rate=0;
    std::uint32_t rhythm_window_samples=0;
    std::size_t rhythm_primary_width=0;
    bool rhythm_note_onset=false;
    std::variant<std::monostate,dsp_kernels::FFT,dsp_kernels::PreparedRfft,dsp_kernels::PreparedSpectrumProjection,
        dsp_kernels::BroadbandFeatures,dsp_kernels::NoteSalience,dsp_kernels::MusicalSpectrogram,dsp_kernels::SpectralQuantizer,dsp_kernels::PreparedFrequencyNormalizer,dsp_kernels::PreparedSpectralDescriptor,dsp_kernels::PreparedFourierBackend,dsp_kernels::detail::PreparedReferenceFourier> operation;
    std::vector<float> fourier_input;
    std::vector<float> input,output;
    std::vector<float> imaginary;
    std::vector<float> factors;
    std::vector<double> factors64,precise_input,precise_output;
    std::vector<std::uint8_t> factor_ready,factor_initial_ready;
    std::vector<std::array<std::size_t,2>> factor_actual;
    std::array<std::size_t,2> product_actual{1,1};
    std::size_t frame_input=0,trigger_input=0,binary_left_input=0;
    std::size_t fourier_size=0;
    domain::ArrayConcatAxis concat_axis=domain::ArrayConcatAxis::First;
    std::uint32_t note_first_midi=21;
    domain::ArrayMathOperation array_operation=domain::ArrayMathOperation::Multiply;
    bool product_pending=false,product_triggered=false,clamp_floor=false;
    FrameStamp product_stamp{};
    std::vector<char> data_stream;std::size_t stream_size=0;
    std::vector<float> note_power;
    dsp_kernels::PreparedSpectrumScaling spectrum_scaling;
    dsp_kernels::SpectrumProjectionOptions polar_options;
    dsp_kernels::SpectrumProjectionGeometry polar_geometry;
    bool polar_includes_dc=false;
    std::array<std::array<std::vector<std::byte>,2>,2> pair_coordinates;
    std::array<std::array<std::size_t,2>,2> pair_actual{};
    dsp_kernels::PreparedSpectrumPower spectrum_power;
    double minimum=0,bin_hz=1;
    std::array<FrameStamp,2> stamps{};
    std::array<bool,2> pending{};
    std::vector<std::uint8_t> quantized8;std::vector<std::uint16_t> quantized16;
};
signal_contracts::Status prepare_numeric_operation(OperationKernelState&,PlanNode&,const domain::ResolvedProcessingNode&,const NumericRuntimeProfile&);
bool select_fourier_backend(const domain::ResolvedProcessingNode&,const NumericRuntimeProfile&,
    const dsp_kernels::FourierBackendFactory*&) noexcept;
signal_contracts::Status prepare_signal_operation(OperationKernelState&,PlanNode&,const domain::ResolvedProcessingNode&,const NumericRuntimeProfile&);
signal_contracts::Status prepare_signal_features(OperationKernelState&,PlanNode&,State&,const domain::ResolvedProcessingNode&);
signal_contracts::Status prepare_music_operation(OperationKernelState&,PlanNode&,State&,const domain::ResolvedProcessingNode&);
signal_contracts::Status prepare_rhythm(OperationKernelState&,const domain::ResolvedProcessingNode&,const NumericRuntimeProfile&);
bool rhythm_resources(const domain::ResolvedProcessingNode&,domain::ProcessingResources&,const NumericRuntimeProfile&) noexcept;
signal_contracts::Status prepare_rhythm_features(OperationKernelState&,const domain::ResolvedProcessingNode&);
bool onset_strength_resources(const domain::ResolvedProcessingNode&,domain::ProcessingResources&) noexcept;
signal_contracts::Status prepare_onset_strength(OperationKernelState&,const domain::ResolvedProcessingNode&);
signal_contracts::Status prepare_spectral_descriptor(OperationKernelState&,const domain::ResolvedProcessingNode&);
bool spectral_frontend_resources(const domain::ResolvedProcessingNode&,domain::ProcessingResources&) noexcept;
signal_contracts::Status prepare_spectral_frontend(OperationKernelState&,State&,const domain::ResolvedProcessingNode&);
signal_contracts::Status execute_spectral_frontend(OperationKernelState&,const PlanNode&,State&,const signal_contracts::DataFrameView&,const signal_contracts::FrameLimits&) noexcept;
signal_contracts::Status execute_onset_strength(OperationKernelState&,const PlanNode&,State&,const signal_contracts::DataFrameView&,const signal_contracts::FrameLimits&) noexcept;
signal_contracts::Status execute_rhythm(OperationKernelState&,const PlanNode&,State&,const signal_contracts::DataFrameView&,const signal_contracts::FrameLimits&) noexcept;
signal_contracts::Status execute_rhythm_features(OperationKernelState&,const PlanNode&,State&,const signal_contracts::DataFrameView&) noexcept;
signal_contracts::Status accept_array_product(OperationKernelState&,const PlanNode&,State&,std::size_t,const signal_contracts::DataFrameView&,const signal_contracts::FrameLimits&) noexcept;
signal_contracts::Status execute_musical_spectrogram(OperationKernelState&,const PlanNode&,State&,const signal_contracts::DataFrameView&) noexcept;
signal_contracts::Status process_prepared_operation(OperationKernelState&,bool discontinuity) noexcept;
std::string_view operation_text(const domain::ResolvedProcessingNode&,std::string_view) noexcept;
}
