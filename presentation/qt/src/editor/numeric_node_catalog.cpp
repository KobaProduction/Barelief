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
struct OperationGroup { const char* kind; const char* family; const char* operation; };
constexpr std::array operation_groups{
    OperationGroup{"WindowFunction","Signal processing","Windowing"},
    OperationGroup{"MatrixWindowFunction","Signal processing","Windowing"},
    OperationGroup{"WindowGain","Signal processing","Windowing"},
    OperationGroup{"Fourier","Signal analysis","Fourier transforms"},
    OperationGroup{"RealFourier","Signal analysis","Fourier transforms"},
    OperationGroup{"RFFT","Signal analysis","Fourier transforms"},
    OperationGroup{"MatrixFFT","Signal analysis","Fourier transforms"},
    OperationGroup{"AmplitudePhase","Signal analysis","Fourier transforms"},
    OperationGroup{"ComplexPolar","Signal analysis","Fourier transforms"},
    OperationGroup{"SpectrumMerge","Signal analysis","Spectrum and scaling"},
    OperationGroup{"SpectrumGain","Signal analysis","Spectrum and scaling"},
    OperationGroup{"SpectrumAmplitude","Signal analysis","Spectrum and scaling"},
    OperationGroup{"SpectrumPeak","Signal analysis","Spectrum and scaling"},
    OperationGroup{"SpectrumProjection","Signal analysis","Spectrum and scaling"},
    OperationGroup{"FrequencyNormalizer","Signal analysis","Spectrum and scaling"},
    OperationGroup{"BarkWeighting","Signal analysis","Spectrum and scaling"},
    OperationGroup{"Mel","Signal analysis","Spectrum and scaling"},
    OperationGroup{"BroadbandRow","Signal analysis","Spectrum and scaling"},
    OperationGroup{"BroadbandFeatures","Signal analysis","Spectrum and scaling"},
    OperationGroup{"PcmResampler","Signal processing","Resampling and timing"},
    OperationGroup{"SampleRate","Signal processing","Resampling and timing"},
    OperationGroup{"FrequencyStep","Signal processing","Resampling and timing"},
    OperationGroup{"MatrixTranspose","Numeric operations","Arrays and matrices"},
    OperationGroup{"MatrixCenter","Numeric operations","Arrays and matrices"},
    OperationGroup{"MatrixAutocorrelation","Numeric operations","Arrays and matrices"},
    OperationGroup{"MatrixRow","Numeric operations","Arrays and matrices"},
    OperationGroup{"ArrayFill","Numeric operations","Arrays and matrices"},
    OperationGroup{"ArrayMultiply","Numeric operations","Arrays and matrices"},
    OperationGroup{"TemporalFrameSequence","Signal processing","Resampling and timing"},
    OperationGroup{"ArrayConcat","Numeric operations","Arrays and matrices"},
    OperationGroup{"ArrayLength","Numeric operations","Arrays and matrices"},
    OperationGroup{"IndexExtract","Numeric operations","Arrays and matrices"},
    OperationGroup{"Converter","Numeric operations","Conversion"},
    OperationGroup{"NoteSpectrum","Musical analysis","Features"},
    OperationGroup{"NoteSalience","Musical analysis","Features"},
    OperationGroup{"MusicalSpectrogram","Musical analysis","Features"},
    OperationGroup{"SpectralQuantize","Musical analysis","Features"},
    OperationGroup{"RhythmFeatures","Musical analysis","Features"},
    OperationGroup{"RhythmAnalyzer","Musical analysis","Features"},
    OperationGroup{"TempoEvidence","Musical analysis","Features"},
    OperationGroup{"OnsetStrength","Musical analysis","Features"},
    OperationGroup{"SpectralFlux","Musical analysis","Features"},
    OperationGroup{"ComplexSpectralDifference","Musical analysis","Features"},
    OperationGroup{"PhaseDeviation","Musical analysis","Features"},
    OperationGroup{"HighFrequencyContent","Musical analysis","Features"},
    OperationGroup{"PowerToDb","Signal analysis","Spectrum and scaling"},
    OperationGroup{"ScalarReduce","Signal analysis","Measurements"},
    OperationGroup{"ChannelComparison","Signal analysis","Measurements"},
    OperationGroup{"Mixer","Signal processing","Mixing"},
    OperationGroup{"WLEDEncode","Transport","Protocol encoding"}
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
            item->setText(0,ui::text(name.toUtf8().constData()));item->setData(0,Qt::UserRole+1,name);groups[key]=item;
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
    item->setData(0,Qt::UserRole,kind);
}
void add_research_catalogue(QTreeWidget* tree,QMap<QString,QTreeWidgetItem*>& groups,
                            std::span<const ResearchNodeDescriptor> research) {
    for(const auto& entry:research) {
        if(!entry.default_node)continue;
        const auto group=entry.musical_analysis?QStringLiteral("Musical analysis"):QStringLiteral("Research processing");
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
    tree->expandAll();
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
QString processing_direction_group(const QString& kind) {
    if(is_graph_view(kind))return "Graphs";
    if(QStringList{"InputSelector","Switch","Splitter","Gate","Reroute","FrameStride"}.contains(kind))return "Routing";
    if(kind=="Window" || kind=="Spectrogram" || kind=="NumberAccumulator" || kind=="FrameBuffer")return "Accumulation";
    return "Operations";
}
}
QString direction_group(const QString& kind) {
    if(QStringList{"AudioSource","SpectrumPeak"}.contains(kind))return "Audio";
    if(QStringList{"TestSignal","SignalGenerator"}.contains(kind))return "Generators";
    if(QStringList{"Fs","UInt32Constant","Number","ArrayLength","SampleRate","FrequencyStep"}.contains(kind))return "Numeric values";
    if(QStringList{"NetworkInput","WLEDOutput","WLEDEncode"}.contains(kind))return "Transport";
    return processing_direction_group(kind);
}

namespace {
QStringList catalog_path(const QString& kind) {
    const auto parent=category(kind);
    const auto branch=direction_group(kind);
    if(parent!="Processors" || branch=="Routing" || branch=="Accumulation")return {parent,branch};
    const auto found=std::find_if(operation_groups.begin(),operation_groups.end(),
        [&](const auto& group){return kind==group.kind;});
    if(found==operation_groups.end())return {parent,"Other operations"};
    return {parent,QString::fromLatin1(found->family),QString::fromLatin1(found->operation)};
}
}
ConfiguredProcessingNode default_node(const QString& name) {
    ConfiguredProcessingNode result;
    if(!application::editor_graph::make_processing_node(name.toStdString(),0,limits(),result))return {};
    return result;
}
}
