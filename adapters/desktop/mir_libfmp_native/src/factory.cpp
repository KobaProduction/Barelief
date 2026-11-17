// SPDX-License-Identifier: MIT
#include <mir_libfmp_native/factory.h>
#include "bridge.h"
#include <array>
namespace mir_libfmp_native {
namespace {
namespace rt = mir_native_runtime;
constexpr std::array methods{
    "generate_chord_templates", "get_chord_labels",     "chord_recognition_template", "viterbi", "viterbi_log",
    "viterbi_log_likelihood",   "chord_recognition_all"};
std::string_view source_method(std::string_view kind) {
    if (!kind.starts_with("mir.libfmp."))
        throw std::invalid_argument("Unknown libfmp operation kind");
    kind.remove_prefix(11);
    if (std::find(methods.begin(), methods.end(), kind) == methods.end())
        throw std::invalid_argument("Unknown libfmp source method");
    return kind;
}
void evaluation_ports(rt::MethodDescription &d) {
    for (const auto *name : {"result_Tem", "result_HMM"}) {
        for (const auto *metric : {"P", "R", "F"})
            d.outputs.push_back({std::string(name) + "_" + metric,
                                 rt::ValueType::Float64,
                                 {rt::ValueType::Int64, rt::ValueType::Float64}});
        for (const auto *metric : {"TP", "FP", "FN"})
            d.outputs.push_back({std::string(name) + "_" + metric, rt::ValueType::Int64});
    }
}
void chord_ports(rt::MethodDescription &d, rt::ValueType real) {
    const auto &method = d.source_name;
    if (method == "generate_chord_templates")
        d.outputs = {{"chord_templates", rt::ValueType::Float64Tensor}};
    else if (method == "get_chord_labels")
        d.outputs = {{"chord_labels", rt::ValueType::Utf8Vector}};
    else if (method == "chord_recognition_template") {
        d.inputs = {{"X", real}};
        d.outputs = {{"chord_sim", rt::ValueType::Float64Tensor}, {"chord_max", rt::ValueType::Int32Tensor}};
    } else {
        d.inputs = {{"X", real}, {"ann_matrix", real}};
        evaluation_ports(d);
        d.outputs.push_back({"chord_Tem", rt::ValueType::Int32Tensor});
        d.outputs.push_back({"chord_HMM", rt::ValueType::Int32Tensor});
        d.outputs.push_back({"chord_sim", rt::ValueType::Float64Tensor});
    }
}
rt::ValueType real_dtype(std::string_view name) {
    if (name == "float32")
        return rt::ValueType::Float32Tensor;
    if (name == "float64")
        return rt::ValueType::Float64Tensor;
    throw rt::SourceError("TypeError", "Unsupported source floating input dtype");
}
void qualify_inputs(std::vector<rt::PortDescription> &ports, const rt::Settings &settings,
                    const std::string &fallback) {
    for (auto &port : ports)
        if (port.name != "O")
            port.type = real_dtype(detail::text(settings, port.name + "_dtype", fallback));
}
class Processor final : public rt::Processor {
    std::string method_;
    rt::Settings settings_;

  public:
    Processor(std::string method, rt::Settings settings) : method_(std::move(method)), settings_(std::move(settings)) {}
    std::vector<rt::Output> process(std::span<const rt::NamedValue> inputs, rt::Event) override {
        try {
            return detail::compute(method_, settings_, inputs);
        } catch (const std::invalid_argument &e) {
            throw rt::SourceError("ValueError", e.what());
        }
    }
    void reset_native() override {
        throw std::logic_error("Stateless source batch method has no native reset API");
    }
};
class Factory final : public rt::Factory {
  public:
    rt::MethodDescription describe(std::string_view kind) const override {
        return detail::description(kind, {});
    }
    rt::MethodDescription describe(std::string_view kind, const rt::Settings &s) const override {
        return detail::description(kind, s);
    }
    std::unique_ptr<rt::Processor> create(std::string_view kind, const rt::Settings &s) const override {
        return std::make_unique<Processor>(std::string(source_method(kind)), s);
    }
};
} // namespace
namespace detail {
namespace {
void decoding_ports(rt::MethodDescription &d, rt::ValueType real) {
    d.inputs = {{"A", real}, {"C", real}, {d.source_name == "viterbi_log_likelihood" ? "B_O" : "B", real}};
    if (d.source_name != "viterbi_log_likelihood")
        d.inputs.push_back({"O", rt::ValueType::Int64Tensor});
    d.outputs = {{"S_opt", rt::ValueType::Int32Tensor},
                 {d.source_name == "viterbi" ? "D" : "D_log", rt::ValueType::Float64Tensor},
                 {"E", rt::ValueType::Int32Tensor}};
    if (d.source_name == "viterbi_log_likelihood")
        d.outputs.push_back({"S_mat", rt::ValueType::Int32Tensor});
}
} // namespace
rt::MethodDescription description(std::string_view kind, const rt::Settings &s) {
    rt::MethodDescription d;
    d.kind = kind;
    d.library = "libfmp";
    d.source_name = source_method(kind);
    d.revision = "ed057ba7f884e0fb267809707b2657ca034359a6";
    const auto precision = text(s, "input_dtype", "float64");
    if (precision != "float32" && precision != "float64")
        throw rt::SourceError("TypeError", "Unsupported native source dtype");
    const auto real = precision == "float32" ? rt::ValueType::Float32Tensor : rt::ValueType::Float64Tensor;
    if (d.source_name.starts_with("viterbi")) {
        decoding_ports(d, real);
    } else
        chord_ports(d, real);
    qualify_inputs(d.inputs, s, precision);
    return d;
}
} // namespace detail
std::shared_ptr<const mir_native_runtime::Factory> make_factory() {
    return std::make_shared<Factory>();
}
std::vector<mir_native_runtime::Registration> registrations() {
    const auto factory = make_factory();
    std::vector<mir_native_runtime::Registration> result;
    for (const auto *method : methods)
        result.push_back({"mir.libfmp." + std::string(method), factory});
    return result;
}
} // namespace mir_libfmp_native
