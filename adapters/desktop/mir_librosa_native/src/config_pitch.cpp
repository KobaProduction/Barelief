// SPDX-License-Identifier: ISC
#include "config.h"
namespace mir_librosa_native::detail {
namespace {
void framing(source::Framing &c, const rt::Settings &s, const source::FourierService &fourier,
             std::string_view length) {
    c.fourier = fourier;
    c.frame_length = size(s, length, 2048);
    c.hop_length = optional_size(s, "hop_length", {});
    c.center = boolean(s, "center", true);
    c.pad_mode = text(s, "pad_mode", "constant");
}
void pyin_probabilities(source::PyinConfig &c, const rt::Settings &s) {
    c.n_thresholds = size(s, "n_thresholds", 100);
    c.boltzmann_parameter = number(s, "boltzmann_parameter", 2);
    c.no_trough_prob = number(s, "no_trough_prob", .01);
    c.switch_prob = number(s, "switch_prob", .01);
    if (const auto *beta = rt::setting_if<rt::Float64Vector>(s, "beta_parameters")) {
        if (beta->size() != 2)
            throw rt::SourceError("ValueError", "beta_parameters requires two source distribution parameters");
        c.beta_a = (*beta)[0];
        c.beta_b = (*beta)[1];
    } else if (rt::find_setting(s, "beta_parameters"))
        throw rt::SourceError("TypeError", "beta_parameters requires Float64 vector");
}
} // namespace
source::StftConfig frontend(const rt::Settings &s, const source::FourierService &fourier) {
    source::StftConfig c;
    framing(c, s, fourier, "n_fft");
    c.win_length = optional_size(s, "win_length", {});
    c.window = window(s, "window");
    return c;
}
source::YinConfig yin_config(const rt::Settings &s, const source::FourierService &fourier) {
    if (!rt::find_setting(s, "fmin") || !rt::find_setting(s, "fmax"))
        throw rt::SourceError("TypeError", "fmin and fmax are required source arguments");
    source::YinConfig c;
    framing(c, s, fourier, "frame_length");
    c.sr = number(s, "sr", 22050);
    c.fmin = number(s, "fmin", 0);
    c.fmax = number(s, "fmax", 0);
    c.trough_threshold = number(s, "trough_threshold", .1);
    return c;
}
source::PyinConfig pyin_config(const rt::Settings &s, const source::FourierService &fourier) {
    source::PyinConfig c;
    static_cast<source::YinConfig &>(c) = yin_config(s, fourier);
    pyin_probabilities(c, s);
    c.resolution = number(s, "resolution", .1);
    c.max_transition_rate = number(s, "max_transition_rate", 35.92);
    c.fill_na = optional_number(s, "fill_na", std::numeric_limits<double>::quiet_NaN());
    c.transition_min_prob = optional_number(s, "transition_min_prob", 1e-4);
    return c;
}
source::PiptrackConfig piptrack_config(const rt::Settings &s) {
    source::PiptrackConfig c;
    c.sr = number(s, "sr", 22050);
    c.fmin = number(s, "fmin", 150);
    c.fmax = number(s, "fmax", 4000);
    c.threshold = number(s, "threshold", .1);
    c.reference = optional_number(s, "ref", {});
    c.reference_reduction = text(s, "ref_reduction", "max");
    c.n_fft = optional_size(s, "n_fft", 2048);
    return c;
}
} // namespace mir_librosa_native::detail
