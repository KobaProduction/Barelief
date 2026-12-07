#pragma once
#include <dsp_kernels/rhythm.h>
#include <dsp_kernels/onset_fusion.h>

namespace dsp_kernels {
inline constexpr unsigned max_controlled_accent_routes=2;
enum class ControlledAccentSourceModel {Disabled,ControlledSignaturesV1};
// Kind/group are caller-declared controlled-source assumptions, not a classifier.
struct ControlledAccentRoute {
    OnsetBand band{0,1};
    rhythm::Kind kind=rhythm::Kind::Unknown;
    std::uint32_t provenance=0,group=0;
    bool operator==(const ControlledAccentRoute&) const=default;
};
struct ControlledAccentConfig {
    unsigned feature_count=64,route_count=0;
    ControlledAccentSourceModel model=ControlledAccentSourceModel::Disabled;
    std::array<ControlledAccentRoute,max_controlled_accent_routes> routes{};
    bool operator==(const ControlledAccentConfig&) const=default;
};
// Existing causal Flux detector; fixed owned output, synchronous borrowed spans.
// Two views of one original group use existing causal onset fusion, preserve
// their route mask and select the minimum contributing original provenance.
// Confirmation t_support is informative content time, not PCM-window cutoff,
// physical readiness or publication. Invalid input/prepare preserves state.
// A post-detector fusion refusal/overflow clears output and requires explicit
// reset/prepare (and the runtime's Gap handling) before another input is accepted.
class PreparedControlledAccents {
public:
    bool prepare(const ControlledAccentConfig&) noexcept;
    void reset() noexcept;
    bool process(std::span<const float>,double t_obs) noexcept;
    bool process(std::span<const std::uint8_t>,double t_obs) noexcept;
    std::span<const rhythm::Accent> output() const noexcept;
    std::span<const std::uint16_t> contributing_routes() const noexcept;
    bool needs_reset() const noexcept {return needs_reset_;}
    const ControlledAccentConfig& config() const noexcept {return config_;}
    bool copy_state_from(const PreparedControlledAccents&) noexcept;
    static std::size_t workspace_bytes() noexcept;
private:
    bool process_features(rhythm::Features,double) noexcept;
    bool publish_direct() noexcept;
    bool publish_fused(double) noexcept;
    bool append_peak(const OnsetPeak&,std::uint16_t,unsigned route) noexcept;
    bool refuse_fusion() noexcept;
    ControlledAccentConfig config_;
    PreparedOnsets onsets_;
    PreparedOnsetFusion fusion_;
    std::array<rhythm::Accent,max_pending_onsets> output_{};
    std::array<std::uint16_t,max_pending_onsets> contributing_{};
    std::size_t count_=0;
    bool prepared_=false,needs_reset_=false;
};
}
