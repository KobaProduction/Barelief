#pragma once
#include <dsp_kernels/rhythm_timing.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace dsp_kernels::rhythm::detail {struct TemporalState;struct Engine;void bind_temporal(Engine&) noexcept;}
namespace dsp_kernels {
inline constexpr std::size_t max_onset_features=4096, max_onset_channels=8;
inline constexpr std::size_t onset_noise_frames=64;
struct OnsetBand {
    unsigned first=0, count=0;
    bool operator==(const OnsetBand&) const=default;
};
struct OnsetConfig {
    unsigned feature_count=64, channel_count=0;
    // Zero channels selects the complete declared feature vector. Ranges are
    // explicit feature indices, not inferred instruments or independent votes.
    std::array<OnsetBand,max_onset_channels> channels{};
    float contrast_floor=.08f,noise_multiplier=3,min_positive_mass=8.f/255.f;
    double refractory_s=.085;
    // For ordered tonal bins, count only growth at strict current local maxima
    // toward seed eligibility. Flux, contrast and published peak mass stay full-band.
    bool local_peak_seed=false;
    bool operator==(const OnsetConfig&) const=default;
};
struct OnsetPeak {
    double t_obs=0;
    std::optional<double> t_ready;
    float strength=0,positive_mass=0;
    std::optional<double> t_support;
};
struct OnsetObservation {
    float flux=0,contrast=0,threshold=0,mean_level=0;
    unsigned above_unit_values=0;
    std::optional<OnsetPeak> peak;
    std::optional<double> pending_t_obs; // Earliest possible future confirmation.
};
// Causal positive spectral flux on linear nonnegative amplitudes. Float input
// retains headroom above one; UInt8 is explicitly scaled by 1/255. Strength is
// a bounded contrast, never a calibrated probability or an instrument label.
// A peak is delivered on its first falling frame, with its original time and
// the current readiness time. A plateau keeps its earliest maximum.
// Fixed storage, no allocation in prepare/process/reset. Invalid operations
// preserve state and output. A source discontinuity requires an explicit reset.
// Analytics/noise/strength are Float32; event/readiness times remain Double.
// An unrepresentable Float32 reduction/threshold is rejected before detection.
class PreparedOnsets {
public:
    bool prepare(const OnsetConfig& config) noexcept;
    void reset() noexcept;
    bool process(std::span<const float> values,double t_obs,std::optional<double> t_ready) noexcept;
    bool process(std::span<const std::uint8_t> values,double t_obs,std::optional<double> t_ready) noexcept;
    std::span<const OnsetObservation> output() const noexcept;
    const OnsetConfig& config() const noexcept {return config_;}
    static std::size_t workspace_bytes() noexcept;
private:
    friend struct rhythm::detail::TemporalState;
    friend void rhythm::detail::bind_temporal(rhythm::detail::Engine&) noexcept;
    struct Input {
        std::span<const float> floats;
        std::span<const std::uint8_t> bytes;
        std::size_t size() const noexcept;
        float value(std::size_t index) const noexcept;
    };
    enum class PreviousMassGate : std::uint8_t {NotSubfloor,ContrastFailed,ContrastPassed};
    struct Channel {
        std::array<float,onset_noise_frames> noise{};
        unsigned noise_count=0, noise_write=0;
        float previous_contrast=0;
        PreviousMassGate previous_mass_gate=PreviousMassGate::NotSubfloor;
        std::optional<OnsetPeak> pending;
        std::optional<double> last_event;
        void remember_contrast(float contrast) noexcept;
    };
    struct Measurement {
        OnsetObservation observation;
        float positive_mass=0,seed_mass=0;
        rhythm::Lineage contrast,timing;
    };
    bool valid_input(const Input& input,double observed,std::optional<double> ready) const noexcept;
    bool process_input(const Input& input,double observed,std::optional<double> ready) noexcept;
    OnsetBand band(unsigned channel) const noexcept;
    bool measure(OnsetBand range,Measurement&) const noexcept;
    bool measure_channel(unsigned,Measurement&) const noexcept;
    void publish_measurements(std::span<const Measurement>,double,std::optional<double>) noexcept;
    bool measure_input(const Input&,std::span<Measurement>) noexcept;
    void detect(unsigned channel,OnsetObservation& value,const Measurement&,double observed,std::optional<double> ready) noexcept;
    void confirm_peak(unsigned channel,OnsetObservation&,double observed,std::optional<double> ready) noexcept;
    void confirm_lineage(unsigned channel,const Measurement&,rhythm::Lineage& proof) noexcept;
    rhythm::Lineage contrast_lineage(unsigned channel) const noexcept;
    void publish_lineage(unsigned channel,const Measurement&,bool seed,bool check_mass_gate) noexcept;
    rhythm::detail::LineageContext* temporal_=nullptr;
    std::span<rhythm::Lineage> lineage_;
    OnsetConfig config_;
    std::array<float,max_onset_features> previous_{};
    std::array<float,max_onset_features> current_{},differences_{};
    std::array<Channel,max_onset_channels> channels_{};
    std::array<OnsetObservation,max_onset_channels> output_{};
    unsigned channel_count_=0;
    std::optional<double> last_time_;
};
}
