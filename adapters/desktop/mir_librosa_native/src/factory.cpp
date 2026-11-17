// SPDX-License-Identifier: ISC
#include <mir_librosa_native/factory.h>
#include "bridge.h"
#include <array>
namespace mir_librosa_native {
namespace {
namespace rt = mir_native_runtime;
namespace source = mir_librosa_ports;
constexpr std::array methods{"yin", "pyin", "piptrack", "hpss", "chroma_stft", "chroma_cqt", "chroma_cens", "tonnetz"};
std::string_view source_method(std::string_view kind) {
    if (!kind.starts_with("mir.librosa."))
        throw std::invalid_argument("Unknown librosa operation kind");
    kind.remove_prefix(12);
    if (std::find(methods.begin(), methods.end(), kind) == methods.end())
        throw std::invalid_argument("Unknown librosa source method");
    return kind;
}
struct Dtypes {
    rt::ValueType input, real;
};
Dtypes dtypes(std::string_view method, const rt::Settings &settings) {
    const auto dtype = detail::text(settings, "input_dtype", "float32");
    if (dtype == "float32")
        return {rt::ValueType::Float32Tensor, rt::ValueType::Float32Tensor};
    if (dtype == "float64")
        return {rt::ValueType::Float64Tensor, rt::ValueType::Float64Tensor};
    if (detail::input_name(method, settings) != "y" && dtype == "complex64")
        return {rt::ValueType::Complex32Tensor, rt::ValueType::Float32Tensor};
    if (detail::input_name(method, settings) != "y" && dtype == "complex128")
        return {rt::ValueType::Complex64Tensor, rt::ValueType::Float64Tensor};
    throw rt::SourceError("ParameterError", "Unsupported source input dtype");
}
source::FeatureDtype feature_dtype(rt::ValueType value) {
    if (value == rt::ValueType::Float32Tensor)
        return source::FeatureDtype::Float32;
    if (value == rt::ValueType::Float64Tensor)
        return source::FeatureDtype::Float64;
    if (value == rt::ValueType::Complex32Tensor)
        return source::FeatureDtype::Complex64;
    return source::FeatureDtype::Complex128;
}
rt::ValueType tensor_dtype(source::FeatureDtype value) {
    if (value == source::FeatureDtype::Float32)
        return rt::ValueType::Float32Tensor;
    if (value == source::FeatureDtype::Float64)
        return rt::ValueType::Float64Tensor;
    if (value == source::FeatureDtype::Complex64)
        return rt::ValueType::Complex32Tensor;
    return rt::ValueType::Complex64Tensor;
}
rt::ValueType feature_output(std::string_view method, const rt::Settings &settings, rt::ValueType input) {
    auto kind = feature_dtype(input);
    if (method == "chroma_stft")
        kind = source::stft_feature_dtype(kind, detail::stft_chroma_config(settings));
    else if (method == "chroma_cens")
        kind = source::cens_feature_dtype(kind, detail::cens_config(settings, {}, {}));
    else if (method == "chroma_cqt" || detail::input_name(method, settings) == "y")
        kind = source::cq_feature_dtype(kind, detail::cq_chroma_config(settings, {}, {}));
    if (method == "tonnetz")
        kind = source::tonal_feature_dtype(kind);
    return tensor_dtype(kind);
}
std::vector<rt::PortDescription> outputs(std::string_view method, const rt::Settings &settings, Dtypes dtype) {
    if (method == "yin")
        return {{"f0", rt::ValueType::Float64Tensor}};
    if (method == "pyin")
        return {{"f0", rt::ValueType::Float64Tensor},
                {"voiced_flag", rt::ValueType::BoolTensor},
                {"voiced_probability", rt::ValueType::Float64Tensor}};
    if (method == "piptrack")
        return {{"pitches", dtype.real}, {"magnitudes", dtype.real}};
    if (method == "hpss") {
        const auto config = detail::hpss_config(settings);
        const auto output =
            config.mask ? (!std::isfinite(config.power) ? rt::ValueType::BoolTensor : dtype.real) : dtype.input;
        return {{"harmonic", output}, {"percussive", output}};
    }
    return {{method == "tonnetz" ? "tonnetz" : "chroma", feature_output(method, settings, dtype.input)}};
}
class Processor final : public rt::Processor {
    std::string method_;
    rt::Settings settings_;
    source::FourierService fourier_;
    const dsp_kernels::ResamplerBackendFactory *resampler_;

