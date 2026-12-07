#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace application::editor_numeric {
using NumericLiteral = std::variant<std::int64_t,std::uint64_t,float,double>;
enum class Quantity { Unspecified, Amplitude, SpectrumMagnitude, MelEnergy, FilledFrameCount, Packet, SpectrumComplex, SpectrumReal, SpectrumImaginary, SpectrumPhase, SpectrumPeakAmplitude, SpectrumPower, SpectrumPsd, SpectrumAmplitudeDb, SpectrumPowerDb, SpectrumPsdDb, BroadbandEnergy, BroadbandPower, BroadbandRms, BroadbandMaximum, SpectralFlux, NoteSalience, SpectrumRmsAmplitude, SpectrumBinPower, SpectrumWindowScaledMagnitude,
    BroadbandBinPowerSum, BroadbandBinPowerMean, BroadbandBinPowerRms, BroadbandBinPowerMaximum, BroadbandBinPowerFlux };
enum class Status { ok, unavailable, invalid_argument, incompatible_contract, buffer_too_small,
                    exhausted, overflow, would_block, disconnected, malformed, unsupported_version };
enum class DType { Int8, UInt8, Int16, UInt16, Int32, UInt32, Int64, UInt64, Float32, Float64 };
struct DTypeDescriptor { DType type; std::uint8_t bytes, alignment; bool signed_value, ieee; };
std::span<const DTypeDescriptor> dtype_descriptors() noexcept;
const DTypeDescriptor* dtype_descriptor(DType) noexcept;
enum class Rank { Scalar, Vector, Matrix };

enum class Semantic { Scalar, PCM, Window, Windowed, SpectrumMagnitude, MelEnergy, History, Numeric };
enum class Axis { None, Sample, Bin, Band, Time, Declared, Component };
enum class NumericUnit { Unspecified, NormalizedAmplitude, RawAmplitude, Frames, Hertz, Seconds, Values, Radians, SquaredAmplitude, SquaredAmplitudePerHertz, Decibels };
enum class StorageEncoding { Native, FixedLittleEndian, FixedBigEndian, PackedSigned24LE, PackedSigned24BE };
enum class BitPlacement { LeastSignificant, MostSignificant };
enum class ChannelLayout { Planar, Interleaved };

enum class Normalization { None, SignedUnit, UnsignedUnit, FloatUnit };
enum class CoordinateMode { None, Regular, ExplicitFloat64LE };
struct Ratio { std::int64_t numerator=0; std::uint64_t denominator=1; bool operator==(const Ratio&) const=default; };
struct ExtentBounds { std::uint64_t minimum=1, maximum=1; bool operator==(const ExtentBounds&) const=default; };
struct ShapeContract { Rank rank=Rank::Scalar; std::array<Axis,2> axes{Axis::None,Axis::None}; std::array<ExtentBounds,2> extents{}; bool operator==(const ShapeContract&) const=default; };
struct RepresentationContract {
    StorageEncoding encoding=StorageEncoding::Native;
    std::uint8_t valid_bits=0;
    BitPlacement placement=BitPlacement::LeastSignificant;
    ChannelLayout layout=ChannelLayout::Planar;
    Normalization normalization=Normalization::None;
    std::size_t alignment=1;
    bool operator==(const RepresentationContract&) const=default;
};
struct AxisCoordinates { CoordinateMode mode=CoordinateMode::None; NumericUnit unit=NumericUnit::Unspecified; Ratio origin{}, step{}; bool operator==(const AxisCoordinates&) const=default; };
struct ClockContract { std::string_view domain; Ratio tick_seconds{1,1}; std::uint32_t sample_rate=0; };
struct NumericContract {
    DType dtype=DType::Float32; ShapeContract shape;
    Semantic semantic=Semantic::Scalar, history_element=Semantic::Numeric;
    Quantity quantity=Quantity::Unspecified; NumericUnit unit=NumericUnit::Unspecified;
    std::span<const std::uint32_t> channel_order;
    RepresentationContract representation;
    std::array<AxisCoordinates,2> coordinates{}; ClockContract clock;
};
struct StructuredContract { std::string_view schema; std::uint32_t version=0; std::string_view encoding; ExtentBounds payload_bytes; };
using DataContract=std::variant<NumericContract,StructuredContract>;

