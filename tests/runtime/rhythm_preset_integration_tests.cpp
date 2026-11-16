#include <dataflow_runtime/runtime.h>
#include <core_app/numeric_default_graph.h>
#include <dsp_kernels/dsp.h>
#ifdef BARELIEF_TEST_DESKTOP_SPEEX
#include <speex_backend.h>
#endif
#include "../support/test_assertions.h"

#include <algorithm>
#include <cmath>

#define CHECK(expression) test_assertions::require(bool(expression), #expression, __FILE__, __LINE__)

namespace {
using namespace domain;
using namespace signal_contracts;
using namespace dataflow_runtime;

constexpr FrameLimits frames{1, 65536, 1048576, 65536, 1024, 65536};
constexpr ProcessingAdmissionLimits limits{128, 256, 16, 32, 1048576, 4194304, frames};

bool has_measured_profile(const domain::ConfiguredProcessingNode &node) {
    const auto &parameters = std::get<TransformProcessingParameters>(node.parameters).values;
    for (const auto &f : parameters)
        if (f.key == "values") {
            if (const auto *profile = std::get_if<NumericArray>(&f.value))
                return profile->values.size() == 2048 && profile->values[0] > 1;
        }
    return false;
}
struct ResearchTopology {
    unsigned real_fourier = 0, duplicate_rfft = 0;
    bool shared_history = false, combined_96 = false, quantized = false;
    bool no_custom_features = true, existing_broadband = false, existing_notes = false, measured_profile = false;
    void include(const domain::ConfiguredProcessingNode &node) {
        real_fourier += unsigned(node.kind == "RealFourier");
        duplicate_rfft += unsigned(node.kind == "RFFT");
        no_custom_features = no_custom_features && node.kind != "RhythmFeatures" && node.id != 1101;
        if (node.id == 6 && !node.outputs.empty()) {
            const auto c = std::get<NumericContract>(node.outputs[0].contract.view());
            existing_broadband = c.shape.extents[0] == ExtentBounds{48, 48};
        }
        if (node.id == 1006 && !node.outputs.empty()) {
            const auto c = std::get<NumericContract>(node.outputs[0].contract.view());
            existing_notes = c.shape.extents[0] == ExtentBounds{48, 48};
        }
        if (node.id == 7 && !node.outputs.empty()) {
            const auto c = std::get<NumericContract>(node.outputs[0].contract.view());
            combined_96 = c.dtype == DType::Float32 && c.shape.extents[0].maximum == 512 &&
                          c.shape.extents[1] == ExtentBounds{96, 96};
        }
        if (node.id == 1005)
            measured_profile = has_measured_profile(node);
    }
    bool valid() const {
        return real_fourier == 1 && duplicate_rfft == 0 && shared_history && combined_96 && !quantized &&
               no_custom_features && existing_broadband && existing_notes && measured_profile;
    }
};
void example_is_preparable() {
    const auto example = numeric_rhythm_graph();
    ResearchTopology topology;
    for (const auto &node : example.nodes)
        topology.include(node);
    for (const auto &edge : example.edges) {
        if (edge.from == 7 && edge.to == 1102)
            topology.shared_history = true;
        if (edge.from == 1007 && edge.to == 1111)
            topology.quantized = true;
    }
    CHECK(topology.valid());
    std::shared_ptr<const PreparedGraph> plan;
    std::unique_ptr<RuntimeContext> context;
    // The shipped desktop example uses the external SpeexDSP backend.
    // Portable SDK tests retain the same topology with its allowed FIR fallback.
    NumericRuntimeProfile p{limits,
                            {{4194304, 4194304, 4194304, 262144}, 0, 16777216},
                            {65536, 8, 1048576, 1048576, 1048576},
                            {true, true, true}};
    p.music_enabled = true;
    p.experimental_resampling_enabled = true;
#ifdef BARELIEF_TEST_DESKTOP_SPEEX
    p.resampler_backend = &desktop_resampling::speex_backend_factory();
    const auto status = PreparedGraph::prepare_numeric(example, p, plan, context);
    if (status != Status::ok)
        std::fprintf(stderr, "Example preparation status=%u nodes=%zu edges=%zu\n", unsigned(status),
                     example.nodes.size(), example.edges.size());
    CHECK(status == Status::ok);
#else
    auto portable = example;
    for (auto &node : portable.nodes)
        if (node.kind == "PcmResampler") {
            auto &params = std::get<TransformProcessingParameters>(node.parameters).values;
            for (auto &entry : params)
                if (entry.key == "mode")
                    entry.value = std::string{"existing_fir"};
        }
    const auto status = PreparedGraph::prepare_numeric(portable, p, plan, context);
    if constexpr (dsp_kernels::max_fft_samples < 4096) {
        CHECK(status != Status::ok && !plan && !context);
        CHECK(PreparedGraph::prepare_numeric(portable, p, plan, context) == status && !plan && !context);
    } else {
        CHECK(status == Status::ok);
    }
#endif
}
void research_history_contract() {
    const auto research = numeric_music_graph();
    CHECK((research.execution_interval == Ratio{1, 60}));
    bool found_history = false, found_quantizer = false, found_concat = false;
    for (const auto &node : research.nodes) {
        if (node.id == 7) {
            CHECK(node.kind == "Spectrogram" && !node.outputs.empty());
            const auto c = std::get<NumericContract>(node.outputs.front().contract.view());
            CHECK((c.dtype == DType::UInt8 && c.shape.extents[0].maximum == 512 &&
                   c.shape.extents[1] == ExtentBounds{64, 64}));
            found_history = true;
        }
        if (node.id == 33)
            found_quantizer = node.kind == "SpectralQuantize";
        if (node.id == 35)
            found_concat = node.kind == "ArrayConcat";
        CHECK(node.id != 17 && node.id != 34 && node.id != 18);
    }
    CHECK(found_history && found_quantizer && found_concat);
    bool broadband = false, notes = false, quantized = false;
    for (const auto &edge : research.edges) {
        if (edge.from == 31 && edge.to == 35)
            broadband = true;
        if (edge.from == 32 && edge.to == 35)
            notes = true;
        if (edge.from == 35 && edge.to == 33)
            quantized = true;
    }
    CHECK(broadband && notes && quantized);
}
double research_parameter(const domain::ConfiguredProcessingNode &node, std::string_view key) {
    const ResolvedProcessingNode resolved{
        node.id,     node.kind,    NodeRole::Processor, ProcessingOperation::MusicTransform,
        node.inputs, node.outputs, &node.parameters,    node.enabled};
    ProcessingParameterView value;
    CHECK(resolve_processing_parameter(resolved, key, value) == Status::ok);
    const auto *numeric = std::get_if<NumericLiteral>(&value);
    CHECK(numeric);
    return std::visit([](auto v) { return double(v); }, *numeric);
}
void research_window_calibration() {
    const auto graph = numeric_music_graph();
    const auto found = std::find_if(graph.nodes.begin(), graph.nodes.end(),
                                    [](const auto &node) { return node.kind == "NoteSalience"; });
    CHECK(found != graph.nodes.end());
    CHECK(std::abs(research_parameter(*found, "coherent_gain") - 4095. / 2) < 1e-5);
    CHECK(std::abs(research_parameter(*found, "power_bandwidth_hz") - 1.5 * 32768. / 4095) < 1e-6);
}
void research_quantization_scales() {
    for (const auto &graph : {numeric_music_graph(), numeric_startup_graph()}) {
        const auto quantizer = std::find_if(graph.nodes.begin(), graph.nodes.end(),
                                            [](const auto &node) { return node.kind == "SpectralQuantize"; });
        if (quantizer == graph.nodes.end()) {
            const auto history = std::find_if(graph.nodes.begin(), graph.nodes.end(), [](const auto &node) {
                return node.id == 7 && node.kind == "Spectrogram";
            });
            CHECK(history != graph.nodes.end() &&
                  std::get<NumericContract>(history->outputs.front().contract.view()).dtype == DType::Float32);
            CHECK(std::any_of(graph.nodes.begin(), graph.nodes.end(),
                              [](const auto &node) { return node.kind == "RhythmAnalyzer"; }));
            continue;
        }
        const auto expected = graph.execution_interval == Ratio{1, 60} && quantizer->id == 33 ? .5 : 1.;
        CHECK(research_parameter(*quantizer, "min_value") == 0 &&
              research_parameter(*quantizer, "max_value") == expected);
        const auto contract = std::get<NumericContract>(quantizer->outputs.front().contract.view());
        CHECK(contract.dtype == DType::UInt8 && contract.quantity == Quantity::Unspecified &&
              contract.unit == NumericUnit::Values);
    }
}
void explicit_rhythm_rate_binding() {
    auto requested = numeric_startup_graph();
    const auto is_rate = [](const Edge &edge) {
        return edge.from == 332 && edge.to == 1102 && edge.output_port == sample_rate_output &&
               edge.input_port == target_sample_rate_input;
    };
    CHECK(std::any_of(requested.edges.begin(), requested.edges.end(), is_rate));
    for (auto &node : requested.nodes) {
        auto *parameters = std::get_if<TransformProcessingParameters>(&node.parameters);
        if (!parameters)
            continue;
        for (auto &field : parameters->values) {
            if (node.id == 332 && field.key == "output_rate")
                field.value = NumericLiteral{std::uint64_t{36000}};
            if (node.id == 1005 && field.key == "values")
                field.value = NumericArray{};
            if (node.id == 1005 && field.key == "frontend_declared")
                field.value = false;
        }
    }
    NumericProcessingGraph evaluated, executable;
    const auto diagnostic = resolve_numeric_parameter_bindings(requested, limits, evaluated, executable, 332);
    if (!diagnostic)
        std::fprintf(stderr, "changed rhythm Fs: error=%u node=%d port=%u reason=%u parameter=%.*s\n",
                     unsigned(diagnostic.error), diagnostic.node, unsigned(diagnostic.port),
                     unsigned(diagnostic.reason), int(diagnostic.parameter.size()), diagnostic.parameter.data());
    CHECK(diagnostic);
    const auto analyzer =
        std::find_if(evaluated.nodes.begin(), evaluated.nodes.end(), [](const auto &node) { return node.id == 1102; });
    CHECK(analyzer != evaluated.nodes.end() && research_parameter(*analyzer, "sample_rate") == 36000);
    std::erase_if(requested.edges, is_rate);
    // Without the explicit wire, a stale manual Fs is rejected rather than inferred.
    CHECK(!resolve_numeric_parameter_bindings(requested, limits, evaluated, executable, 332));
}
} // namespace

int main() {
    example_is_preparable();
    research_history_contract();
    research_window_calibration();
    research_quantization_scales();
    explicit_rhythm_rate_binding();
}
