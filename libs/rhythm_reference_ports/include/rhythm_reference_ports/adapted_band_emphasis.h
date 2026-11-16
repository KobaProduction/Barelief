// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <dsp_kernels/numeric_rows.h>
#include <dsp_kernels/spectral_autocorrelation.h>
#include <rhythm_reference_ports/causal_average.h>
#include <cstddef>
#include <span>
#include <vector>

namespace rhythm_reference_ports {
struct AdaptedBandEmphasisConfig {
    float frame_rate=44100.f/512.f;
    std::size_t bands=40;
};
// Offline post-processing of explicit [frame][ERB band] onset rows.
// The preceding complex-distance and gammatone projection are independent
// operations. No PCM framing, Fourier, or filter-bank settings are inferred.
// Retains the source's forward 17-sample smoothing and appended tail in ACF.
// Source reserve/copy undefined behavior is replaced with a sized sort buffer.
class PreparedAdaptedBandEmphasis {
public:
    // Dynamic owned/cold-preparation upper bound; excludes this object.
    static bool storage_bytes(std::size_t maximum_frames,AdaptedBandEmphasisConfig,std::size_t& bytes,const dsp_kernels::FourierBackendFactory* =nullptr) noexcept;
    std::size_t workspace_bytes() const noexcept;
    bool prepare(std::size_t maximum_frames,AdaptedBandEmphasisConfig={},const dsp_kernels::FourierBackendFactory* =nullptr);
    bool process(dsp_kernels::FloatMatrixSource,std::size_t frames,
                 std::span<float> output) noexcept;
    std::span<const float> band_weights() const noexcept {return weights_;}
private:
    bool configure(std::size_t,AdaptedBandEmphasisConfig,const dsp_kernels::FourierBackendFactory*);
    void allocate();
    void set_geometry(std::size_t,AdaptedBandEmphasisConfig,std::size_t) noexcept;
    bool read(dsp_kernels::FloatMatrixSource,std::size_t) noexcept;
    bool normalize(std::span<float>,std::size_t) noexcept;
    bool threshold(std::span<float>,std::size_t) noexcept;
    bool weight(std::size_t,std::size_t) noexcept;
    bool comb_weight(float&) noexcept;
    float select_weights() noexcept;
    bool combine(std::size_t,std::span<float>) noexcept;
    AdaptedBandEmphasisConfig config_;
    PreparedCausalAverage average_;
    dsp_kernels::PreparedVariableAutocorrelation correlation_;
    std::size_t maximum_frames_=0,stride_=0,maximum_period_=0;
    std::vector<float> rows_,row_,acf_,rayleigh_,comb_,weights_,sorted_,result_;
};
}