struct FrameLimits { std::size_t max_planes, max_elements, max_payload_bytes, max_metadata_bytes, max_string_bytes, max_coordinate_bytes; };
Status validate_contract(const DataContract&,const FrameLimits&) noexcept;
Status storage_width(const NumericContract&,std::size_t& out) noexcept;
bool same_contract(const DataContract&,const DataContract&) noexcept;

bool same_physical_contract(const DataContract&,const DataContract&) noexcept;


bool same_numeric_storage(const NumericContract&,const NumericContract&) noexcept;

enum class Rounding { TowardZero, NearestTiesEven };
enum class Overflow { Reject, Saturate };
enum class PrecisionLoss { RejectInexact, AllowDeclared };
enum class NonFinite { Reject, ReplaceFinite, ClampFinite };
enum class ScaleMode { Identity, IntegerAffine, DyadicAffine, PcmNormalize, PcmDenormalize, Binary64Affine };
struct Dyadic { NumericLiteral numerator=std::int64_t{0}; std::int16_t exponent2=0; };
struct Scaling { ScaleMode mode=ScaleMode::Identity; Dyadic gain{std::int64_t{1},0}, offset{}; };
struct ConversionPolicy {
    Rounding rounding=Rounding::NearestTiesEven; Overflow overflow=Overflow::Reject;
    PrecisionLoss precision_loss=PrecisionLoss::RejectInexact; NonFinite nonfinite=NonFinite::Reject;
    Scaling scaling;
    NumericLiteral nan_replacement=std::int64_t{0}, negative_inf_replacement=std::int64_t{0}, positive_inf_replacement=std::int64_t{0};
};

inline constexpr std::size_t max_oscillators=128;
struct OscillatorParameters {
    std::uint64_t id=1;
    bool enabled=true;
    double frequency_hz=440, amplitude=.5, phase_radians=0;
    double attack_seconds=0, release_seconds=0;
    bool operator==(const OscillatorParameters&) const = default;
};

enum class ResamplerMode { Bypass, ExistingFir, CompactFir, SpeexDsp, IirExperimental, LinearDiagnostic, SpeexDspQ15 };
struct ResamplerPolicy {ResamplerMode mode;std::string_view id;};
std::span<const ResamplerPolicy> resampler_policies() noexcept;
}

namespace pipeline { class SessionContract; }