  public:
    Processor(std::string method, rt::Settings settings, source::FourierService fourier,
              const dsp_kernels::ResamplerBackendFactory *resampler)
        : method_(std::move(method)), settings_(std::move(settings)), fourier_(std::move(fourier)),
          resampler_(resampler) {}
    std::vector<rt::Output> process(std::span<const rt::NamedValue> values, rt::Event) override {
        try {
            const auto &input = values.front().value;
            if (const auto *data = std::get_if<rt::Float32Tensor>(&input))
                return detail::real(method_, settings_, fourier_, resampler_, *data);
            if (const auto *data = std::get_if<rt::Float64Tensor>(&input))
                return detail::real(method_, settings_, fourier_, resampler_, *data);
            if (const auto *data = std::get_if<rt::Complex32Tensor>(&input))
                return detail::real(method_, settings_, fourier_, resampler_, *data);
            return detail::real(method_, settings_, fourier_, resampler_, std::get<rt::Complex64Tensor>(input));
        } catch (const source::WindowError &error) {
            throw rt::SourceError(error.source_class(), error.what());
        } catch (const std::invalid_argument &error) {
            throw rt::SourceError("ParameterError", error.what());
        }
    }
    void reset_native() override {
        throw std::logic_error("Stateless source batch method has no native reset API");
    }
};
class Factory final : public rt::Factory {
    source::FourierService fourier_;
    const dsp_kernels::ResamplerBackendFactory *resampler_;

  public:
    Factory(source::FourierService fourier, const dsp_kernels::ResamplerBackendFactory *resampler)
        : fourier_(std::move(fourier)), resampler_(resampler) {}
    rt::MethodDescription describe(std::string_view kind) const override {
        return detail::description(kind, {});
    }
    rt::MethodDescription describe(std::string_view kind, const rt::Settings &settings) const override {
        return detail::description(kind, settings);
    }
    std::unique_ptr<rt::Processor> create(std::string_view kind, const rt::Settings &settings) const override {
        return std::make_unique<Processor>(std::string(source_method(kind)), settings, fourier_, resampler_);
    }
};
} // namespace
namespace detail {
std::string input_name(std::string_view method, const rt::Settings &settings) {
    const auto name = text(settings, "input_source", method == "hpss" ? "S" : "y");
    if (method == "hpss" && name == "S")
        return name;
    if (method != "hpss" && name == "y")
        return name;
    if ((method == "piptrack" || method == "chroma_stft") && name == "S")
        return name;
    if ((method == "chroma_cqt" || method == "chroma_cens") && name == "C")
        return name;
    if (method == "tonnetz" && name == "chroma")
        return name;
    throw rt::SourceError("TypeError", "Source input is not admitted by this method");
}
rt::MethodDescription description(std::string_view kind, const rt::Settings &settings) {
    const auto method = source_method(kind);
    const auto dtype = dtypes(method, settings);
    rt::MethodDescription result;
    result.kind = kind;
    result.library = "librosa";
    result.revision = "51a1c911c2305eba3411f9f80137d5b09d8f139f";
    result.source_name = method == "hpss" ? "decompose.hpss"
                                          : (method.starts_with("chroma") || method == "tonnetz" ? "feature." : "") +
                                                std::string(method);
    result.inputs = {{input_name(method, settings), dtype.input}};
    result.outputs = outputs(method, settings, dtype);
    return result;
}
} // namespace detail
std::shared_ptr<const mir_native_runtime::Factory> make_factory(mir_librosa_ports::FourierService fourier,
                                                                const dsp_kernels::ResamplerBackendFactory *resampler) {
    if (!fourier)
        throw std::invalid_argument("Explicit native Fourier service is required");
    return std::make_shared<Factory>(std::move(fourier), resampler);
}
std::vector<mir_native_runtime::Registration> registrations(mir_librosa_ports::FourierService fourier,
                                                            const dsp_kernels::ResamplerBackendFactory *resampler) {
    const auto factory = make_factory(std::move(fourier), resampler);
    std::vector<mir_native_runtime::Registration> result;
    for (const auto *method : methods)
        result.push_back({"mir.librosa." + std::string(method), factory});
    return result;
}
} // namespace mir_librosa_native
