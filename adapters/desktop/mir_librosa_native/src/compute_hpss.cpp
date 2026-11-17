// SPDX-License-Identifier: ISC
#include "bridge.h"
namespace mir_librosa_native::detail {
namespace {
void validate_empty(const source::HpssConfig &c) {
    if (c.harmonic_margin < 1 || c.percussive_margin < 1 || c.power <= 0 || !c.harmonic_kernel || !c.percussive_kernel)
        throw rt::SourceError("ParameterError", "Invalid source HPSS configuration");
}
template <class T> source::Matrix<T> real_mask(const source::Matrix<std::complex<T>> &matrix) {
    source::Matrix<T> result;
    result.reserve(matrix.size());
    for (const auto &row : matrix) {
        std::vector<T> values;
        for (auto value : row)
            values.push_back(value.real());
        result.push_back(std::move(values));
    }
    return result;
}
template <class T>
std::vector<rt::Output> output(const source::HpssResult<T> &result, const source::HpssConfig &config) {
    if (config.mask && !std::isfinite(config.power))
        return {matrix_output("harmonic", result.harmonic_boolean_mask),
                matrix_output("percussive", result.percussive_boolean_mask)};
    return {matrix_output("harmonic", result.harmonic), matrix_output("percussive", result.percussive)};
}
template <class T>
std::vector<rt::Output> output(const source::HpssResult<std::complex<T>> &result, const source::HpssConfig &config) {
    if (config.mask && !std::isfinite(config.power))
        return {matrix_output("harmonic", result.harmonic_boolean_mask),
                matrix_output("percussive", result.percussive_boolean_mask)};
    if (config.mask)
        return {matrix_output("harmonic", real_mask(result.harmonic)),
                matrix_output("percussive", real_mask(result.percussive))};
    return {matrix_output("harmonic", result.harmonic), matrix_output("percussive", result.percussive)};
}
template <class T> std::vector<rt::Output> empty(const rt::DenseTensor<T> &input, const source::HpssConfig &c) {
    validate_empty(c);
    if (c.mask && !std::isfinite(c.power))
        return {shaped_output<std::uint8_t>("harmonic", input.shape),
                shaped_output<std::uint8_t>("percussive", input.shape)};
    return {shaped_output<T>("harmonic", input.shape), shaped_output<T>("percussive", input.shape)};
}
template <class T> std::vector<rt::Output> execute(const rt::Settings &settings, const rt::DenseTensor<T> &input) {
    const auto layout = slices(input.shape, 2);
    const auto config = hpss_config(settings);
    if (!layout.count || !layout.rows || !layout.columns)
        return empty(input, config);
    return map_slices(layout, [&](std::size_t index) {
        return output(source::hpss(matrix_slice(input, layout, index), config), config);
    });
}
} // namespace
template <class T> std::vector<rt::Output> real_hpss(const rt::Settings &settings, const rt::DenseTensor<T> &input) {
    return execute(settings, input);
}
template <class T>
std::vector<rt::Output> complex_hpss(const rt::Settings &settings, const rt::DenseTensor<std::complex<T>> &input) {
    const auto config = hpss_config(settings);
    const auto layout = slices(input.shape, 2);
    if ((!layout.count || !layout.rows || !layout.columns) && config.mask) {
        rt::DenseTensor<T> real_input{input.shape, {}};
        return empty(real_input, config);
    }
    return execute(settings, input);
}
template std::vector<rt::Output> real_hpss(const rt::Settings &, const rt::DenseTensor<float> &);
template std::vector<rt::Output> real_hpss(const rt::Settings &, const rt::DenseTensor<double> &);
template std::vector<rt::Output> complex_hpss(const rt::Settings &, const rt::DenseTensor<std::complex<float>> &);
template std::vector<rt::Output> complex_hpss(const rt::Settings &, const rt::DenseTensor<std::complex<double>> &);
} // namespace mir_librosa_native::detail
