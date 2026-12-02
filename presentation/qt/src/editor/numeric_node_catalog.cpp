#include <application/editor_contracts.h>
#include "core_app/scheme_editor/numeric_editor_model.h"
#include "core_app/scheme_editor/audio_node_model.h"
#include "barelief/ui_text.h"
#include <desktop/editor_project_access.h>
#include <QJsonDocument>
#include <QtNodes/internal/ConnectionIdUtils.hpp>
#include <QJsonArray>
#include <algorithm>
#include <array>
#include <initializer_list>
#include <limits>
#include <numeric>
#include <cmath>
#include <set>
#include <tuple>
#include <type_traits>
#include <QTreeWidget>
#include "numeric_graph_draft.h"
#include <core_app/plot_composition.h>

namespace numeric_editor {
namespace {
struct FixedViewMode { const char* kind; const char* mode; const char* group; bool audio; };
constexpr std::array fixed_view_modes{
    FixedViewMode{"ScalarMetricsView","metrics","Scalar values",false},
    FixedViewMode{"ScalarSignedBarView","signedbar","Scalar values",false},
    FixedViewMode{"VectorLineView","line","Vectors",false},
    FixedViewMode{"VectorPointView","points","Vectors",false},
    FixedViewMode{"VectorBarView","bars","Vectors",false},
    FixedViewMode{"VectorPieView","pie","Vectors",false},
    FixedViewMode{"MatrixImageView","image2d","Matrices",false},
    FixedViewMode{"MatrixSurfaceView","surface3d","Matrices",false},
    FixedViewMode{"AudioLineView","line","Signals",true},
    FixedViewMode{"AudioPointView","points","Signals",true},
    FixedViewMode{"AudioBarView","bars","Signals",true},
    FixedViewMode{"AudioPieView","pie","Signals",true},
    FixedViewMode{"AudioImageView","image2d","Matrices",true},
    FixedViewMode{"AudioSurfaceView","surface3d","Matrices",true},
    FixedViewMode{"CompactSpectrogramView","compact2d","Matrices",true},
    FixedViewMode{"ClassicSpectrogramView","classic2d","Matrices",true}
};
struct CatalogGroup {
    const char* family;
    const char* section;
    const char* subsection;
    std::initializer_list<const char*> kinds;
};
// Keep general operations by purpose and source-specific stages by library.
constexpr CatalogGroup catalog_groups[]{
    {"Audio",nullptr,nullptr,{"AudioSource"}},
    {"Generators",nullptr,nullptr,{"SignalGenerator","TestSignal"}},
    {"Numeric values",nullptr,nullptr,{"Fs","UInt32Constant","Number"}},
    {"Timing",nullptr,nullptr,{"SampleClock"}},
    {"Transport","BDSP",nullptr,{"NetworkInput","NetworkOutput"}},
    {"Transport","WLED",nullptr,{"WLED","WLEDOutput","WLEDEncode"}},
    {"Routing",nullptr,nullptr,{"InputSelector","Switch","Splitter","Gate","Reroute","FrameStride"}},
    {"Accumulation",nullptr,nullptr,{"Window","Spectrogram","NumberAccumulator","FrameBuffer"}},
    {"Numeric operations","Arithmetic",nullptr,
        {"AbsoluteValue","Clamp","NumericMap","LogCompression","VectorNormalize"}},
    {"Numeric operations","Arrays and matrices",nullptr,
        {"ArrayFill","ArrayMultiply","ArrayConcat","ArrayLength","ArrayGather","IndexExtract","MatrixTranspose",
         "MatrixCenter","MatrixRow","AxisMaximum","AxisSum","LinearExpansion","CurveInterpolation"}},
    {"Numeric operations","Statistics",nullptr,
        {"OrderedPeaks","ValueHistogram","InterpolatedPeaks","FeatureAggregate","QuantileMask"}},
    {"Numeric operations","Conversion",nullptr,{"Converter"}},
    {"Signal processing","Windowing",nullptr,{"WindowFunction","MatrixWindowFunction","WindowGain"}},
    {"Signal processing","Resampling and timing",nullptr,
        {"PcmResampler","SampleRate","FrequencyStep","TemporalFrameSequence"}},
    {"Signal processing","Filters and smoothing",nullptr,
        {"RecursiveFilter","SameConvolution","CombFilterBank"}},
    {"Signal processing","Mixing",nullptr,{"Mixer"}},
    {"Signal analysis","Fourier transforms",nullptr,
        {"Fourier","RealFourier","RFFT","MatrixFFT","InverseFourier"}},
    {"Signal analysis","Spectrum and scaling",nullptr,
        {"AmplitudePhase","ComplexPolar","SpectrumMerge","SpectrumGain","SpectrumAmplitude",
         "SpectrumPeak","SpectrumProjection","FrequencyNormalizer","BarkWeighting","Mel","PowerToDb"}},
    {"Signal analysis","Frequency bands",nullptr,
        {"BroadbandRow","BroadbandFeatures","FilterMatrixProjection"}},
    {"Signal analysis","Measurements",nullptr,
        {"ScalarReduce","ChannelComparison","DirectCorrelation","MatrixAutocorrelation","PcmSilence"}},
    {"Musical analysis","Pitch and notes",nullptr,{"NoteSpectrum","NoteSalience","MusicalSpectrogram"}},
    {"Musical analysis","Features",nullptr,{"SpectralQuantize"}},
    {"Rhythm analysis","Onset detection",nullptr,
        {"SpectralFlux","ComplexSpectralDifference","PhaseDeviation","HighFrequencyContent"}},
    {"Rhythm analysis","Tempo and pulse",nullptr,
        {"RhythmFeatures","RhythmAnalyzer","TempoEvidence"}},
    {"Rhythm analysis","aubio","Onset detection",
        {"OnsetMagnitude","OnsetDescriptor","HistogramOnset","AdaptivePeakPicker","OnsetDecision",
         "SpectralWhitening"}},
    {"Rhythm analysis","aubio","Beat tracking",{"ContextBeatTracker","ContextBeatSequence"}},
    {"Rhythm analysis","BTrack","Onset detection",
        {"BTrackOnset","BTrackHistory","BTrackHistoryResample","BTrackAdaptiveThreshold",
         "AdaptedBTrackOnset","AdaptedBTrackHistory","AdaptedBTrackHistoryResample"}},
    {"Rhythm analysis","BTrack","Beat tracking",
        {"BTrackCombResponse","BTrackCombObservation","BTrackBeatDecision","AdaptedBTrackCombObservation",
         "AdaptedBTrackBeatDecision"}},
    {"Rhythm analysis","Essentia","Onset detection",
        {"AdaptiveOnsetSelection","OnsetEvents","PolarNovelty","SpectralOnset","SpectralRmsFlux",
         "BufferedBandFlux","ContrastPeakPicker","ContrastPeakAccumulator","EssentiaOnsetRows",
         "EssentiaSharedOnsetRate"}},
    {"Rhythm analysis","Essentia","Features",
        {"NormalizedFeatureFusion","InformationGain","ErbFilterBank","FrameSilencePolicy",
         "SpectralBandRatios","FrequencyBandEnergy","BeatBandSalience","EssentiaInformationRows",
         "EssentiaNoveltyRows","EssentiaErbRows","EssentiaSharedFeatures","EssentiaAdaptedBandNovelty",
         "EssentiaAdaptedBandEmphasis","DetrendedFluctuation","EssentiaSharedDanceability"}},
    {"Rhythm analysis","Essentia","Filters and smoothing",{"BufferedMaximum","CausalAverage"}},
    {"Rhythm analysis","Essentia","Tempo and pulse",
        {"BandTempoFeatures","HarmonicComb","PeriodicPhaseResponse","LagObservationPool","LagTempoVote",
         "LoopLengthFit","PulseTrainScoring","LagTempoConsensus","FourierTempoCandidates",
         "WeightedTempoHistogram","BeatIntervalHistogram","HarmonicTempoCandidates","TempoChangeSections",
         "EssentiaSharedPulseTempo","EssentiaSharedLoopDecision",
         "EssentiaAdaptedFixedTempo","EssentiaAdaptedNoveltyHistogram",
         "BeatIntervalSummary"}},
    {"Rhythm analysis","Essentia","Beat tracking",
        {"PeriodPath","RenewalBeatDecoder","BeatAgreement","PeriodPhaseTicks","TickSequenceRefinement",
         "FrameTempoPath","EssentiaAgreement","EssentiaCandidateInputs","EssentiaSharedLegacy",
         "EssentiaSharedTrajectory"}},
    {"Rhythm analysis","librosa","Onset detection",
        {"OnsetStrength","OnsetStrengthSequence","OnsetDetection","OnsetBacktrack"}},
    {"Rhythm analysis","librosa","Tempo and pulse",
        {"TempoEstimate","TempoRatios","EnvelopeLocalPulse","TempogramSequence"}},
    {"Rhythm analysis","librosa","Beat tracking",{"DynamicBeatPath"}},
    {"Rhythm analysis","madmom","Onset detection",
        {"SpectralNovelty","ActivationPeakSequence","SpectralDifferenceSequence","ActivationPeakMatrix"}},
    {"Rhythm analysis","madmom","Tempo and pulse",{"TempoAnalysis","TempoProbabilityHistogram"}},
    {"Rhythm analysis","madmom","Beat tracking",
        {"BeatTrackingSequence","CrfBeatSequence","AdaptedBeatTrackingSequence","AdaptedCrfBeatSequence",
         "BeatStateSequence","DownbeatStateSequence","BarStateSequence","BeatFeatureSynchronization"}},
    {"Rhythm analysis","madmom","Models",
        {"GaussianMixtureScore","PatternStateSequence","ModelPredictionSelection"}},
};
QStringList catalog_path(const QString& kind);
}
namespace {
bool apply_fixed_view_descriptor(const QString& kind,presentation::PlotDescriptor& descriptor) {
    const auto fixed=std::find_if(fixed_view_modes.begin(),fixed_view_modes.end(),[&](const auto& item){return kind==item.kind;});
    if(fixed!=fixed_view_modes.end()){
        descriptor.modes={QString::fromLatin1(fixed->mode)};
        descriptor.category_path={"Graphs",fixed->audio?"Audio":"Universal",QString::fromLatin1(fixed->group)};
        descriptor.audio_scales=fixed->audio;
        return true;
    }
    return false;
}
}
namespace {
void apply_legacy_audio_descriptor(const QString& kind,presentation::PlotDescriptor& descriptor) {
    if(QStringList{"FFTView","AudioView","WindowView","WindowedView",
                          "WindowFunctionView","MelView"}.contains(kind)) {
        descriptor.category_path=QStringList{QStringLiteral("Graphs"),QStringLiteral("Audio"),QStringLiteral("Signals")};
        descriptor.audio_scales=true;
    }
}
}
presentation::PlotDescriptor plot_descriptor_for_kind(const QString& kind) {
    presentation::PlotDescriptor descriptor;
    if(apply_fixed_view_descriptor(kind,descriptor))return descriptor;
    if(kind=="PianoView") {
        descriptor.modes=QStringList{QStringLiteral("piano")};
        descriptor.category_path=QStringList{QStringLiteral("Graphs"),QStringLiteral("Audio"),QStringLiteral("Notes")};
        descriptor.audio_scales=true;
    } else if(kind=="ScalarView") {
        descriptor.modes=QStringList{QStringLiteral("metrics"),QStringLiteral("signedbar")};
        descriptor.category_path=QStringList{QStringLiteral("Graphs"),QStringLiteral("Universal"),QStringLiteral("Scalar values")};
    } else if(kind=="SpectrogramView") {
        descriptor.modes=QStringList{QStringLiteral("image2d"),QStringLiteral("surface3d")};
        descriptor.category_path=QStringList{QStringLiteral("Graphs"),QStringLiteral("Universal"),QStringLiteral("Matrices")};
    } else apply_legacy_audio_descriptor(kind,descriptor);
    return descriptor;
}

QTreeWidgetItem* catalog_parent(QTreeWidget* tree,QMap<QString,QTreeWidgetItem*>& groups,const QStringList& path) {
    QTreeWidgetItem* parent=nullptr;
    QString key;
    for(const auto& name:path){
        key+="/"+name;
        if(!groups.contains(key)){
            auto* item=parent?new QTreeWidgetItem(parent):new QTreeWidgetItem(tree);
            const auto caption=ui::text(name.toUtf8().constData());
            item->setText(0,caption);
            item->setToolTip(0,caption);
            item->setData(0,Qt::UserRole+1,name);
            groups[key]=item;
        }
        parent=groups[key];
    }
    return parent;
}
QString research_node_caption(const QString& kind,const QString& name_key,const QString& source_library) {
    auto title=name_key.isEmpty()?kind:ui::text(name_key.toUtf8().constData());
    if(title.contains(QStringLiteral("%1"))) {
        const auto prefix=QStringLiteral("mir.")+source_library+QChar('.');
        const auto method=kind.startsWith(prefix)?kind.sliced(prefix.size()):kind;
        title=title.arg(name_key==QStringLiteral("Aubio pitch (%1)")?method.section(QChar('.'),-1):method);
    }
    if(title.contains(source_library,Qt::CaseInsensitive))return title;
    return title+QStringLiteral(" · ")+source_library;
}
namespace {
void add_catalog_leaf(QTreeWidget* tree,QMap<QString,QTreeWidgetItem*>& groups,
                      const QStringList& path,const QString& kind,const QString& caption) {
    auto* item=new QTreeWidgetItem(catalog_parent(tree,groups,path));
    item->setText(0,caption);
    item->setToolTip(0,caption);
    item->setData(0,Qt::UserRole,kind);
}
void add_research_catalogue(QTreeWidget* tree,QMap<QString,QTreeWidgetItem*>& groups,
                            std::span<const ResearchNodeDescriptor> research) {
    for(const auto& entry:research) {
        if(!entry.default_node)continue;
        const auto group=entry.musical_analysis?QStringLiteral("Musical analysis"):QStringLiteral("Signal processing");
        add_catalog_leaf(tree,groups,{QStringLiteral("Processors"),group,entry.source_library},entry.kind,
                         research_node_caption(entry.kind,entry.display_name_key,entry.source_library));
    }
}
bool filter_catalog_item(QTreeWidgetItem* item,const QString& query,bool parent_matches) {
    const auto kind=item->data(0,Qt::UserRole).toString();
    const bool own=parent_matches || item->text(0).contains(query,Qt::CaseInsensitive) ||
                   kind.contains(query,Qt::CaseInsensitive);
    bool show=own;
    for(int i=0;i<item->childCount();++i)show=filter_catalog_item(item->child(i),query,own) || show;
    item->setHidden(!show);
    if(!query.isEmpty() && item->childCount())item->setExpanded(show);
    return show;
}
}
void populate_catalog(QTreeWidget* tree,std::span<const ResearchNodeDescriptor> research) {
    tree->clear();QMap<QString,QTreeWidgetItem*> groups;
    const auto available=visible_catalog();
    for(const auto& kind:available) {
        const auto path=is_graph_view(kind)?presentation::plot_category_path(plot_descriptor_for_kind(kind)):catalog_path(kind);
        add_catalog_leaf(tree,groups,path,kind,AudioNodeModel::default_caption(kind));
    }
    add_research_catalogue(tree,groups,research);
    tree->expandToDepth(0);
}
void filter_catalog(QTreeWidget* tree,const QString& query) {
    for(int i=0;i<tree->topLevelItemCount();++i)filter_catalog_item(tree->topLevelItem(i),query,false);
}
bool registered_model(const QtNodes::NodeDelegateModelRegistry& registry,const QString& kind) {
    return registry.registeredModelCreators().contains(kind);
}
using namespace application::editor_graph;
using namespace application::editor_numeric;
static int capture_literal_kind(const ProcessingParameterValue& value) {
    const auto* literal=std::get_if<NumericLiteral>(&value);
    if(!literal)return -1;
    return std::visit([](auto number) {
        if constexpr(std::is_integral_v<decltype(number)>)return number==0?0:number==1?1:-1;
        else return -1;
    },*literal);
}
int capture_source_kind(const ConfiguredProcessingNode& node) {
    const auto* parameters=std::get_if<EndpointProcessingParameters>(&node.parameters);
    if(!parameters)return -1;
    const auto source=std::find_if(parameters->values.begin(),parameters->values.end(),
        [](const auto& value){return value.key=="source";});
    return source==parameters->values.end()?0:capture_literal_kind(source->value);
}
QStringList model_catalog() {
    QStringList result;
    for(const auto& descriptor:node_descriptors())result.append(QString::fromUtf8(descriptor.id.data(),int(descriptor.id.size())));
    if(!result.contains("Converter"))result.append("Converter");
    return result;
}
QStringList catalog() {
    auto result=model_catalog();
    for(const auto* kind:{"WLED","Splitter","SpectrumMerge","TestSignal","RFFT","MatrixFFT","MatrixWindowFunction","ComplexPolar","SpectrumAmplitude","SpectrumProjection","WindowGain"})result.removeAll(kind);
    return result;
}
QStringList visible_catalog() {
    auto result=catalog();
    for(const auto* alias:{"UInt32Constant","ScalarView",
                            "FFTView","MelView","WindowView","WindowedView","WindowFunctionView",
                            "AudioView","SpectrogramView"})result.removeAll(alias);
    return result;
}
QString category(const QString& kind) {
    const auto descriptor=node_kind(kind.toStdString());
    const auto role=descriptor?node_role(*descriptor):NodeRole::Processor;
    return role==NodeRole::Source?"Sources":role==NodeRole::Sink?"Outputs":"Processors";
}
bool is_graph_view(const QString& kind) {return draft_view(kind.toStdString());}
namespace {
bool contains_kind(const CatalogGroup& group,const QString& kind) {
    return std::any_of(group.kinds.begin(),group.kinds.end(),
                       [&kind](const char* candidate){return kind==candidate;});
}
QStringList catalog_path(const QString& kind) {
    QStringList path{category(kind)};
    const auto found=std::find_if(std::begin(catalog_groups),std::end(catalog_groups),
                                  [&kind](const auto& group){return contains_kind(group,kind);});
    if(found==std::end(catalog_groups)) {
        qWarning("Missing catalog group for %s",qPrintable(kind));
        return path;
    }
    for(const auto* segment:{found->family,found->section,found->subsection})
        if(segment)path.append(QString::fromLatin1(segment));
    return path;
}
}
ConfiguredProcessingNode default_node(const QString& name) {
    ConfiguredProcessingNode result;
    if(!application::editor_graph::make_processing_node(name.toStdString(),0,limits(),result))return {};
    return result;
}
}