namespace application::editor_graph {
struct ProcessingAdmissionLimits;
using NodeId = std::int32_t; // Existing document IDs are preserved, never regenerated.
enum class NodeKind {
    AudioSource,
    SpectrumMerge=2,
    SpectrumGain,
    Mel,
    Spectrogram,
    FFTView,
    MelView,
    SpectrogramView,
    AudioView,
    WLED,
    TestSignal,
    Window,
    WindowFunction,
    BarkWeighting,
    WindowView,
    WindowedView,
    NetworkInput,
    NetworkOutput,
    Splitter,
    Switch,
    Gate,
    ScalarReduce,
    ScalarView,
    WLEDEncode,
    WLEDOutput,
    InputSelector,
    PcmResampler,
    IndexExtract,
    SignalGenerator,
    SampleClock,
    Mixer,
    ChannelComparison,
    MatrixTranspose,
    MatrixWindowFunction,
    MatrixFFT,
    MatrixRow,
    MatrixCenter,
    RFFT,
    SpectrumProjection,
    FrequencyNormalizer,
    BroadbandFeatures,
    NoteSalience,
    SpectralQuantize,
    Fourier,
    RealFourier,
    ComplexPolar,
    Reroute,
    Fs,
    UInt32Constant,
    ArrayLength,
    SampleRate,
    SpectrumAxis, // Reserved ordinal; the public operation is retired.
    SpectrumAmplitude,
    AmplitudePhase,
    WindowGain,
    Number,
    ArrayFill,
    ArrayMultiply,
    MusicalSpectrogram,
    FrequencyStep,
    BroadbandRow,
    NoteSpectrum,
    ArrayConcat,
    PianoView,
    SpectrumPeak,
    ScalarMetricsView,
    ScalarSignedBarView,
    VectorLineView,
    VectorPointView,
    VectorBarView,
    VectorPieView,
    MatrixImageView,
    MatrixSurfaceView,
    AudioLineView,
    AudioPointView,
    AudioBarView,
    AudioPieView,
    AudioImageView,
    AudioSurfaceView,
    NumberAccumulator,
    RhythmAnalyzer,
    RhythmFeatures,
    MatrixAutocorrelation,
    TempoEvidence,
    OnsetStrength,
    PowerToDb,
    SpectralFlux,
    ComplexSpectralDifference,
    PhaseDeviation,
    HighFrequencyContent,
    BeatIntervalHistogram=96,
    HarmonicTempoCandidates,
    TempoChangeSections,
    DetrendedFluctuation,
    FilterMatrixProjection,
    LogCompression,
    VectorNormalize,
    RecursiveFilter,
    DirectCorrelation,
    CurveInterpolation,
    CombFilterBank,
    ValueHistogram,
    InterpolatedPeaks,
    SameConvolution,
    InverseFourier,
    OnsetBacktrack=113,
    TempoEstimate=115,
    DynamicBeatPath=123,
    BeatTrackingSequence=131,
    CrfBeatSequence,
    BeatStateSequence,
    DownbeatStateSequence,
    BarStateSequence,
    GaussianMixtureScore,
    PatternStateSequence,
    BeatFeatureSynchronization=140,
    ModelPredictionSelection,
    TempoProbabilityHistogram,
    PolarNovelty,
    HistogramOnset,
    SpectralWhitening,
    SpectralRmsFlux=147,
    OnsetDescriptor,
    SpectralOnset,
    AdaptivePeakPicker=151,
    OnsetDecision,
    PcmSilence,
    BufferedMaximum,
    CausalAverage,
    BufferedBandFlux,
    ContrastPeakPicker,
    ContrastPeakAccumulator,
    ContextBeatTracker=162,
    ContextBeatSequence,
    PulseTrainScoring=167,
    LagTempoConsensus,
    FourierTempoCandidates=171,
    WeightedTempoHistogram,
    FrameTempoPath,
    InformationGain=177,
    ErbFilterBank=180,
    PeriodPath=182,
    RenewalBeatDecoder,
    BeatAgreement=185,
    BandTempoFeatures=188,
    PeriodPhaseTicks=191,
    HarmonicComb,
    PeriodicPhaseResponse,
    FrameSilencePolicy,
    LagObservationPool,
    TickSequenceRefinement,
    LagTempoVote,
    LoopLengthFit=199,
    SpectralBandRatios=202,
    FrequencyBandEnergy,
    BeatBandSalience=205,
    NormalizedFeatureFusion=214,
    AdaptiveOnsetSelection,
    OnsetEvents,
    BeatIntervalSummary=218,
    ActivationPeakSequence=220,
    SpectralDifferenceSequence,
    SpectralNovelty=224,
    FrameBuffer=227,
    FrameStride,
    FeatureAggregate,
    CompactSpectrogramView,
    ClassicSpectrogramView,
    ReservedArrayReindex,
    TemporalFrameSequence,
    BTrackOnset,
    BTrackHistory,
    BTrackHistoryResample,
    BTrackCombObservation,
    BTrackBeatDecision,
    EssentiaOnsetRows,
    EssentiaInformationRows,
    EssentiaNoveltyRows,
    EssentiaErbRows,
    EssentiaAgreement,
    EssentiaCandidateInputs,
    AbsoluteValue,
    AxisMaximum,
    AxisSum,
    ArrayGather,
    NumericMap,
    OrderedPeaks,
    Clamp,
    LinearExpansion,
    QuantileMask,
    BTrackAdaptiveThreshold,
    BTrackCombResponse,
    EssentiaSharedFeatures,
    EssentiaSharedOnsetRate,
    EssentiaSharedPulseTempo,
    EssentiaSharedLegacy,
    EssentiaSharedLoopDecision,
    EssentiaSharedTrajectory,
    EssentiaSharedDanceability,
    AdaptedBTrackOnset,
    AdaptedBTrackHistory,
    AdaptedBTrackHistoryResample,
    AdaptedBTrackCombObservation,
    AdaptedBTrackBeatDecision,
    EssentiaAdaptedBandNovelty,
    EssentiaAdaptedFixedTempo,
    EssentiaAdaptedNoveltyHistogram,
    EssentiaAdaptedBandEmphasis,
    ActivationPeakMatrix,
    OnsetStrengthSequence,
    OnsetDetection,
    TempoRatios,
    EnvelopeLocalPulse,
    TempoAnalysis,
    AdaptedBeatTrackingSequence,
    AdaptedCrfBeatSequence,
    TempogramSequence,
    OnsetMagnitude,
    ExternalNumericExtension,
};
enum class NodeRole { Source, Processor, Sink, Unknown };
NodeRole node_role(NodeKind) noexcept;
bool is_view(NodeKind) noexcept;
bool is_scalar_view(NodeKind) noexcept;
// Registered kinds; retired enum slots are not reused.
constexpr std::size_t node_kind_count=216;
std::string_view kind_id(NodeKind kind) noexcept;
std::optional<NodeKind> node_kind(std::string_view canonical_id) noexcept;
struct Edge {
    NodeId from = -1, to = -1;
    std::uint16_t output_port = 0, input_port = 0;
    // Dtype-only delivery: 0 exact/reject, 1 nearest/reject overflow,
    // 2 toward-zero/reject overflow, 3 nearest/saturate. No wrap or scaling.
    std::uint8_t conversion = 0;
    bool operator==(const Edge&) const = default;
};
enum class PortDirection { Input, Output };
enum class ParameterClassification { Processing, Presentation, ApplicationAdapter, OpaqueExtension };
enum class ParameterValueKind { Boolean, Integer, Number, String, FrameType, WindowFunction, NumericArray };
struct ConfiguredProcessingNode;
struct NumericParameterBounds {double minimum=0,maximum=0;};
struct ParameterDescriptor {
    std::string_view key;
    ParameterClassification classification=ParameterClassification::Processing;
    ParameterValueKind value_kind=ParameterValueKind::Number;
    double minimum=0, maximum=0, default_number=0;
    std::string_view default_text;
    std::span<const float> default_array{};
};
struct NodeDescriptor {
    NodeKind kind; std::string_view id; NodeRole role;
    bool view=false;
};

std::span<const NodeDescriptor> node_descriptors();
std::span<const ParameterDescriptor> parameter_descriptors(NodeKind);
const ParameterDescriptor* parameter_descriptor(NodeKind,std::string_view key);

class OwnedProcessingContract {
public:
    explicit operator bool() const noexcept {return bool(storage_);}
    editor_numeric::DataContract view() const noexcept;
    std::size_t owned_bytes() const noexcept;
    const pipeline::SessionContract& session_contract() const noexcept;
private:
    struct Storage;
    std::shared_ptr<const Storage> storage_;
    friend struct ContractAccess;
};

editor_numeric::Status own_processing_contract(const editor_numeric::DataContract&,
    const editor_numeric::FrameLimits&, std::size_t, OwnedProcessingContract&);
struct NumericArray { std::vector<float> values; bool operator==(const NumericArray&) const = default; };
using ProcessingParameterValue = std::variant<editor_numeric::NumericLiteral, bool, std::string, NumericArray>;
using PortId = std::uint16_t;
inline constexpr std::uint16_t min_route_outputs=2,max_route_outputs=8,max_route_channels=32;
inline constexpr std::size_t max_variadic_inputs=128;
inline constexpr std::uint32_t min_sample_clock_rate=8000,max_sample_clock_rate=192000;
inline constexpr std::uint32_t min_mixer_fifo_ms=1,max_mixer_fifo_ms=1000;
// Existing endpoints retain their numeric identity. Names are descriptor metadata.
inline constexpr PortId processing_input = 0, processing_output = 0,
    history_output = 0, filled_count_output = 1;
inline constexpr PortId note_first_input=65525, note_first_output=3;
inline constexpr PortId frequency_step_input=65526;
inline constexpr PortId power_gain_output=65527, power_gain_input=65528;
inline constexpr PortId coherent_gain_output=65529, coherent_gain_input=65530, input_sample_rate_input=65531, target_sample_rate_input=65532, window_size_input=65533, sample_rate_output=65534;
bool has_sample_rate_output(std::string_view kind) noexcept;
inline constexpr PortId window_coefficients_input=65523;
inline constexpr PortId hop_samples_input=65522;
inline constexpr PortId spectrum_first_bin_input=65524;
inline constexpr PortId wled_peak_hz_input=1, wled_magnitude_input=2;
inline constexpr PortId rhythm_pcm_energy_input=1;

struct ProcessingPort;
struct ConfiguredProcessingNode;
std::span<const ProcessingPort> data_inputs(const ConfiguredProcessingNode&) noexcept;
std::span<const ProcessingPort> data_outputs(const ConfiguredProcessingNode&) noexcept;
std::string_view numeric_parameter_key(std::string_view kind,PortId input) noexcept;
bool auxiliary_observer_input(std::string_view kind,PortId input) noexcept;

struct ProcessingPort {
    PortId id = 0;
    PortDirection direction = PortDirection::Input;
    OwnedProcessingContract contract;
};
struct ProcessingParameter { std::string key; ProcessingParameterValue value; };
struct EndpointProcessingParameters { std::vector<ProcessingParameter> values; };
struct TransformProcessingParameters { std::vector<ProcessingParameter> values; };
struct ConverterProcessingParameters { editor_numeric::ConversionPolicy policy; };
struct RouteProcessingParameters { std::uint16_t outputs = min_route_outputs, selected = 0; bool open = true; std::uint16_t channels_per_stream = 1; };
enum class NumericReduction { MaxAbs, SignedMean, RMS };
enum class ReductionChannels { AllChannels, BothChannels, SelectedChannels };
enum class ReductionRows { WholeValue, LatestHistoryRow };
struct ReduceProcessingParameters {
    NumericReduction operation = NumericReduction::MaxAbs;
    ReductionChannels channels = ReductionChannels::AllChannels;
    ReductionRows rows = ReductionRows::WholeValue;
    std::vector<std::uint32_t> selected_channels;
    editor_numeric::PrecisionLoss precision_loss = editor_numeric::PrecisionLoss::RejectInexact;
    editor_numeric::Rounding rounding = editor_numeric::Rounding::NearestTiesEven;
};
struct HistoryProcessingParameters { std::uint64_t capacity = 0; bool filled_only = false; };
struct SignalGeneratorProcessingParameters { std::vector<editor_numeric::OscillatorParameters> oscillators{{}}; bool operator==(const SignalGeneratorProcessingParameters&) const = default; };
struct SampleClockProcessingParameters { std::uint32_t sample_rate=48000; std::string domain="local"; bool operator==(const SampleClockProcessingParameters&) const = default; };
enum class MixerMode { WeightedSum, WeightedMean, WeightedRMS, MaxAbsolute };
constexpr bool mixer_requires_nonnegative_weights(MixerMode mode) noexcept {
    return mode==MixerMode::WeightedMean || mode==MixerMode::WeightedRMS;
}
enum class MixerConsumption { ClockedFifo, SourceAligned };
struct MixerInputWeight { PortId port=0; double weight=.5; bool operator==(const MixerInputWeight&) const = default; };
struct MixerProcessingParameters { MixerMode mode=MixerMode::WeightedSum; std::vector<MixerInputWeight> weights{{0,.5},{1,.5}}; std::uint32_t fifo_milliseconds=100; MixerConsumption consumption=MixerConsumption::ClockedFifo; bool operator==(const MixerProcessingParameters&) const = default; };
using ProcessingParameters = std::variant<EndpointProcessingParameters, TransformProcessingParameters,
    ConverterProcessingParameters, RouteProcessingParameters, ReduceProcessingParameters, HistoryProcessingParameters, SignalGeneratorProcessingParameters, SampleClockProcessingParameters, MixerProcessingParameters>;
struct ConfiguredProcessingNode {
    NodeId id = -1;
    std::string kind; // existing kind_id; explicit new "Converter"
    ProcessingParameters parameters = EndpointProcessingParameters{};
    std::vector<ProcessingPort> inputs, outputs;
    bool enabled = true;
    NodeId clock_node=-1; // Configuration dependency, never a numeric edge.
};
enum class ProcessingOperation { Source, Sink, Transform, Converter, Splitter, Switch, Gate, Reduce, History, WLEDEncoder, InputSelector, Extract, Mixer, Clock, ChannelComparison, MatrixTranspose, MatrixWindowFunction, MatrixFFT, MatrixRow, MatrixCenter, MusicTransform, Fourier, ComplexPolar, Metadata, Axis, ArrayFill, ArrayProduct, ArrayConcat, SpectrumPeak, MatrixAutocorrelation, TempoEvidence, NumericExtension };
constexpr bool numeric_constant_kind(std::string_view kind) noexcept {return kind=="Fs" || kind=="UInt32Constant" || kind=="Number";}
struct ResolvedProcessingNode {
    NodeId id = -1;
    std::string_view kind;
    NodeRole role = NodeRole::Unknown;
    ProcessingOperation operation = ProcessingOperation::Transform;
    std::span<const ProcessingPort> inputs, outputs;
    const ProcessingParameters* parameters = nullptr;
    bool enabled = true;
};

struct ProcessingVersions {
    std::uint32_t graph=5, processing=4;
};
enum class ConfigurationRole : std::uint16_t { SampleClock = 0, FrequencyGrid = 1 };
struct ConfigurationBinding {
    NodeId from=-1, to=-1;
    ConfigurationRole output=ConfigurationRole::SampleClock, input=ConfigurationRole::SampleClock;
    bool operator==(const ConfigurationBinding&) const = default;
};
struct NumericProcessingGraph {
    std::string graph_id;
    ProcessingVersions versions;
    std::vector<ConfiguredProcessingNode> nodes;
    std::vector<Edge> edges;
    // Analysis deadlines in physical signal time, independent of presentation.
    editor_numeric::Ratio execution_interval{1,120};
    std::vector<ConfigurationBinding> configuration_bindings;
};
bool valid_execution_interval(editor_numeric::Ratio) noexcept;
editor_numeric::Status attach_numeric_parameter_ports(ConfiguredProcessingNode&,
    const ProcessingAdmissionLimits&);
using ProcessingParameterView = std::variant<editor_numeric::NumericLiteral, bool, std::string_view, std::span<const float>>;
struct ProcessingAdmissionLimits {
    std::size_t max_nodes, max_edges, max_ports_per_node, max_parameters_per_node,
        max_text_bytes, max_owned_metadata_bytes;
    editor_numeric::FrameLimits frame;
};
enum class ProcessingError { None, UnsupportedVersion, Limit, InvalidNode, UnknownKind,
    InvalidParameters, InvalidPort, InvalidContract, IncompatiblePorts, MultipleInputs,
    MissingEndpoint, Cycle, UnsupportedCombination, ResourceLimit, InsufficientWorkspace, PreparationValueUnavailable, PreparationTypeMismatch, FrontendMismatch, PreparationValueInvalid, PreparationValueOutOfRange };
enum class ProcessingReason : std::uint8_t {
    None=0, FftSize=1, SampleRate=2, SpectrumLayout=3, SpectrumRepresentation=4,
    WindowFunction=5, CoherentGain=6, PowerGain=7, Frontend=8, Resampler=9,
    GainCount=10, GainValue=11, ProfileEncoding=12
};

struct ProcessingDiagnostic {
    ProcessingError error = ProcessingError::None;
    NodeId node = -1;
    PortId port = 0;
    std::optional<std::size_t> edge{};
    ProcessingReason reason=ProcessingReason::None;
    // Local producers use immutable static parameter keys; asynchronous adapters copy them.
    std::string_view parameter{};
    explicit operator bool() const noexcept { return error == ProcessingError::None; }
};
struct NodeFactorySettings {
    std::uint32_t sample_rate=48000;
    std::uint32_t fft_size=4096;
    std::uint32_t packet_samples=256;
    std::uint32_t history_capacity=400;
};
// Creates an editable node with registered parameters and reusable contract derivation.
// No hardware probing, JSON, UI defaults or graph ancestry participates.
ProcessingDiagnostic make_processing_node(std::string_view kind,NodeId,
    const ProcessingAdmissionLimits&,ConfiguredProcessingNode&,NodeFactorySettings={});
ProcessingDiagnostic make_processing_node(NodeKind,NodeId,
    const ProcessingAdmissionLimits&,ConfiguredProcessingNode&,NodeFactorySettings={});
ProcessingDiagnostic derive_processing_node_contracts(ConfiguredProcessingNode&,
    const ProcessingAdmissionLimits&);
// Assign a declared primary input and derive output contracts atomically.
// PcmResampler materializes this input configuration as input_rate;
// their scalar Fs bindings can override it. A zero input_rate means unavailable,
// while a nonzero rate inconsistent with the declared input is incompatible.
ProcessingDiagnostic configure_processing_input(ConfiguredProcessingNode&,const editor_numeric::DataContract&,
    const ProcessingAdmissionLimits&);
enum class RecursiveFilterInput:PortId {Values=0,InitialState=1};
enum class RecursiveFilterOutput:PortId {Values=0,FinalState=1};
enum class ArrayMathOperation {Multiply,Add,Subtract,Divide};
enum class ArrayTrigger:std::int32_t {Automatic=-1};
enum class BinaryInput:PortId {Left=0,Right=1};
enum class CorrelationInput:PortId {Reference=processing_input,Compared=1,LagCount=window_size_input};
enum class CorrelationOutput:PortId {Values=processing_output};
enum class MatrixCenterMethod : std::uint8_t { Mean = 0, Midrange = 1, ManualOffset = 2 };
std::optional<MatrixCenterMethod> matrix_center_method(double) noexcept;
std::optional<ArrayMathOperation> array_math_operation(std::string_view) noexcept;

editor_numeric::Status processing_versions_supported(const ProcessingVersions&) noexcept;
bool same_processing_parameters(const ProcessingParameters&, const ProcessingParameters&);
bool same_numeric_processing_graph(const NumericProcessingGraph&, const NumericProcessingGraph&);
bool processing_ports_compatible(const ProcessingPort&, const ProcessingPort&);
bool processing_ports_dtype_convertible(const ProcessingPort&, const ProcessingPort&);
bool dtype_conversion_is_exact(editor_numeric::DType,editor_numeric::DType) noexcept;
editor_numeric::ConversionPolicy edge_conversion_policy(std::uint8_t) noexcept;
std::optional<NumericParameterBounds> processing_parameter_numeric_bounds(const ConfiguredProcessingNode&,std::string_view);
ProcessingDiagnostic resolve_processing_node(const ConfiguredProcessingNode&,const ProcessingAdmissionLimits&,ResolvedProcessingNode&);
ProcessingDiagnostic resolve_configuration_bindings(const NumericProcessingGraph&,const ProcessingAdmissionLimits&,NumericProcessingGraph&);
bool presentation_configuration_binding(const NumericProcessingGraph&,const ConfigurationBinding&) noexcept;
void remove_presentation_configuration(NumericProcessingGraph&);
ProcessingDiagnostic derive_numeric_draft_contracts(const NumericProcessingGraph&,const ProcessingAdmissionLimits&,NumericProcessingGraph&, NodeId changed_node=-1);
ProcessingDiagnostic resolve_numeric_parameter_bindings(const NumericProcessingGraph&,const ProcessingAdmissionLimits&,NumericProcessingGraph& evaluated,NumericProcessingGraph& executable, NodeId changed_node=-1);
editor_numeric::Status resolve_processing_parameter(const ResolvedProcessingNode&,std::string_view,ProcessingParameterView&);
editor_numeric::Status array_generator_values(const ConfiguredProcessingNode&,std::span<float>,std::size_t&);
editor_numeric::Status musical_spectrogram_output_contracts(const ConfiguredProcessingNode&,const editor_numeric::NumericContract&,std::array<OwnedProcessingContract,4>&,std::array<std::size_t,4>* sections=nullptr);
bool configuration_input_supported(const ConfiguredProcessingNode&,ConfigurationRole);
bool configuration_output_supported(const ConfiguredProcessingNode&,ConfigurationRole);
bool has_configuration_binding(const NumericProcessingGraph&,NodeId,ConfigurationRole);
}
