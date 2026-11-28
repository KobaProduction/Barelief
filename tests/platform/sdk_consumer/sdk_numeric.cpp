#include <dsp_kernels/dsp.h>
#include <dsp_kernels/spectral_frame_recipe.h>
#include <dsp_kernels/fourier_backend.h>
#include <dsp_kernels/prepared_resampler.h>

#include <cmath>
#include <vector>

#if __has_include(<dataflow_runtime/execution_capability.h>) || __has_include(<graph_core/frame.h>)
#error The standalone SDK consumer received Core include paths
#endif

namespace {
bool check_fft() {
    constexpr auto samples = dsp_kernels::max_fft_samples;
    static_assert(samples == SDK_EXPECTED_FFT);
    dsp_kernels::PreparedRfft fft;
    std::vector<float> input(samples);
    std::vector<float> output(samples + 2);
    input.front() = 1;
    if (!fft.prepare(samples) || !fft.process(input, output)) {
        return false;
    }
    return std::abs(output.front() - 1) < 1e-5f &&
           std::abs(output[samples] - 1) < 1e-5f &&
           !fft.prepare(samples * 2);
}

bool check_reference_profile() {
    dsp_kernels::SpectralFrameRecipeConfig config;
    config.precision = dsp_kernels::NumericalPrecision::DesktopReference;
    config.sample_rate = 8000;
    config.framing.length = 64;
    config.framing.hop_samples = 16;
    dsp_kernels::PreparedSpectralFrameRecipe recipe;
    return recipe.prepare(128, config) == bool(SDK_EXPECTED_DOUBLE);
}
bool check_execution_policy() {
    const auto& factory=dsp_kernels::pocketfft_reference_backend();
    return factory.execution_participants()==1 && factory.execution_any_worker();
}
}

int main() {
    return check_fft() && check_reference_profile() && check_execution_policy() ? 0 : 1;
}
