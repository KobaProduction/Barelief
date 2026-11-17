#include "mir_test_cases.h"
#include <mir_librosa_ports/native.h>
#include <soxr_backend.h>
#include <native_pocketfft_service.h>
#include <cmath>
#include <complex>
#include <iostream>
#include <numbers>
#include <stdexcept>
namespace {
void require(bool value, const char *message) {
    if (!value)
        throw std::runtime_error(message);
}
void source_silence(const mir_librosa_ports::FourierService &service) {
    mir_librosa_ports::YinConfig c;
    c.fourier = service;
    c.fmin = 80;
    c.fmax = 1000;
    c.frame_length = 1024;
    c.hop_length = 256;
    const auto f0 = mir_librosa_ports::yin(std::span<const double>(std::vector<double>(11025)), c);
    require(f0.size() == 44, "source centered frame count");
    for (double v : f0)
        require(v == 22050. / 22, "source YIN zero-energy global-min period");
    mir_librosa_ports::PyinConfig p;
    p.fourier = service;
    p.fmin = 80;
    p.fmax = 1000;
    p.frame_length = 1024;
    p.hop_length = 256;
    const auto result = mir_librosa_ports::pyin(std::span<const double>(std::vector<double>(11025)), p);
    require(result.voiced.size() == 44, "source pyin output length");
    for (std::size_t k = 0; k < 44; ++k)
        require(!result.voiced[k] && result.voiced_probability[k] == 0 && std::isnan(result.f0[k]),
                "source silence unvoiced category and NaN mask");
}
void expect_pyin_geometry_rejection(const mir_librosa_ports::PyinConfig &config) {
    try {
        (void)mir_librosa_ports::pyin(std::span<const float>{}, config);
    } catch (const std::invalid_argument &error) {
        const std::string_view reason(error.what());
        require(reason.find("pitch grid") != std::string_view::npos ||
                    reason.find("transition width") != std::string_view::npos,
                "source pYIN geometry rejects before framing or FFT");
        return;
    }
    throw std::runtime_error("source pYIN accepted an unrepresentable grid or transition");
}
void pyin_geometry_guards() {
    mir_librosa_ports::PyinConfig config;
    config.fmin = 80;
    config.fmax = 1000;
    config.frame_length = 1024;
    config.hop_length = 256;
    config.resolution = 1e-6;
    expect_pyin_geometry_rejection(config);
    config.resolution = 1e-100;
    expect_pyin_geometry_rejection(config);
    config.resolution = .1;
    config.max_transition_rate = 1e20;
    expect_pyin_geometry_rejection(config);
}
void hp_masks() {
    mir_librosa_ports::HpssConfig c;
    c.mask = true;
    c.harmonic_kernel = 2;
    c.percussive_kernel = 4;
    const auto h = mir_librosa_ports::hpss(mir_librosa_ports::Matrix<double>(4, std::vector<double>(5)), c);
    for (const auto &row : h.harmonic)
        for (double v : row)
            require(v == .5, "HPSS source split_zeros");
    c.power = std::numeric_limits<double>::infinity();
    const auto b = mir_librosa_ports::hpss(mir_librosa_ports::Matrix<double>(4, std::vector<double>(5)), c);
    require(b.harmonic_boolean_mask.size() == 4 && !b.harmonic_boolean_mask[0][0],
            "infinite power produces exact boolean masks");
}
void hpss_even_footprint() {
    mir_librosa_ports::HpssConfig config;
    config.harmonic_kernel = 2;
    config.percussive_kernel = 1;
    config.mask = true;
    const auto masks = mir_librosa_ports::hpss(mir_librosa_ports::Matrix<double>{{1, 2, 8}}, config);
    require(masks.harmonic[0][1] == .5 && masks.percussive[0][1] == .5,
            "HPSS even footprint chooses the upper order statistic");
}
void source_frontend(const mir_librosa_ports::FourierService &service) {
    mir_librosa_ports::StftConfig c;
    c.fourier = service;
    c.frame_length = 51;
    c.hop_length = 13;
    std::vector<double> y(300);
    for (std::size_t k = 0; k < y.size(); ++k)
        y[k] = std::sin(2 * std::numbers::pi * static_cast<double>(k) / 17);
    const auto spectrum = mir_librosa_ports::stft(std::span<const double>(y), c);
    require(spectrum.size() == 26 && spectrum.front().size() == 24, "odd N source frequency/time shape");
    const auto reconstructed = mir_librosa_ports::istft(spectrum, c, y.size());
    for (std::size_t k = 0; k < y.size(); ++k)
        require(std::abs(y[k] - reconstructed[k]) < 1e-12, "STFT/ISTFT source overlap normalization");
}
void empty_centered_stft(const mir_librosa_ports::FourierService &service) {
    mir_librosa_ports::StftConfig config;
    config.fourier = service;
    config.frame_length = 8;
    config.hop_length = 2;
    config.window.coefficients = {1, 1, 1, 1};
    config.window.coefficients_float32 = true;
    config.win_length = 4;
    const auto transformed = mir_librosa_ports::stft(std::span<const float>{}, config);
    require(transformed.size() == 5 && transformed[0].size() == 1, "centered even empty source STFT frame");
    for (const auto &row : transformed)
        require(row[0] == std::complex<float>{}, "empty constant-padded source STFT is zero");
}
void cqt_execution(const mir_librosa_ports::FourierService &service) {
    std::vector<double> y(4097);
    for (std::size_t k = 0; k < y.size(); ++k)
        y[k] = .2 * std::sin(2 * std::numbers::pi * 440 * static_cast<double>(k) / 22050);
    mir_librosa_ports::CqtConfig c;
    c.fourier = service;
    c.resampler = &desktop_resampling::soxr_backend_factory();
    c.fmin = 130.8127826502993;
    c.n_bins = 4 * 36;
    c.bins_per_octave = 36;
    c.hop_length = 256;
    const auto spectrum = mir_librosa_ports::cqt(std::span<const double>(y), c);
    require(spectrum.size() == 144 && spectrum.front().size() == 17, "complete native CQT octave and resampling path");
    for (const auto &row : spectrum)
        for (auto v : row)
            require(std::isfinite(std::abs(v)), "native CQT finite execution");
}
} // namespace
int main(int argc, char** argv) {
    return mir_test_cases::run(argc, argv, {
        {"--yin-pyin-and-admission", [] { const auto service=mir_fourier::make_pocketfft_native_service(1<<20); source_silence(service); pyin_geometry_guards(); }},
        {"--hpss-boundary-and-mask", [] { hp_masks(); hpss_even_footprint(); }},
        {"--stft-and-window", [] { const auto service=mir_fourier::make_pocketfft_native_service(1<<20); source_frontend(service); empty_centered_stft(service); }},
        {"--cqt-with-prepared-resampling", [] { const auto service=mir_fourier::make_pocketfft_native_service(1<<20); cqt_execution(service); }}
    });
}
