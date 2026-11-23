#pragma once
#include <bdsp_protocol/numeric_control_limits.h>
#include <bdsp_protocol/version_admission.h>
#include <bdsp_protocol/numeric_data_message.h>
#include <signal_contracts/numeric_policy.h>
#include <signal_contracts/oscillator.h>
#include <optional>
namespace bdsp_protocol::numeric_control {
inline constexpr std::uint32_t SchemaVersion = 4;
// CONTROL describes processing storage, not payload bytes. Zero is the Native
// descriptor symbol; fixed encodings1..4 retain the shared DATA symbol IDs.
inline constexpr std::uint8_t NativeDescriptorEncoding = 0;
enum class CodecId { Cbor, Protobuf };
inline constexpr std::uint32_t CborMask = 1, ProtobufMask = 2;
std::optional<CodecId> negotiate(std::uint32_t local_version, std::uint32_t peer_version, std::uint32_t local_mask,
                                 std::uint32_t peer_mask) noexcept;
using Literal = signal_contracts::NumericLiteral;
using ParameterValue = std::variant<Literal, bool, std::string_view>;
struct Parameter {
    std::string_view key;
    ParameterValue value = Literal{std::int64_t{0}};
};
struct EndpointParameters {
    std::span<const Parameter> values;
};
struct TransformParameters {
    std::span<const Parameter> values;
};
struct ConverterParameters { signal_contracts::ConversionPolicy policy; };
struct RouteParameters {
    std::uint16_t outputs=2,selected=0;
    bool open=true;
    std::uint16_t channels_per_stream=1;
};
enum class NumericReduction { MaxAbs, SignedMean, RMS };
enum class ReductionChannels { AllChannels, BothChannels, SelectedChannels };
enum class ReductionRows { WholeValue, LatestHistoryRow };
struct ReductionParameters {
    NumericReduction operation = NumericReduction::MaxAbs;
    ReductionChannels channels = ReductionChannels::AllChannels;
    ReductionRows rows = ReductionRows::WholeValue;
    std::span<const std::uint32_t> selected_channels;
    signal_contracts::PrecisionLoss precision_loss = signal_contracts::PrecisionLoss::RejectInexact;
    signal_contracts::Rounding rounding = signal_contracts::Rounding::NearestTiesEven;
};
struct HistoryParameters { std::uint64_t capacity=0; bool filled_only=false; };
struct GeneratorParameters { std::span<const signal_contracts::OscillatorParameters> oscillators; };
struct ClockParameters { std::uint32_t sample_rate=48000; std::string_view domain="local"; };
enum class MixerMode { WeightedSum, WeightedMean, WeightedRMS, MaxAbsolute };
enum class MixerConsumption { ClockedFifo, SourceAligned };
struct MixerInputWeight { std::uint16_t port=0; double weight=.5; };
struct MixerParameters {
    MixerMode mode=MixerMode::WeightedSum;
    std::span<const MixerInputWeight> weights;
    std::uint32_t fifo_milliseconds=100;
    MixerConsumption consumption=MixerConsumption::ClockedFifo;
};
using Parameters =
    std::variant<EndpointParameters, TransformParameters, ConverterParameters,
                 RouteParameters, ReductionParameters, HistoryParameters, GeneratorParameters, ClockParameters, MixerParameters>;
enum class PortDirection { Input, Output };
struct Port {
    std::uint16_t id = 0;
    PortDirection direction = PortDirection::Input;
    signal_contracts::DataContract contract;
};
struct Node {
    std::int32_t id = -1;
    std::string_view kind;
    Parameters parameters;
    std::span<const Port> inputs, outputs;
    bool enabled = true;
};
struct Edge {
    std::int32_t from=-1,to=-1;
    std::uint16_t output_port=0,input_port=0;
    std::uint8_t conversion=0;
};
enum class ConfigurationRole : std::uint16_t { SampleClock=0, FrequencyGrid=1 };
struct ConfigurationBinding {
    std::int32_t from=-1,to=-1;
    ConfigurationRole output=ConfigurationRole::SampleClock,input=ConfigurationRole::SampleClock;
    bool operator==(const ConfigurationBinding&) const = default;
};
// External envelope editions stay at the transport boundary; wire field IDs remain stable.
inline constexpr std::uint32_t graph_model_version=5, processing_model_version=4;
struct GraphVersions {
    std::uint32_t document=document_version, graph=graph_model_version,
        processing=processing_model_version, control=control_version, data=processing_data_version;
};
inline signal_contracts::Status graph_versions_supported(const GraphVersions& value) noexcept {
    if(value.graph!=graph_model_version || value.processing!=processing_model_version ||
       processing_boundary_version_supported(ProcessingBoundary::Document,value.document)!=signal_contracts::Status::ok ||
       processing_boundary_version_supported(ProcessingBoundary::Control,value.control)!=signal_contracts::Status::ok ||
       processing_boundary_version_supported(ProcessingBoundary::Data,value.data)!=signal_contracts::Status::ok)return signal_contracts::Status::unsupported_version;
    return signal_contracts::Status::ok;
}

struct Graph {
    std::string_view graph_id;
    GraphVersions versions;
    std::span<const Node> nodes;
    std::span<const Edge> edges;
    signal_contracts::Ratio execution_interval{1,120};
    std::span<const ConfigurationBinding> configuration_bindings;
};
enum class CommandId { Capabilities, State, Prepare, Apply, SetParameters, Start, Stop, Persist, Release };
struct Command {
    CommandId id = CommandId::State;
    std::optional<Graph> graph;
    std::optional<Parameters> parameters;
    std::string_view graph_id;
    std::uint64_t token = 0, graph_revision = 0;
    std::int32_t node = -1;
    bool enabled = true;
};
struct Resources {
    std::uint64_t plan = 0, payload = 0, scratch = 0, stack = 0, peak = 0;
};
// Each row is one actual configured combination, never a Cartesian inventory.
struct CapabilityRow {
    Node combination;
    std::string_view kernel, backend;
    signal_contracts::ValueDomain values = signal_contracts::ValueDomain::FiniteOnly;
    Resources resources;
};
struct Capabilities {
    std::uint32_t control_version = SchemaVersion, data_version = numeric_data::PayloadVersion, codec_mask = 3;
    std::span<const CapabilityRow> rows;
    Resources maximum;
};
enum class Error { None, Conflict, Validation, Unsupported, Limits, Busy, Expired, Foreign, Internal };
enum class Lifecycle { Empty, Prepared, Stopped, Running };
enum class DiagnosticReason : std::uint8_t {
    None=0, FftSize=1, SampleRate=2, SpectrumLayout=3, SpectrumRepresentation=4,
    WindowFunction=5, CoherentGain=6, PowerGain=7, Frontend=8, Resampler=9,
    GainCount=10, GainValue=11, ProfileEncoding=12
};
struct Diagnostic {
    std::optional<std::int32_t> node;
    std::optional<std::uint16_t> port;
    std::optional<std::uint64_t> edge;
    std::string_view parameter;
    DiagnosticReason reason=DiagnosticReason::None;
};
struct State {
    Lifecycle lifecycle = Lifecycle::Empty;
    bool run_intent = false;
    std::uint64_t revision = 0, token = 0;
    std::optional<Graph> applied;
    Resources resources;
};
struct Reply {
    CommandId command = CommandId::State;
    Error error = Error::None;
    Diagnostic diagnostic;
    State state;
    std::optional<Capabilities> capabilities;
};
// Explicit extension namespace only; tags1024..32767. High mandatory bit refuses.
struct Extension {
    std::uint32_t tag = 0;
    std::span<const std::uint8_t> bytes;
};
struct Message {
    std::uint32_t schema_version = SchemaVersion;
    std::uint64_t client = 0, session = 0, epoch = 0, request = 0, expected_revision = 0;
    std::variant<Command, Reply> body = Command{};
    std::span<const Extension> extensions;
};
// All variable fields borrowed; decoded views refer only to caller destination arena.
// Constructing the graph model and admitting it for execution are caller responsibilities.
// Structural transport validation only. The canonical domain resolver and actual
// capability admission remain mandatory in the cold adapter before preparation.
// Success also reports canonical decode arena and aggregate text footprints.
Result validate(const Message &, const Limits &) noexcept;
} // namespace bdsp_protocol::numeric_control
