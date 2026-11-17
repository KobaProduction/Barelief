// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <mir_silvet_ports/pipeline.h>
#include <cstdint>
#include <optional>
#include <span>

namespace mir_silvet_ports {
class SourceCqt {
    std::unique_ptr<cq::CQSpectrogram> stage_;
public:
    SourceCqt(Pipeline::ProcessingMode,std::shared_ptr<const mir_fourier::NativeFourierService>);
    ~SourceCqt();
    std::vector<std::vector<double>> process(const std::vector<double>&);
    std::vector<std::vector<double>> remaining_output();
};

struct SourceInstrumentSettings {int mode;std::size_t index;};
struct SourceTemplates {
    std::string name;
    std::vector<std::vector<float>> models;
    std::vector<std::vector<std::int32_t>> bounds;
    int polyphony;
    float threshold;
};
SourceTemplates source_templates(SourceInstrumentSettings);

struct SourceEmResult {
    std::vector<float> pitches,estimate;
    std::vector<std::vector<float>> sources;
    std::optional<std::vector<std::vector<float>>> shifts;
};
class SourceEm {
    struct State;
    std::unique_ptr<State> state_;
public:
    SourceEm(SourceInstrumentSettings,bool shifts,std::optional<float> pitch_sparsity,std::optional<float> source_sparsity);
    ~SourceEm();
    SourceEmResult process(std::span<const double>);
};
struct SourceCompressorResult {std::vector<float> samples;float gain;};
class SourceCompressor {
    std::unique_ptr<FlattenDynamics> stage_;
public:
    explicit SourceCompressor(int sample_rate);
    SourceCompressor(const SourceCompressor&);
    static bool storage_bytes(int sample_rate,std::size_t&) noexcept;
    std::size_t owned_bytes() const noexcept;
    ~SourceCompressor();
    SourceCompressorResult process(std::span<const float>);
    // Supply equal input/output extents with disjoint or exact in-place
    // buffers. Gain storage is disjoint from both buffers. Rejection or empty
    // input leaves gain and state untouched. Non-empty gain is pre-packet.
    bool process_into(std::span<const float>,std::span<float>,float& gain) noexcept;
    void reset() noexcept;
    bool copy_state_from(const SourceCompressor&) noexcept;
};
struct SourceWindowResult {std::vector<double> samples,coefficients;};
SourceWindowResult source_window(int type,std::span<const double> samples);
int source_default_window_type() noexcept;
}
