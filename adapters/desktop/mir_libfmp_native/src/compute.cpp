// SPDX-License-Identifier: MIT
#include "bridge.h"
namespace mir_libfmp_native::detail {
namespace source = mir_libfmp_ports;
namespace {
std::optional<std::size_t> filter_length(const rt::Settings &s) {
    const auto *value = rt::find_setting(s, "filt_len");
    if (!value || std::holds_alternative<rt::None>(*value))
        return {};
    if (const auto *boolean = std::get_if<bool>(value))
        return *boolean ? 1 : 0;
    std::int64_t result = 0;
    if (!rt::signed_integer(*value, result))
        throw rt::SourceError("TypeError", "Source filter length requires integer or None");
    if (result < 0)
        throw rt::SourceError("ValueError", "Source filter length must be nonnegative");
    return static_cast<std::size_t>(result);
}
std::optional<std::string> norm(const rt::Settings &settings) {
    const auto *value = rt::find_setting(settings, "norm_sim");
    if (value && std::holds_alternative<rt::None>(*value))
        return {};
    const auto result = text(settings, "norm_sim", "1");
    if (result != "1" && result != "2" && result != "max" && result != "z")
        throw rt::SourceError("AssertionError", "Unsupported source normalization");
    return result;
}
void evaluation(std::vector<rt::Output> &output, std::string_view name, const source::Evaluation &value) {
    const auto prefix = std::string(name);
    // Pinned compute_eval_measures initializes Python integer zeros and only
    // assigns NumPy floating ratios in the positive-TP branch.
    const auto ratio = [&](double number) -> rt::Value {
        if (value.true_positive <= 0)
            return std::int64_t(0);
        return number;
    };
    output.push_back({prefix + "_P", ratio(value.precision), {}});
    output.push_back({prefix + "_R", ratio(value.recall), {}});
    output.push_back({prefix + "_F", ratio(value.f_measure), {}});
    output.push_back({prefix + "_TP", value.true_positive, {}});
    output.push_back({prefix + "_FP", value.false_positive, {}});
    output.push_back({prefix + "_FN", value.false_negative, {}});
}
source::ChordResult chord_pipeline(const rt::Settings &s, std::span<const rt::NamedValue> inputs) {
    const auto length = filter_length(s);
    const auto type = text(s, "filt_type", "mean");
    if (length && type == "median" && *length % 2 == 0)
        throw rt::SourceError("AssertionError", "Source median filter length must be odd");
    if (std::holds_alternative<rt::Float32Tensor>(input(inputs, "X")))
        return source::chord_recognition_all(matrix32(inputs, "X"), matrix(inputs, "ann_matrix"), number(s, "p", .15),
                                             length, type);
    return source::chord_recognition_all(matrix(inputs, "X"), matrix(inputs, "ann_matrix"), number(s, "p", .15), length,
                                         type);
}
std::vector<rt::Output> pipeline(const rt::Settings &s, std::span<const rt::NamedValue> inputs) {
    const auto result = chord_pipeline(s, inputs);
    std::vector<rt::Output> output;
    evaluation(output, "result_Tem", result.template_evaluation);
    evaluation(output, "result_HMM", result.hmm_evaluation);
    output.push_back(matrix_output("chord_Tem", result.template_chords));
    output.push_back(matrix_output("chord_HMM", result.hmm_chords));
    output.push_back(matrix_output("chord_sim", result.similarity));
    return output;
}
source::ViterbiResult decode_source(std::string_view method, std::span<const rt::NamedValue> inputs) {
    const auto transitions = matrix(inputs, "A");
    const auto initial = vector(inputs, "C");
    if (method == "viterbi_log_likelihood")
        return source::viterbi_log_likelihood(transitions, initial, matrix(inputs, "B_O"));
    const auto &observations = std::get<rt::Int64Tensor>(input(inputs, "O"));
    if (observations.shape.size() != 1)
        throw rt::SourceError("ValueError", "Source observations require one axis");
    if (method == "viterbi" && std::holds_alternative<rt::Float32Tensor>(input(inputs, "C")) &&
        std::holds_alternative<rt::Float32Tensor>(input(inputs, "B")))
        return source::viterbi(transitions, vector32(inputs, "C"), matrix32(inputs, "B"), observations.data);
    if (method == "viterbi")
        return source::viterbi(transitions, initial, matrix(inputs, "B"), observations.data);
    return source::viterbi_log(transitions, initial, matrix(inputs, "B"), observations.data);
}
std::vector<rt::Output> decode(std::string_view method, std::span<const rt::NamedValue> inputs) {
    const auto result = decode_source(method, inputs);
    std::vector<rt::Output> output{{"S_opt", rt::Int32Tensor{{result.states.size()}, result.states}, {}}};
    output.push_back(matrix_output(method == "viterbi" ? "D" : "D_log", result.accumulated));
    output.push_back(matrix_output("E", result.predecessors));
    if (method == "viterbi_log_likelihood")
        output.push_back(matrix_output("S_mat", result.state_matrix));
    return output;
}
source::TemplateResult recognize(const rt::Settings &s, std::span<const rt::NamedValue> inputs) {
    if (std::holds_alternative<rt::Float32Tensor>(input(inputs, "X")))
        return source::chord_recognition_template(matrix32(inputs, "X"), norm(s), boolean(s, "nonchord", false));
    return source::chord_recognition_template(matrix(inputs, "X"), norm(s), boolean(s, "nonchord", false));
}
} // namespace
std::vector<rt::Output> compute(std::string_view method, const rt::Settings &s,
                                std::span<const rt::NamedValue> inputs) {
    if (method == "generate_chord_templates")
        return {matrix_output("chord_templates", source::generate_chord_templates(boolean(s, "nonchord", false)))};
    if (method == "get_chord_labels")
        return {
            {"chord_labels", source::get_chord_labels(text(s, "ext_minor", "m"), boolean(s, "nonchord", false)), {}}};
    if (method == "chord_recognition_template") {
        const auto result = recognize(s, inputs);
        return {matrix_output("chord_sim", result.similarity), matrix_output("chord_max", result.maxima)};
    }
    if (method == "chord_recognition_all")
        return pipeline(s, inputs);
    return decode(method, inputs);
}
} // namespace mir_libfmp_native::detail
