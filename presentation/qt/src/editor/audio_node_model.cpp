#include <application/editor_contracts.h>
#include "barelief/ui_text.h"
#include "core/performance.h"
#include "core_app/scheme_editor/audio_node_model.h"
#include "core_app/scheme_editor/presentation_labels.h"
#include "core_app/scheme_editor/node_preview_card.h"
#include "core_app/scheme_editor/embedded_widget_layout.h"
#include "core_app/scheme_editor/numeric_editor_model.h"
#include "core_app/scheme_editor/node_parameter_model.h"
#include "core_app/scheme_editor/node_parameter_form.h"
#include "core_app/scheme_editor/typed_parameter_helper.h"
#include "oscillator_bank_widget.h"
#include "parameter_field_specs.h"
#include "core_app/wheel_input.h"
#include <desktop/editor_project_access.h>
#include <pipeline/numeric_projection.h>
#include <QSpinBox>
#include <QPushButton>
#include <core_app/ui/wrapping_button.h>
#include <QMenu>
#include <QComboBox>
#include <QApplication>
#include <QDoubleSpinBox>
#include <QCheckBox>
#include <QLineEdit>
#include <QFormLayout>
#include <QResizeEvent>
#include <QVBoxLayout>
#include <QSignalBlocker>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QTimer>
#include <QDialog>
#include <QDialogButtonBox>
#include <QScrollArea>
#include <QToolButton>
#include <QMenu>
#include <cmath>
#include <algorithm>
#include <limits>
#include <utility>
namespace {
bool execution_sync_port(const application::editor_graph::ConfiguredProcessingNode& node,QtNodes::PortType side) {
    if(side==QtNodes::PortType::In)return node.kind=="SignalGenerator" || node.kind=="Mixer";
    return node.kind=="SampleClock" || node.kind=="SignalGenerator";
}
const char* row_caption(const QString& kind,int id) {
    if(id==0)return kind=="BroadbandRow" ? "Broadband row" : "Note spectrum";
    if(id==1)return "Full note-grid agreement, %";
    return "Selected note-grid agreement, %";
}
const char* musical_spectrogram_caption(QtNodes::PortType type,int id) {
    if(type==QtNodes::PortType::In)return "Spectrum";
    if(id==0)return "Composite row: low, mid, high, notes";
    if(id==1)return "Full note-grid agreement, %";
    if(id==2)return "Selected note-grid agreement, %";
    return "Note spectrum";
}
}
AudioNodeModel::AudioNodeModel(QString kind)
    : AudioNodeModel(kind,numeric_editor::default_node(kind),{}, {},{}) {}

AudioNodeModel::AudioNodeModel(const numeric_editor::ResearchNodeDescriptor& descriptor)
    : AudioNodeModel(descriptor.kind,descriptor.default_node,descriptor.display_name_key,
                     descriptor.source_library,descriptor.editable_parameters) {}

AudioNodeModel::AudioNodeModel(QString kind,std::optional<application::editor_graph::ConfiguredProcessingNode> initial,
                               QString caption_key,QString source_library,
                               std::span<const application::editor_graph::ParameterDescriptor> editable)
    : _kind(std::move(kind)),_research_caption_key(std::move(caption_key)),
      _source_library(std::move(source_library)),_numeric(std::move(initial)) {
    update_node_style();
    connect(&ui::Theme::instance(), &ui::Theme::changed, this, [this] { update_node_style(); });
    _parameters=new NodeParameterModel(this,editable,!_source_library.isEmpty(),NodeParameterModel::FieldActivation::OnDemand);
    bind_parameter_model();
    connect(&ui::Language::instance(), &ui::Language::changed, this, [this] {
        invalidate_port_display();update_previews();emit requestNodeUpdate();
    });
}
NodeParameterModel* AudioNodeModel::parameter_model() const {
    _parameters->activateFields();
    return _parameters;
}
bool AudioNodeModel::supports_bypass() const {return _parameters->supportsBypass();}
bool AudioNodeModel::bypassed() const {return _parameters->bypassed();}
void AudioNodeModel::set_bound_parameters(QStringList keys) {
    _parameters->setBoundParameters(std::move(keys));
}
void AudioNodeModel::bind_parameter_edits() {
    _parameters->setEditHandlers([this](const auto& node){return edit_numeric(node);},
        [this](const auto& adapter){return edit_adapter(adapter);},
        [this](const auto& key,bool shown){return set_parameter_on_block(key,shown);});
}
void AudioNodeModel::bind_numeric_parameter_updates() {
    connect(this,&AudioNodeModel::parameter_values_changed,_parameters,[this]{if(_numeric)_parameters->setNode(*_numeric,false);});
    connect(this,&AudioNodeModel::parameter_structure_changed,_parameters,[this]{if(_numeric)_parameters->setNode(*_numeric,true);});
}
void AudioNodeModel::bind_parameter_model() {
    bind_parameter_edits();
    if(_numeric)_parameters->setNode(*_numeric,true);
    bind_numeric_parameter_updates();
    connect(this,&AudioNodeModel::adapter_changed,_parameters,[this]{_parameters->setAdapter(_adapter);});
    connect(this,&AudioNodeModel::presentation_changed,_parameters,[this]{_parameters->setPresentation(_presentation);});
    connect(this,&AudioNodeModel::capture_devices_changed,_parameters,[this]{_parameters->setCaptureDeviceProvider(_capture_device_provider);});
}
void AudioNodeModel::set_admission_limits(std::optional<application::editor_graph::ProcessingAdmissionLimits> limits) {
    _admission_limits=limits;
    _parameters->setAdmissionLimits(std::move(limits));
    emit parameter_structure_changed();
}
void AudioNodeModel::update_node_style() {
        auto style = nodeStyle();
        const auto palette = QApplication::palette();
        style.setBackgroundColor(palette.color(QPalette::Window));
        style.Opacity = 1.0f;
        style.FontColor = palette.color(QPalette::WindowText);
        style.FontColorFaded = palette.color(QPalette::Disabled, QPalette::WindowText);
        const auto kind=application::editor_graph::node_kind(_kind.toStdString());
        const auto role=kind?application::editor_graph::node_role(*kind):application::editor_graph::NodeRole::Processor;
        style.NormalBoundaryColor = palette.color(role==application::editor_graph::NodeRole::Source?QPalette::Link:
            role==application::editor_graph::NodeRole::Sink?QPalette::Highlight:QPalette::Mid);
        style.SelectedBoundaryColor = palette.color(QPalette::Highlight);
        style.ConnectionPointColor = palette.color(QPalette::Text);
        style.FilledConnectionPointColor = palette.color(QPalette::Highlight);
        style.ShadowEnabled = false;
        setNodeStyle(style);
        if (_widget) update_widget_style(_widget);
        emit requestNodeUpdate();
}
bool AudioNodeModel::eventFilter(QObject *object, QEvent *event) {
    if(event->type()==QEvent::PaletteChange) update_node_style();
    if(_widget && (object==_widget || (qobject_cast<QWidget*>(object) && _widget->isAncestorOf(qobject_cast<QWidget*>(object)))) &&
       event->type()==QEvent::LayoutRequest && !_widget->property("nodeSizePending").toBool())
        schedule_widget_size_update();
    return QtNodes::NodeDelegateModel::eventFilter(object,event);
}
void AudioNodeModel::schedule_widget_size_update() {
    _widget->setProperty("nodeSizePending",true);
    QTimer::singleShot(0,this,[this]{refresh_widget_size();});
}
void AudioNodeModel::refresh_widget_size() {
    if(!_widget)return;
    _widget->setProperty("nodeSizePending",false);
    if(!_widget->layout())return;
    const auto height=embeddedContentHeight(_widget);
    const int preferred=_widget->property("nodePreferredWidth").isValid()
        ? _widget->property("nodePreferredWidth").toInt() : 240;
    if(height!=_widget->height() || embeddedContentWidth(_widget,preferred)!=_widget->width()){
        emit embeddedWidgetSizeUpdated();
    }
}
unsigned int AudioNodeModel::nPorts(QtNodes::PortType type) const {
    if(!_numeric_load_error.isEmpty())return 0;
    if(_numeric)return visible_numeric_ports(type,*_numeric)+unsigned(execution_sync_port(*_numeric,type));
    return 0;
}
unsigned AudioNodeModel::visible_numeric_ports(QtNodes::PortType side,const application::editor_graph::ConfiguredProcessingNode& node) const {
    const auto count=unsigned((side==QtNodes::PortType::In?node.inputs:node.outputs).size());
    return side==QtNodes::PortType::Out && node.kind=="AmplitudePhase" && !dc_outputs_shown() && !_dc_connections_visible?std::min(count,2u):count;
}
void AudioNodeModel::update_dc_visibility(bool shown,bool connected) {
    if(!_numeric || (_kind!="AmplitudePhase"))return;
    const auto before=nPorts(QtNodes::PortType::Out);
    const auto after=!shown && !connected?std::min(unsigned(_numeric->outputs.size()),2u):
        unsigned(_numeric->outputs.size())+unsigned(execution_sync_port(*_numeric,QtNodes::PortType::Out));
    publish_dc_port_visibility(before,after,shown,connected);
}
void AudioNodeModel::publish_dc_port_visibility(unsigned before,unsigned after,bool shown,bool connected) {
    if(after<before)emit portsAboutToBeDeleted(QtNodes::PortType::Out,after,before-1);
    if(after>before)emit portsAboutToBeInserted(QtNodes::PortType::Out,before,after-1);
    _dc_connections_visible=connected;
    if(shown)_presentation["show_dc_outputs"]=true;else _presentation.remove("show_dc_outputs");
    invalidate_port_display();
    if(after<before)emit portsDeleted();
    if(after>before)emit portsInserted();
    emit requestNodeUpdate();
}
void AudioNodeModel::set_dc_connections_visible(bool connected) {
    if(_dc_connections_visible!=connected)update_dc_visibility(dc_outputs_shown(),connected);
}
bool AudioNodeModel::edit_dc_outputs_shown(bool shown) {
    if((_kind!="AmplitudePhase") || shown==dc_outputs_shown())return false;
    auto presentation=_presentation;presentation["show_dc_outputs"]=shown;
    if(_presentation_edit)return _presentation_edit(presentation);
    set_presentation(presentation);return true;
}
std::optional<application::editor_graph::ConfigurationRole> AudioNodeModel::configuration_role(QtNodes::PortType side,QtNodes::PortIndex port) const {
    if(!_numeric)return {};unsigned index=visible_numeric_ports(side,*_numeric);
    if(index==port && execution_sync_port(*_numeric,side))return application::editor_graph::ConfigurationRole::SampleClock;return {};
}
QtNodes::PortIndex AudioNodeModel::configuration_port(QtNodes::PortType side,application::editor_graph::ConfigurationRole role) const {
    for(unsigned i=0;i<nPorts(side);++i)if(configuration_role(side,i)==role)return i;return QtNodes::InvalidPortIndex;
}
void AudioNodeModel::invalidate_port_display() {
    _input_port_display.clear();_output_port_display.clear();
}
AudioNodeModel::PortDisplay* AudioNodeModel::port_display(QtNodes::PortType type,QtNodes::PortIndex port) const {
    if(type==QtNodes::PortType::None)return nullptr;
    auto& display=type==QtNodes::PortType::In?_input_port_display:_output_port_display;
    if(port>=display.size()) {
        const auto count=nPorts(type);
        if(port>=count)return nullptr;
        display.resize(count);
    }
    return &display[port];
}
QtNodes::NodeDataType AudioNodeModel::describe_port_type(QtNodes::PortType type,QtNodes::PortIndex port) const {
    if(configuration_role(type,port))return {"configuration-clock",ui::text("Synchronization")};
    if(_numeric){const auto& ports=type==QtNodes::PortType::In?_numeric->inputs:_numeric->outputs;return {"numeric-contract",numeric_editor::port_caption(ports[port],!numeric_editor::is_graph_view(_kind))};}
    return {};
}
QtNodes::NodeDataType AudioNodeModel::dataType(QtNodes::PortType type,QtNodes::PortIndex port) const {
    if(type==QtNodes::PortType::None)return port<nPorts(type)?describe_port_type(type,port):QtNodes::NodeDataType{};
    auto* display=port_display(type,port);
    if(!display)return {};
    if(!display->type)display->type=describe_port_type(type,port);
    return *display->type;
}
namespace {
const char* analysis_port_title(const QString& kind,QtNodes::PortType type,application::editor_graph::PortId id) {
    struct Label {application::editor_graph::NodeKind kind;bool input;application::editor_graph::PortId port;const char* title;};
    constexpr Label labels[]={
        {application::editor_graph::NodeKind::ContextBeatSequence,true,14,"Beat delay, samples"},
        {application::editor_graph::NodeKind::ContextBeatSequence,true,15,"Time signature"},
        {application::editor_graph::NodeKind::ContextBeatSequence,true,16,"Poll tatum events"},
        {application::editor_graph::NodeKind::PeriodPath,true,0,"Period observations"},
        {application::editor_graph::NodeKind::PeriodPath,false,0,"Period path, frames"},
        {application::editor_graph::NodeKind::PeriodPath,false,1,"Period segment ends"},
        {application::editor_graph::NodeKind::PeriodPath,false,2,"Noisy period observations"},
        {application::editor_graph::NodeKind::PeriodPath,false,3,"Period state path"},
        {application::editor_graph::NodeKind::RenewalBeatDecoder,true,0,"Onset curve"},
        {application::editor_graph::NodeKind::RenewalBeatDecoder,true,1,"Period path, frames"},
        {application::editor_graph::NodeKind::RenewalBeatDecoder,true,2,"Period segment ends"},
        {application::editor_graph::NodeKind::RenewalBeatDecoder,false,0,"Beat mask"},
        {application::editor_graph::NodeKind::RenewalBeatDecoder,false,1,"Renewal state path"},
        {application::editor_graph::NodeKind::RenewalBeatDecoder,false,2,"Beat times, s"},
        {application::editor_graph::NodeKind::HarmonicComb,true,0,"Correlation by lag"},
        {application::editor_graph::NodeKind::HarmonicComb,true,1,"Comb weights"},
        {application::editor_graph::NodeKind::HarmonicComb,false,0,"Harmonic comb response"},
        {application::editor_graph::NodeKind::SpectralNovelty,true,0,"Feature rows"},
        {application::editor_graph::NodeKind::SpectralNovelty,true,1,"Phase rows"},
        {application::editor_graph::NodeKind::SpectralNovelty,false,0,"Spectral novelty values"},
        {application::editor_graph::NodeKind::SpectralNovelty,false,1,"Spectral differences"},
        {application::editor_graph::NodeKind::SpectralNovelty,false,2,"Phase selection mask"},
        {application::editor_graph::NodeKind::SpectralNovelty,false,3,"Alignment correlations"},
        {application::editor_graph::NodeKind::SpectralNovelty,false,4,"Alignment offset"},
        {application::editor_graph::NodeKind::Number,false,0,"Constant value"},
        {application::editor_graph::NodeKind::UInt32Constant,false,0,"Integer value"},
        {application::editor_graph::NodeKind::InverseFourier,true,0,"Real Fourier coefficients"},
        {application::editor_graph::NodeKind::InverseFourier,true,1,"Imaginary Fourier coefficients"},
        {application::editor_graph::NodeKind::InverseFourier,false,0,"Real signal"},
        {application::editor_graph::NodeKind::InverseFourier,false,1,"Imaginary signal"},
        {application::editor_graph::NodeKind::AbsoluteValue,true,0,"Signed values"},
        {application::editor_graph::NodeKind::AbsoluteValue,false,0,"Absolute values"},
        {application::editor_graph::NodeKind::Clamp,true,0,"Values to clamp"},
        {application::editor_graph::NodeKind::Clamp,false,0,"Clamped values"},
        {application::editor_graph::NodeKind::LinearExpansion,true,0,"Interpolation source values"},
        {application::editor_graph::NodeKind::LinearExpansion,false,0,"Expanded values"},
        {application::editor_graph::NodeKind::QuantileMask,true,0,"Quantile source values"},
        {application::editor_graph::NodeKind::QuantileMask,false,0,"Upper-tail mask"},
        {application::editor_graph::NodeKind::AxisMaximum,true,0,"Values to compare"},
        {application::editor_graph::NodeKind::AxisMaximum,false,0,"Maximum indices"},
        {application::editor_graph::NodeKind::AxisMaximum,false,1,"Maximum values"},
        {application::editor_graph::NodeKind::AxisMaximum,false,2,"Tied maximum values"},
        {application::editor_graph::NodeKind::AxisSum,true,0,"Values to sum"},
        {application::editor_graph::NodeKind::AxisSum,false,0,"Summed values"},
        {application::editor_graph::NodeKind::ArrayGather,true,0,"Coordinate table"},
        {application::editor_graph::NodeKind::ArrayGather,true,1,"Selection indices"},
        {application::editor_graph::NodeKind::ArrayGather,false,0,"Selected values"},
        {application::editor_graph::NodeKind::NumericMap,true,0,"Values to transform"},
        {application::editor_graph::NodeKind::NumericMap,false,0,"Transformed values"},
        {application::editor_graph::NodeKind::OrderedPeaks,true,0,"Peak search values"},
        {application::editor_graph::NodeKind::OrderedPeaks,false,0,"Ordered peak indices"},
        {application::editor_graph::NodeKind::OrderedPeaks,false,1,"Ordered peak heights"},
        {application::editor_graph::NodeKind::SameConvolution,true,0,"Values to convolve"},
        {application::editor_graph::NodeKind::SameConvolution,true,1,"Convolution kernel"},
        {application::editor_graph::NodeKind::SameConvolution,false,0,"Convolved values"},
        {application::editor_graph::NodeKind::CombFilterBank,true,0,"Values to filter"},
        {application::editor_graph::NodeKind::CombFilterBank,false,0,"Comb filter responses"},
        {application::editor_graph::NodeKind::CombFilterBank,false,1,"Comb delays"},
        {application::editor_graph::NodeKind::BTrackAdaptiveThreshold,true,0,"Onset values"},
        {application::editor_graph::NodeKind::BTrackAdaptiveThreshold,false,0,"Thresholded onset values"},
        {application::editor_graph::NodeKind::BTrackCombResponse,true,0,"Balanced autocorrelation"},
        {application::editor_graph::NodeKind::BTrackCombResponse,false,0,"Comb response"},
        {application::editor_graph::NodeKind::Spectrogram,true,0,"History values"},
        {application::editor_graph::NodeKind::Spectrogram,false,0,"History"},
        {application::editor_graph::NodeKind::Spectrogram,false,1,"Filled frames"},
        {application::editor_graph::NodeKind::NumberAccumulator,true,0,"History value"},
        {application::editor_graph::NodeKind::NumberAccumulator,false,0,"Value history"},
        {application::editor_graph::NodeKind::NumberAccumulator,false,1,"Filled frames"},
        {application::editor_graph::NodeKind::BeatTrackingSequence,true,1,"Prediction intervals, frames"},
        {application::editor_graph::NodeKind::CrfBeatSequence,true,1,"Trial intervals, frames"},
        {application::editor_graph::NodeKind::ContextBeatSequence,true,2,"Reversed weighted onset history"},
        {application::editor_graph::NodeKind::ContextBeatSequence,true,3,"Unbiased autocorrelation"},
        {application::editor_graph::NodeKind::ContextBeatTracker,true,0,"Reversed weighted onset history"},
        {application::editor_graph::NodeKind::ContextBeatTracker,true,1,"Unbiased autocorrelation"},
        {application::editor_graph::NodeKind::FilterMatrixProjection,false,1,"Projection weights"},
        {application::editor_graph::NodeKind::FilterMatrixProjection,false,2,"Band centers, Hz"},
        {application::editor_graph::NodeKind::TempoEstimate,true,0,"Autocorrelation profile"},{application::editor_graph::NodeKind::TempoEstimate,true,1,"Tempo prior"},
        {application::editor_graph::NodeKind::TempoEstimate,false,0,"Estimated tempo, BPM"},
        {application::editor_graph::NodeKind::DynamicBeatPath,true,0,"Onset strength history"},{application::editor_graph::NodeKind::DynamicBeatPath,true,1,"Tempo, BPM"},
        {application::editor_graph::NodeKind::DynamicBeatPath,false,0,"Beat positions (0/1)"},{application::editor_graph::NodeKind::DynamicBeatPath,false,1,"Local beat score"},
        {application::editor_graph::NodeKind::DynamicBeatPath,false,2,"Accumulated path score"},{application::editor_graph::NodeKind::DynamicBeatPath,false,3,"Previous beat index"},

        {application::editor_graph::NodeKind::BeatTrackingSequence,true,0,"Onset activations"},
        {application::editor_graph::NodeKind::BeatTrackingSequence,false,0,"Beat times, s"},
        {application::editor_graph::NodeKind::BeatTrackingSequence,false,1,"Beat frame indices"},

        {application::editor_graph::NodeKind::CrfBeatSequence,true,0,"Onset activations"},
        {application::editor_graph::NodeKind::CrfBeatSequence,false,0,"Beat times, s"},
        {application::editor_graph::NodeKind::CrfBeatSequence,false,1,"Beat frame indices"},
        {application::editor_graph::NodeKind::CrfBeatSequence,false,2,"Trial intervals, frames"},
        {application::editor_graph::NodeKind::CrfBeatSequence,false,3,"Normalized trial scores"},

        {application::editor_graph::NodeKind::BTrackOnset,false,0,"Onset strength (ODF)"},
        {application::editor_graph::NodeKind::BTrackHistory,true,0,"Onset strength (ODF)"},
        {application::editor_graph::NodeKind::BTrackHistory,false,0,"Adjusted onset strength"},
        {application::editor_graph::NodeKind::BTrackHistory,false,1,"Onset history"},
        {application::editor_graph::NodeKind::BTrackHistoryResample,true,0,"Onset history"},
        {application::editor_graph::NodeKind::BTrackHistoryResample,false,0,"Resampled onset history"},
        {application::editor_graph::NodeKind::BTrackCombObservation,true,0,"Thresholded comb response"},
        {application::editor_graph::NodeKind::BTrackCombObservation,false,0,"Tempo evidence"},


        {application::editor_graph::NodeKind::BTrackBeatDecision,true,0,"Adjusted onset strength"},
        {application::editor_graph::NodeKind::BTrackBeatDecision,true,1,"Tempo evidence"},
        {application::editor_graph::NodeKind::BTrackBeatDecision,false,0,"Beat flag (0/1)"},
        {application::editor_graph::NodeKind::BTrackBeatDecision,false,1,"Tempo, BPM"},
        {application::editor_graph::NodeKind::BTrackBeatDecision,false,2,"Beat period, hops"},
        {application::editor_graph::NodeKind::BTrackBeatDecision,false,3,"Cumulative score"},
        {application::editor_graph::NodeKind::BTrackBeatDecision,false,4,"Cumulative score history"},
        {application::editor_graph::NodeKind::BTrackBeatDecision,false,5,"Next beat, hops"},
        {application::editor_graph::NodeKind::BTrackBeatDecision,false,6,"Next prediction, hops"},
        {application::editor_graph::NodeKind::BTrackBeatDecision,false,7,"Tempo state weights"},

        {application::editor_graph::NodeKind::OnsetDescriptor,true,0,"Spectrum magnitude"},
        {application::editor_graph::NodeKind::OnsetDescriptor,true,1,"Phase, radians"},
        {application::editor_graph::NodeKind::OnsetDescriptor,false,0,"Onset descriptor value"},
        {application::editor_graph::NodeKind::AdaptivePeakPicker,true,0,"Smoothed onset history"},
        {application::editor_graph::NodeKind::AdaptivePeakPicker,false,0,"Interpolated peak position, hops"},
        {application::editor_graph::NodeKind::AdaptivePeakPicker,false,1,"Peak found (0/1)"},
        {application::editor_graph::NodeKind::AdaptivePeakPicker,false,2,"Thresholded onset descriptor"},
        {application::editor_graph::NodeKind::AdaptivePeakPicker,false,3,"Filtered mean"},
        {application::editor_graph::NodeKind::AdaptivePeakPicker,false,4,"Threshold statistic"},
        {application::editor_graph::NodeKind::PcmSilence,true,0,"PCM hop"},
        {application::editor_graph::NodeKind::PcmSilence,false,0,"Silence flag (0/1)"},
        {application::editor_graph::NodeKind::OnsetDecision,true,0,"Peak position, hops"},
        {application::editor_graph::NodeKind::OnsetDecision,true,1,"Silence flag (0/1)"},
        {application::editor_graph::NodeKind::OnsetDecision,false,0,"Accepted onset position, hops"},
        {application::editor_graph::NodeKind::OnsetDecision,false,1,"Last onset sample"},
        {application::editor_graph::NodeKind::OnsetDecision,false,2,"Onset detected (0/1)"},
        {application::editor_graph::NodeKind::ContextBeatSequence,true,0,"Previous onset history"},
        {application::editor_graph::NodeKind::ContextBeatSequence,true,1,"Silence flag (0/1)"},
        {application::editor_graph::NodeKind::ContextBeatSequence,false,0,"Beat scheduled (0/1)"},
        {application::editor_graph::NodeKind::ContextBeatSequence,false,1,"Silence flag (0/1)"},
        {application::editor_graph::NodeKind::ContextBeatSequence,false,2,"Beat offset within hop"},
        {application::editor_graph::NodeKind::ContextBeatSequence,false,3,"Beat period, samples"},
        {application::editor_graph::NodeKind::ContextBeatSequence,false,4,"Tempo, BPM"},
        {application::editor_graph::NodeKind::ContextBeatSequence,false,5,"Tempo confidence"},
        {application::editor_graph::NodeKind::ContextBeatSequence,false,6,"Last beat sample"},
        {application::editor_graph::NodeKind::ContextBeatSequence,false,7,"Last tatum sample"},
        {application::editor_graph::NodeKind::ContextBeatSequence,false,8,"Tatum event code (0/1/2)"},
        {application::editor_graph::NodeKind::ContextBeatSequence,false,9,"Tracker onset history"},
        {application::editor_graph::NodeKind::ContextBeatSequence,false,10,"Onset autocorrelation"},
        {application::editor_graph::NodeKind::ContextBeatSequence,false,11,"Comb response"},
        {application::editor_graph::NodeKind::ContextBeatSequence,false,12,"Phase response"},
        {application::editor_graph::NodeKind::ContextBeatSequence,false,13,"Scheduled offsets, frames"},
        {application::editor_graph::NodeKind::AudioSource,false,0,"PCM samples"},
        {application::editor_graph::NodeKind::PcmResampler,true,0,"Input PCM samples"},
        {application::editor_graph::NodeKind::PcmResampler,false,0,"Resampled PCM samples"},
        {application::editor_graph::NodeKind::FrameBuffer,true,0,"Input samples"},
        {application::editor_graph::NodeKind::FrameBuffer,false,0,"Sample frame"},
        {application::editor_graph::NodeKind::ArrayLength,true,0,"Input array"},
        {application::editor_graph::NodeKind::ArrayLength,false,0,"Element count"},
        {application::editor_graph::NodeKind::ArrayFill,true,0,"Array size, N"},
        {application::editor_graph::NodeKind::ArrayFill,false,0,"Generated values"},
        {application::editor_graph::NodeKind::IndexExtract,true,0,"Input values"},
        {application::editor_graph::NodeKind::IndexExtract,false,0,"Selected values"},
        {application::editor_graph::NodeKind::TemporalFrameSequence,true,0,"Input samples"},
        {application::editor_graph::NodeKind::TemporalFrameSequence,false,0,"Sample frames"},
        {application::editor_graph::NodeKind::FilterMatrixProjection,true,0,"Input spectra"},
        {application::editor_graph::NodeKind::FilterMatrixProjection,false,0,"Filtered bands"},
        {application::editor_graph::NodeKind::LogCompression,true,0,"Input values"},
        {application::editor_graph::NodeKind::LogCompression,false,0,"Compressed values"},
        {application::editor_graph::NodeKind::EssentiaOnsetRows,true,0,"Spectrum magnitude"},
        {application::editor_graph::NodeKind::EssentiaOnsetRows,true,1,"Phase, radians"},
        {application::editor_graph::NodeKind::EssentiaOnsetRows,false,0,"Onset descriptor values"},
        {application::editor_graph::NodeKind::EssentiaOnsetRows,false,1,"Frame times, s"},
        {application::editor_graph::NodeKind::EssentiaOnsetRows,false,2,"Intermediate spectral values"},
        {application::editor_graph::NodeKind::EssentiaInformationRows,true,0,"Spectrum magnitude"},
        {application::editor_graph::NodeKind::EssentiaInformationRows,false,0,"Information gain"},
        {application::editor_graph::NodeKind::EssentiaInformationRows,false,1,"Frame times, s"},
        {application::editor_graph::NodeKind::EssentiaNoveltyRows,true,0,"Spectrum magnitude"},
        {application::editor_graph::NodeKind::EssentiaNoveltyRows,true,1,"Phase, radians"},
        {application::editor_graph::NodeKind::EssentiaNoveltyRows,false,0,"Spectral novelty by bin"},
        {application::editor_graph::NodeKind::EssentiaErbRows,true,0,"Spectral values"},
        {application::editor_graph::NodeKind::EssentiaErbRows,false,0,"ERB band values"},
        {application::editor_graph::NodeKind::EssentiaErbRows,false,1,"ERB band centers, Hz"},
        {application::editor_graph::NodeKind::EssentiaErbRows,false,2,"ERB filter weights"},

        {application::editor_graph::NodeKind::BeatIntervalSummary,true,0,"Beat times, s"},
        {application::editor_graph::NodeKind::BeatIntervalSummary,true,1,"Confidence"},
        {application::editor_graph::NodeKind::BeatIntervalSummary,false,0,"Tempo, BPM"},
        {application::editor_graph::NodeKind::BeatIntervalSummary,false,1,"Confidence"},
        {application::editor_graph::NodeKind::BeatIntervalSummary,false,2,"Beat intervals, s"},
        {application::editor_graph::NodeKind::BeatIntervalSummary,false,3,"Tempo estimates, BPM"},
        {application::editor_graph::NodeKind::BeatIntervalSummary,false,4,"Tempo histogram"},
        {application::editor_graph::NodeKind::BeatIntervalSummary,false,5,"Tempo histogram peaks"},
        {application::editor_graph::NodeKind::BeatIntervalSummary,false,6,"Interval count"},
        {application::editor_graph::NodeKind::EssentiaAgreement,true,0,"Complex beat times, s"},
        {application::editor_graph::NodeKind::EssentiaAgreement,true,1,"RMS beat times, s"},
        {application::editor_graph::NodeKind::EssentiaAgreement,true,2,"Mel flux beat times, s"},
        {application::editor_graph::NodeKind::EssentiaAgreement,true,3,"Beat emphasis beat times, s"},
        {application::editor_graph::NodeKind::EssentiaAgreement,true,4,"Information gain beat times, s"},
        {application::editor_graph::NodeKind::EssentiaAgreement,false,0,"Selected beat times, s"},
        {application::editor_graph::NodeKind::EssentiaAgreement,false,1,"Confidence"},
        {application::editor_graph::NodeKind::EssentiaAgreement,false,2,"Selected method index"},
        {application::editor_graph::NodeKind::EssentiaAgreement,false,3,"Method scores"},
        {application::editor_graph::NodeKind::EssentiaAgreement,false,4,"Pairwise information gain"},
        {application::editor_graph::NodeKind::EssentiaCandidateInputs,true,0,"Complex onset curve"},
        {application::editor_graph::NodeKind::EssentiaCandidateInputs,true,1,"RMS onset curve"},
        {application::editor_graph::NodeKind::EssentiaCandidateInputs,true,2,"Mel flux onset curve"},
        {application::editor_graph::NodeKind::EssentiaCandidateInputs,true,3,"Beat emphasis onset curve"},
        {application::editor_graph::NodeKind::EssentiaCandidateInputs,true,4,"Information gain onset curve"},
        {application::editor_graph::NodeKind::EssentiaCandidateInputs,false,0,"Complex onset curve"},
        {application::editor_graph::NodeKind::EssentiaCandidateInputs,false,1,"RMS onset curve"},
        {application::editor_graph::NodeKind::EssentiaCandidateInputs,false,2,"Mel flux onset curve"},
        {application::editor_graph::NodeKind::EssentiaCandidateInputs,false,3,"Beat emphasis onset curve"},
        {application::editor_graph::NodeKind::EssentiaCandidateInputs,false,4,"Information gain onset curve"},
        {application::editor_graph::NodeKind::WindowFunction,true,0,"Coefficient count"},
        {application::editor_graph::NodeKind::WindowFunction,false,0,"Window coefficients"},
        {application::editor_graph::NodeKind::RecursiveFilter,true,application::editor_graph::PortId(application::editor_graph::RecursiveFilterInput::Values),"Values to filter"},
        {application::editor_graph::NodeKind::RecursiveFilter,true,application::editor_graph::PortId(application::editor_graph::RecursiveFilterInput::InitialState),"Initial filter state"},
        {application::editor_graph::NodeKind::RecursiveFilter,false,application::editor_graph::PortId(application::editor_graph::RecursiveFilterOutput::Values),"Filtered values"},
        {application::editor_graph::NodeKind::RecursiveFilter,false,application::editor_graph::PortId(application::editor_graph::RecursiveFilterOutput::FinalState),"Final filter state"},
        {application::editor_graph::NodeKind::DirectCorrelation,true,application::editor_graph::PortId(application::editor_graph::CorrelationInput::Reference),"Reference sequence"},
        {application::editor_graph::NodeKind::DirectCorrelation,true,application::editor_graph::PortId(application::editor_graph::CorrelationInput::Compared),"Compared sequence"},
        {application::editor_graph::NodeKind::DirectCorrelation,true,application::editor_graph::PortId(application::editor_graph::CorrelationInput::LagCount),"Correlation lag count"},
        {application::editor_graph::NodeKind::DirectCorrelation,false,application::editor_graph::PortId(application::editor_graph::CorrelationOutput::Values),"Correlation by lag"},
        {application::editor_graph::NodeKind::VectorNormalize,true,0,"Values to normalize"},
        {application::editor_graph::NodeKind::VectorNormalize,false,0,"Normalized values"},
        {application::editor_graph::NodeKind::ArrayConcat,true,0,"Leading segment"},
        {application::editor_graph::NodeKind::ArrayConcat,true,1,"Trailing segment"},
        {application::editor_graph::NodeKind::ArrayConcat,false,0,"Concatenated values"},
        {application::editor_graph::NodeKind::Reroute,true,0,"Values to forward"},
        {application::editor_graph::NodeKind::Reroute,false,0,"Forwarded values"},
        {application::editor_graph::NodeKind::VectorLineView,true,0,"Displayed values"},
        {application::editor_graph::NodeKind::ScalarMetricsView,true,0,"Metric value"},
        {application::editor_graph::NodeKind::PowerToDb,true,0,"Linear power"},{application::editor_graph::NodeKind::PowerToDb,false,0,"Log power, dB"},
        {application::editor_graph::NodeKind::Window,true,0,"New values"},{application::editor_graph::NodeKind::Window,false,0,"Accumulated values"},
        {application::editor_graph::NodeKind::Mel,true,0,"Power spectrum"},{application::editor_graph::NodeKind::Mel,false,0,"Mel band power"},
        {application::editor_graph::NodeKind::FeatureAggregate,true,0,"Feature values"},{application::editor_graph::NodeKind::FeatureAggregate,false,0,"Aggregated feature"},
        {application::editor_graph::NodeKind::FrameStride,true,0,"Input frames"},{application::editor_graph::NodeKind::FrameStride,false,0,"Selected frames"}};
    const auto canonical=application::editor_graph::node_kind(kind.toStdString());if(!canonical)return nullptr;
    for(const auto& label:labels)if(*canonical==label.kind && label.input==(type==QtNodes::PortType::In) && label.port==id)return label.title;
    return nullptr;
}

const char* numeric_parameter_title(std::string_view key) {
    constexpr std::pair<std::string_view,const char*> titles[]={
        {"first_bin","First bin index"},{"first_midi","First MIDI note"},{"bin_hz","Frequency step, Hz"},{"power_gain","Window coefficient square sum"},
        {"coherent_gain","Window coefficient sum"},{"window_coefficients","Window coefficients"},{"size","Accumulator size, elements"},{"fft_size","FFT size, N"},{"n_fft","FFT size, N"},
        {"input_rate","Input sample rate, Fs"},{"sample_rate","Sampling frequency, Hz"},{"hop_samples","Analysis step, samples"},{"window_length","Window length, frames"}};
    for(const auto& [name,title]:titles)if(name==key)return title;
    return "Output sample rate, Fs";
}
const char* amplitude_caption(application::editor_numeric::Quantity quantity,bool normalize) {
    using Q=application::editor_numeric::Quantity;
    if(!normalize)return quantity==Q::SpectrumPower?"Raw magnitude squared":"Raw magnitude";
    switch(quantity){
    case Q::SpectrumMagnitude:return "Raw magnitude";
    case Q::SpectrumWindowScaledMagnitude:return "Compensated FFT magnitude";
    case Q::SpectrumPower:return "Power spectrum";
    case Q::SpectrumPsd:return "Power spectral density (PSD)";
    case Q::SpectrumRmsAmplitude:return "RMS amplitude spectrum";
    case Q::SpectrumBinPower:return "Bin power (PSD x bin width)";
    case Q::SpectrumAmplitudeDb:return "Amplitude, dB";
    case Q::SpectrumPowerDb:return "Power, dB";
    case Q::SpectrumPsdDb:return "PSD, dB";
    default:return "Peak amplitude";
    }
}
const char* transform_output_caption(const QString& kind,application::editor_graph::PortId id) {
    if(kind=="AmplitudePhase" && id==2)return "DC offset (zero frequency)";
    if(kind=="AmplitudePhase" || kind=="ComplexPolar")return id==0?"Raw magnitude":"Phase, radians";
    return id==0?"Real Fourier coefficients":"Imaginary Fourier coefficients";
}
bool transform_boolean(const application::editor_graph::ConfiguredProcessingNode& node,std::string_view key,bool fallback) {
    const auto* parameters=std::get_if<application::editor_graph::TransformProcessingParameters>(&node.parameters);if(!parameters)return fallback;
    for(const auto& field:parameters->values)if(field.key==key)if(const auto* value=std::get_if<bool>(&field.value))return *value;
    return fallback;
}
}
namespace {
const char* spectrum_peak_port_title(const QString& kind, QtNodes::PortType direction, unsigned id) {
    if (kind == "SpectrumPeak" && direction == QtNodes::PortType::Out)
        return id == 0 ? "Peak frequency, Hz" : "Peak magnitude";
    if (kind == "SpectrumPeak" && direction == QtNodes::PortType::In && id == 0) return "Spectrum";
    if (kind == "WLEDEncode" && direction == QtNodes::PortType::In) {
        if (id == 1) return "Peak frequency, Hz";
        if (id == 2) return "Peak magnitude";
    }
    return nullptr;
}
}

namespace {
const char* tempo_port_title(QtNodes::PortType type,application::editor_graph::PortId id) {
        static constexpr std::array inputs{"Short Fourier magnitude","Long Fourier magnitude","Short linear ACF","Long linear ACF","Short history filled","Long history filled"};
        static constexpr std::array outputs{"Tempo hypotheses","Candidate count","Observation maturity","Harmonic ambiguity"};
        return type==QtNodes::PortType::In?inputs.at(id):outputs.at(id);
}
const char* rhythm_port_title(QtNodes::PortType type,application::editor_graph::PortId id) {
    static constexpr std::array captions{"Candidate tempo, BPM","Accepted tempo, BPM","Decision score (not probability)","Tempo status: 0 unknown, 1 ambiguous, 2 determined","Beat phase, 0...1","Next beat, source seconds","Tempo change, BPM/s","Spectral activity","Periodicity support","ACF cost units (not time)","Accent strength","Grid status: 0 unknown, 1 ambiguous, 2 determined",
        "Rhythm estimates","Tempo alternatives","Accent events","Event sequence numbers","Rhythm state","Tempo changes","Rhythm diagnostics","Octave decision"};
    if(type==QtNodes::PortType::In){
        if(id==application::editor_graph::rhythm_pcm_energy_input)return "PCM RMS for phase (optional)";
        if(id==0)return "Rhythm features";
        return "Sample rate";
    }
    return captions.at(id);
}
}
QString AudioNodeModel::music_port_caption(QtNodes::PortType type,QtNodes::PortIndex port) const {
    if(_kind=="OnsetStrength")return ui::text(type==QtNodes::PortType::In?"Log-spectrum input":"Positive spectral differences")+"\n"+dataType(type,port).name;
    if(_kind=="TempoEvidence")return ui::text(tempo_port_title(type,port_id(type,port)))+"\n"+dataType(type,port).name;
    if(_kind=="RhythmAnalyzer")return ui::text(rhythm_port_title(type,port_id(type,port)))+"\n"+dataType(type,port).name;
    if((_kind=="BroadbandRow" || _kind=="NoteSpectrum") && type==QtNodes::PortType::Out) {
        const auto id=port_id(type,port);
        if(_kind=="NoteSpectrum" && id==application::editor_graph::note_first_output)
            return ui::text("First MIDI note")+" · "+dataType(type,port).name;
        return ui::text(row_caption(_kind,id))+"\n"+dataType(type,port).name;
    }
    if(_kind=="MusicalSpectrogram")
        return ui::text(musical_spectrogram_caption(type,port_id(type,port)))+"\n"+dataType(type,port).name;
    return {};
}
QString AudioNodeModel::numeric_port_caption(QtNodes::PortType type,QtNodes::PortIndex port) const {
    if(_numeric && _kind=="Converter")return ui::text(type==QtNodes::PortType::In?"Values to convert":"Converted values")+"\n"+dataType(type,port).name;
    const auto output=numeric_output_caption(type,port);
    if(!output.isEmpty())return output;
    if(_numeric && (_kind=="WindowFunction" || _kind=="ArrayFill") && type==QtNodes::PortType::In)return ui::text("Array size, N")+"\n"+dataType(type,port).name;
    if(_numeric && _kind=="ArrayMultiply")return array_multiply_caption(type,port);
    if(_numeric && type==QtNodes::PortType::In){
        const auto key=application::editor_graph::numeric_parameter_key(_numeric->kind,port_id(type,port));
        if(!key.empty())return ui::text(numeric_parameter_title(key))+"\n"+dataType(type,port).name;
    }
    return {};
}
QString AudioNodeModel::numeric_output_caption(QtNodes::PortType type,QtNodes::PortIndex port) const {
    if(!_numeric || type!=QtNodes::PortType::Out)return {};
    const auto id=port_id(type,port);
    if(_kind=="MatrixFFT")return ui::text(transform_output_caption(_kind,id))+"\n"+dataType(type,port).name;
    if(application::editor_graph::has_sample_rate_output(_numeric->kind) && id==application::editor_graph::sample_rate_output)
        return QStringLiteral("Fs · ")+dataType(type,port).name;
    if(id==application::editor_graph::coherent_gain_output)
        return ui::text("Window coefficient sum")+QStringLiteral(" · ")+dataType(type,port).name;
    if(id==application::editor_graph::power_gain_output)
        return ui::text("Window coefficient square sum")+QStringLiteral(" · ")+dataType(type,port).name;
    return {};
}
namespace {
const char* array_math_node_title(application::editor_graph::ArrayMathOperation operation) noexcept {
    switch(operation){
    case application::editor_graph::ArrayMathOperation::Multiply:return "Elementwise multiplication";
    case application::editor_graph::ArrayMathOperation::Add:return "Elementwise addition";
    case application::editor_graph::ArrayMathOperation::Subtract:return "Elementwise subtraction";
    case application::editor_graph::ArrayMathOperation::Divide:return "Elementwise division";
    }
    return "Array arithmetic";
}
}
QString AudioNodeModel::array_multiply_caption(QtNodes::PortType type,QtNodes::PortIndex port) const {
    const auto label=numeric_editor::arithmetic_port_title(numeric_editor::array_operation(numeric_node()),type==QtNodes::PortType::In,
        port_id(type,port)==application::editor_graph::PortId(application::editor_graph::BinaryInput::Left));
    return ui::text(label)+"\n"+dataType(type,port).name;
}
QString AudioNodeModel::fourier_port_caption(QtNodes::PortType type,QtNodes::PortIndex port) const {
    if(_kind!="Fourier" && _kind!="RealFourier" && _kind!="ComplexPolar" && _kind!="AmplitudePhase")return {};
    const auto id=port_id(type,port);
    const bool projection=_kind=="ComplexPolar" || _kind=="AmplitudePhase";
    const char* label=type==QtNodes::PortType::In?(projection?(id==0?"Real Fourier coefficients":"Imaginary Fourier coefficients"):(id==0?"Real signal":"Imaginary signal")):transform_output_caption(_kind,id);
    if(_kind=="AmplitudePhase" && type==QtNodes::PortType::Out && id==0){
        const auto data=_numeric->outputs[port].contract.view();const auto quantity=std::get<application::editor_numeric::NumericContract>(data).quantity;
        label=amplitude_caption(quantity,transform_boolean(*_numeric,"normalize",true));
    }
    return ui::text(label)+"\n"+dataType(type,port).name;
}
QString AudioNodeModel::routing_port_caption(QtNodes::PortType type,QtNodes::PortIndex port) const {
    if(_numeric && _kind=="InputSelector"){
        const auto& ports=type==QtNodes::PortType::In?_numeric->inputs:_numeric->outputs;
        const auto data=ports[port].contract.view();const auto* value=std::get_if<application::editor_numeric::NumericContract>(&data);
        if(value && value->shape.rank==application::editor_numeric::Rank::Scalar && value->unit==application::editor_numeric::NumericUnit::Hertz){
            const auto width=_numeric->outputs.size();return (type==QtNodes::PortType::In?stream_name(unsigned(port_id(type,port))/unsigned(width))+QStringLiteral(" · "):QString{})+QStringLiteral("Fs · ")+dataType(type,port).name;
        }
    }
    if(const auto channels=grouped_channels(type);channels>0) {
        const auto id=unsigned(port_id(type,port));return stream_name(id/channels)+" · "+ui::text("Channel %1").arg(id%channels+1);
    }
    if((_kind=="InputSelector" && type==QtNodes::PortType::Out) || (_kind=="Switch" && type==QtNodes::PortType::In))return ui::text("Channel %1").arg(unsigned(port_id(type,port))+1);
    return {};
}
QString AudioNodeModel::scalar_metric_port_caption(QtNodes::PortType type,QtNodes::PortIndex port) const {
    if(type!=QtNodes::PortType::In || (_kind!="ScalarMetricsView" && _kind!="ScalarView" && _kind!="ScalarSignedBarView"))return {};
    const auto field=_presentation.value("scalar_inputs").toObject().value(QString::number(port_id(type,port))).toObject();
    const auto title=numeric_editor::presentation_label(field);
    return (title.isEmpty()?ui::text("Metric value"):title)+"\n"+dataType(type,port).name;
}
QString AudioNodeModel::named_port_caption(QtNodes::PortType type,QtNodes::PortIndex port) const {
    const auto labelKey=QString(type==QtNodes::PortType::In?"input%1":"output%1").arg(port_id(type,port));
    const auto custom=_presentation.value("port_labels").toObject().value(labelKey).toString();
    if(!custom.isEmpty())return custom+"\n"+dataType(type,port).name;
    const auto scalar=scalar_metric_port_caption(type,port);
    if(!scalar.isEmpty())return scalar;
    if(configuration_role(type,port))return dataType(type,port).name;
    return {};
}
QString AudioNodeModel::source_operation_port_caption(QtNodes::PortType type,QtNodes::PortIndex port) const {
    if(_numeric && _kind=="BTrackOnset" && type==QtNodes::PortType::In && port_id(type,port)<2){
        const bool real=port_id(type,port)==0;
        const auto* title=real?"Real spectrum":"Imaginary spectrum";
        return ui::text(title)+"\n"+dataType(type,port).name;
    }
    return {};
}
QString AudioNodeModel::descriptive_port_caption(QtNodes::PortType type,QtNodes::PortIndex port) const {
    const auto named=named_port_caption(type,port);if(!named.isEmpty())return named;
    const auto source=source_operation_port_caption(type,port);if(!source.isEmpty())return source;
    if(const auto* title=analysis_port_title(_kind,type,port_id(type,port)))return ui::text(title)+"\n"+dataType(type,port).name;
    if(_numeric && _kind=="FrequencyStep" && port_id(type,port)==0)return (type==QtNodes::PortType::In?QStringLiteral("Fs"):ui::text("Frequency step, Hz"))+QStringLiteral(" · ")+dataType(type,port).name;
    if (const auto* title = spectrum_peak_port_title(_kind, type, unsigned(port_id(type, port)))) return ui::text(title) + "\n" + dataType(type, port).name;
    return specialized_port_caption(type,port);
}
QString AudioNodeModel::specialized_port_caption(QtNodes::PortType type,QtNodes::PortIndex port) const {
    for(const auto method:{&AudioNodeModel::numeric_port_caption,&AudioNodeModel::music_port_caption,&AudioNodeModel::fourier_port_caption,&AudioNodeModel::routing_port_caption}) {
        const auto caption=(this->*method)(type,port);if(!caption.isEmpty())return caption;
    }
    return {};
}
QString AudioNodeModel::fallback_port_caption(QtNodes::PortType type,QtNodes::PortIndex port) const {
    if(_numeric && _kind=="Spectrogram" && type==QtNodes::PortType::Out)
        return ui::text(port==0?"History":"Filled frames")+"\n"+dataType(type,port).name;
    const auto label=dataType(type,port).name;
    return ui::text(type==QtNodes::PortType::In?"Input values":"Output values")+"\n"+label;
}
QString AudioNodeModel::describe_port_caption(QtNodes::PortType type,QtNodes::PortIndex port) const {
    auto caption=descriptive_port_caption(type,port);
    if(caption.isEmpty())caption=fallback_port_caption(type,port);
    const auto type_name=dataType(type,port).name;
    const auto suffix=QStringLiteral(" · ")+type_name;
    return caption.endsWith(suffix)?caption.left(caption.size()-suffix.size())+"\n"+type_name:caption;
}
QString AudioNodeModel::portCaption(QtNodes::PortType type,QtNodes::PortIndex port) const {
    auto* display=port_display(type,port);
    if(!display)return describe_port_caption(type,port);
    if(display->caption.isNull())display->caption=describe_port_caption(type,port);
    return display->caption;
}
QJsonObject AudioNodeModel::save() const {
    if(!_numeric_load_error.isEmpty())return {{"model-name",_kind},{"numeric_processing",_rejected_numeric_snapshot}};
    if(_numeric){QByteArray bytes;const auto result=desktop::encode_numeric_node(*_numeric,bytes);return {{"model-name",_kind},{"numeric_processing",QString::fromUtf8(bytes)},{"numeric_error",result.error},{"presentation",_presentation},{"adapter",_adapter}};}
    return {{"model-name",_kind}};
}
bool AudioNodeModel::load_presentation(const QJsonObject& json) {
    if((json.contains("presentation") && !json.value("presentation").isObject()) ||
       !valid_presentation(json.value("presentation").toObject())) {
        reject_numeric_snapshot(json.value("numeric_processing").toString(),ui::text("Invalid node presentation"));
        return false;
    }
    auto options=desktop::read_legacy_view_axes(json.value("numeric_processing").toString().toUtf8());
    const auto explicit_options=json.value("presentation").toObject();
    for(auto it=explicit_options.constBegin();it!=explicit_options.constEnd();++it)options[it.key()]=it.value();
    set_presentation(options);
    return true;
}
void AudioNodeModel::load(const QJsonObject& json) {
    if(!load_presentation(json))return;
    if((json.contains("adapter") && !json.value("adapter").isObject()) || !set_adapter(json.value("adapter").toObject())){
        reject_numeric_snapshot(json.value("numeric_processing").toString(),ui::text("Invalid network source settings"));return;
    }
    if(json.contains("numeric_processing")){load_numeric_snapshot(json.value("numeric_processing").toString());return;}
    _numeric.reset();_diagnostics.clear();invalidate_port_display();
    _numeric_load_error=ui::text("Unsupported numeric draft version");
    _rejected_numeric_snapshot.clear();
    update_previews();
}
void AudioNodeModel::reject_numeric_snapshot(const QString& snapshot,const QString& error) {
    _numeric.reset();_numeric_load_error=error;_rejected_numeric_snapshot=snapshot;invalidate_port_display();clear_preview();
}
void AudioNodeModel::load_numeric_snapshot(const QString& snapshot) {
    application::editor_graph::ConfiguredProcessingNode node;
    const auto result=desktop::decode_numeric_node(snapshot.toUtf8(),node);
    if(result && node.kind==_kind.toStdString())set_numeric_node(node);
    else reject_numeric_snapshot(snapshot,result ? ui::text("Invalid node kind") : result.error);
}
namespace {
bool same_port_structure(const std::vector<application::editor_graph::ProcessingPort>& before,const std::vector<application::editor_graph::ProcessingPort>& after) {
    if(before.size()!=after.size())return false;
    for(std::size_t i=0;i<before.size();++i)if(before[i].id!=after[i].id || before[i].contract.view().index()!=after[i].contract.view().index())return false;
    return true;
}
bool same_port_ids(const std::vector<application::editor_graph::ProcessingPort>& before,
                   const std::vector<application::editor_graph::ProcessingPort>& after) {
    return before.size()==after.size() &&
        std::equal(before.begin(),before.end(),after.begin(),
                   [](const auto& left,const auto& right){return left.id==right.id;});
}
void sort_processing_ports(std::vector<application::editor_graph::ProcessingPort>& ports) {
    std::sort(ports.begin(),ports.end(),[](const auto& left,const auto& right){return left.id<right.id;});
}
}
void AudioNodeModel::remove_port_side(QtNodes::PortType direction,unsigned visible) {
    if(visible)emit portsAboutToBeDeleted(direction,0,visible-1);
    auto& ports=direction==QtNodes::PortType::In?_numeric->inputs:_numeric->outputs;
    ports.clear();
    // Synchronous QtNodes observers can ask for the current port labels at each step.
    invalidate_port_display();
    if(visible)emit portsDeleted();
}
void AudioNodeModel::replace_port_side(QtNodes::PortType direction,const application::editor_graph::ConfiguredProcessingNode& candidate) {
    auto& current=direction==QtNodes::PortType::In?_numeric->inputs:_numeric->outputs;
    const auto& next=direction==QtNodes::PortType::In?candidate.inputs:candidate.outputs;
    if(same_port_ids(current,next))return;
    const auto after=visible_numeric_ports(direction,candidate);
    // The graph owner detaches retained edges by stable ID before this transition.
    remove_port_side(direction,visible_numeric_ports(direction,*_numeric));
    if(after)emit portsAboutToBeInserted(direction,0,after-1);
    current=next;
    invalidate_port_display();
    if(after)emit portsInserted();
}
void AudioNodeModel::publish_numeric_change(const std::optional<application::editor_graph::ConfiguredProcessingNode>& prior,bool structure_changed) {
    if(structure_changed)emit parameter_structure_changed();else emit parameter_values_changed();
    _diagnostics.clear();update_previews();emit requestNodeUpdate();
    if(prior && prior->enabled!=_numeric->enabled && (_kind=="AudioSource" || _kind=="TestSignal"))emit local_source_output_changed(_numeric->enabled);
}
void AudioNodeModel::set_numeric_node(const application::editor_graph::ConfiguredProcessingNode& value) {
    if(value.kind!=_kind.toStdString())return;
    auto candidate=value;
    sort_processing_ports(candidate.inputs);
    sort_processing_ports(candidate.outputs);
    const auto prior=_numeric;
    const bool structure_changed=prior && (!same_port_structure(prior->inputs,candidate.inputs) || !same_port_structure(prior->outputs,candidate.outputs));
    if(_numeric)for(const auto direction:{QtNodes::PortType::In,QtNodes::PortType::Out})replace_port_side(direction,candidate);
    _numeric_load_error.clear();_rejected_numeric_snapshot.clear();_numeric=std::move(candidate);
    invalidate_port_display();
    publish_numeric_change(prior,structure_changed);
}
bool AudioNodeModel::edit_numeric(application::editor_graph::ConfiguredProcessingNode value) {
    if(_numeric_edit){const auto accepted=_numeric_edit(value);if(!accepted)emit parameter_values_changed();return accepted;}
    set_numeric_node(value);return true;
}
bool AudioNodeModel::set_adapter(const QJsonObject& value) {
    QJsonObject checked;
    if(!desktop::decode_numeric_node_adapter(QJsonDocument(value).toJson(QJsonDocument::Compact),checked))return false;
    if(_adapter==checked)return true;
    _adapter=std::move(checked);emit adapter_changed();emit requestNodeUpdate();return true;
}
bool AudioNodeModel::edit_adapter(const QJsonObject& value) {
    QJsonObject checked;
    if(!desktop::decode_numeric_node_adapter(QJsonDocument(value).toJson(QJsonDocument::Compact),checked))return false;
    if(_adapter==checked)return false;
    return _adapter_edit?_adapter_edit(checked):set_adapter(checked);
}
namespace {
bool valid_presentation_name(const QJsonValue& value) {
    if(!value.isString())return false;const auto name=value.toString();
    return name.size()<=256 && std::none_of(name.begin(),name.end(),[](QChar c){return c.category()==QChar::Other_Control;});
}
bool valid_port_key(const QString& key) {
    bool valid=false;const auto id=key.toUInt(&valid);
    return valid && id<=std::numeric_limits<application::editor_graph::PortId>::max() && QString::number(id)==key;
}
bool valid_port_labels(const QJsonValue& value) {
    if(value.isUndefined())return true;if(!value.isObject())return false;
    const auto labels=value.toObject();if(labels.size()>512)return false;
    for(auto it=labels.begin();it!=labels.end();++it){
        const auto prefix=it.key().startsWith("input")?5:it.key().startsWith("output")?6:0;
        if(!prefix || !valid_port_key(it.key().sliced(prefix)) || !valid_presentation_name(it.value()))return false;
    }
    return true;
}
bool valid_stream_names(const QJsonValue& value) {
    if(value.isUndefined())return true;if(!value.isArray())return false;
    const auto names=value.toArray();if(names.size()>64)return false;
    return std::all_of(names.begin(),names.end(),[](const auto& name){return valid_presentation_name(name);});
}
bool valid_scalar_input_metadata(const QJsonValue& value) {
    if(!value.isObject())return false;
    const auto input=value.toObject();
    if(input.contains("enabled") && !input.value("enabled").isBool())return false;
    return (!input.contains("display_name") || valid_presentation_name(input.value("display_name"))) &&
        (!input.contains("display_name_key") || valid_presentation_name(input.value("display_name_key")));
}
bool valid_scalar_input_labels(const QJsonValue& value) {
    if(value.isUndefined())return true;if(!value.isObject())return false;
    const auto inputs=value.toObject();if(inputs.size()>int(application::editor_graph::max_variadic_inputs))return false;
    for(auto it=inputs.begin();it!=inputs.end();++it){
        if(!valid_port_key(it.key()) || !valid_scalar_input_metadata(it.value()))return false;
    }
    return true;
}
bool valid_inline_parameters(const QJsonValue& value) {
    if(value.isUndefined())return true;if(!value.isArray())return false;
    const auto keys=value.toArray();QSet<QString> seen;if(keys.size()>128)return false;
    for(const auto key:keys){
        if(!key.isString() || key.toString().isEmpty() || key.toString().toUtf8().size()>1024 || seen.contains(key.toString()))return false;
        seen.insert(key.toString());
    }
    return true;
}
}
static bool valid_view_axis(const QJsonObject& options,const char* key,double maximum,bool integral) {
    const auto value=options.value(key);
    const auto number=value.toDouble(-1);
    return value.isUndefined() || (std::isfinite(number) && number>=0 && number<=maximum &&
        (!integral || std::floor(number)==number));
}
bool AudioNodeModel::valid_presentation(const QJsonObject& value) {
    if(value.contains("show_dc_outputs") && !value.value("show_dc_outputs").isBool())return false;
    if(value.contains("display_name") && !valid_presentation_name(value.value("display_name")))return false;
    if(value.contains("display_name_key") && !valid_presentation_name(value.value("display_name_key")))return false;
    return valid_port_labels(value.value("port_labels")) && valid_stream_names(value.value("stream_names")) &&
        valid_scalar_input_labels(value.value("scalar_inputs")) && valid_inline_parameters(value.value("inline_parameters")) &&
        valid_view_axis(value,"first_midi",127,true) && valid_view_axis(value,"bin_hz",UINT32_MAX,false) &&
        valid_view_axis(value,"first_bin",UINT32_MAX,true);
}
bool AudioNodeModel::edit_display_name(const QString& name){
    auto value=_presentation;const auto title=name.trimmed();
    if(title.isEmpty())value.remove("display_name");else value["display_name"]=title;
    if(!valid_presentation(value) || value==_presentation)return false;
    if(_presentation_edit)return _presentation_edit(value);
    set_presentation(value);return true;
}
void AudioNodeModel::set_presentation(const QJsonObject& value) {
    if(!valid_presentation(value))return;
    if(_presentation==value)return;
    update_dc_visibility(value.value("show_dc_outputs").toBool(),_dc_connections_visible);
    _presentation=value;invalidate_port_display();emit presentation_changed();
    ensure_inline_parameter_form();
    if(_widget){_widget->layout()->invalidate();_widget->layout()->activate();}
    emit embeddedWidgetSizeUpdated();emit requestNodeUpdate();
}
bool AudioNodeModel::parameter_on_block(const QString& key) const {
    if(key=="numericEnabled" || key=="numericBypass")return false;
    if(key=="numericSelected" && (_kind=="InputSelector" || _kind=="Switch"))return true;
    if(key=="numericGate" && _kind=="Gate")return true;
    if(key=="numericOutputs" && _kind=="Splitter")return true;
    return _presentation.value("inline_parameters").toArray().contains(key);
}
application::editor_graph::PortId AudioNodeModel::port_id(QtNodes::PortType side,QtNodes::PortIndex index) const {
    if(!_numeric)return application::editor_graph::PortId(index);
    const auto& ports=side==QtNodes::PortType::In?_numeric->inputs:_numeric->outputs;
    return index<ports.size()?ports[index].id:application::editor_graph::PortId{};
}
QtNodes::PortIndex AudioNodeModel::port_index(QtNodes::PortType side,application::editor_graph::PortId id) const {
    if(!_numeric)return id<nPorts(side)?id:QtNodes::InvalidPortIndex;
    const auto& ports=side==QtNodes::PortType::In?_numeric->inputs:_numeric->outputs;
    for(unsigned i=0;i<visible_numeric_ports(side,*_numeric);++i)if(ports[i].id==id)return i;
    return QtNodes::InvalidPortIndex;
}
application::editor_graph::PortId AudioNodeModel::selected_input() const {
    if(_numeric && _kind=="InputSelector")for(const auto& p:std::get<application::editor_graph::TransformProcessingParameters>(_numeric->parameters).values)
        if(p.key=="selected_input")return std::visit([](auto v){return application::editor_graph::PortId(v);},std::get<application::editor_numeric::NumericLiteral>(p.value));
    return 0;
}
bool AudioNodeModel::select_input(application::editor_graph::PortId id) {
    if(!_numeric || _kind!="InputSelector" || (application::editor_graph::data_outputs(*_numeric).size()>1?id>=_numeric->inputs.size()/application::editor_graph::data_outputs(*_numeric).size():port_index(QtNodes::PortType::In,id)==QtNodes::InvalidPortIndex))return false;
    auto n=*_numeric;auto& fields=std::get<application::editor_graph::TransformProcessingParameters>(n.parameters).values;
    auto selected=std::find_if(fields.begin(),fields.end(),[](const auto& field){return field.key=="selected_input";});
    if(selected==fields.end())fields.push_back({"selected_input",application::editor_numeric::NumericLiteral{std::int64_t(id)}});
    else selected->value=application::editor_numeric::NumericLiteral{std::int64_t(id)};
    return edit_numeric(std::move(n));
}
namespace {
application::editor_graph::ProcessingDiagnostic derive_added_input(application::editor_graph::ConfiguredProcessingNode& node,
    const application::editor_graph::ProcessingAdmissionLimits& admission) {
    using namespace application::editor_graph;
    const auto operation=numeric_editor::array_operation(&node);
    if((node.kind=="ArrayMultiply" && (operation==ArrayMathOperation::Subtract || operation==ArrayMathOperation::Divide)) ||
        !numeric_editor::add_input(node,admission))return {ProcessingError::InvalidPort,node.id};
    return derive_processing_node_contracts(node,admission);
}
}
std::optional<application::editor_graph::ConfiguredProcessingNode> AudioNodeModel::configured_input_candidate(QString* error) const {
    if(!_numeric || !_admission_limits) {
        if(error)*error=ui::text("Execution profile is unavailable");
        return {};
    }
    auto node=*_numeric;
    const auto diagnostic=derive_added_input(node,*_admission_limits);
    if(diagnostic)return node;
    if(error)*error=numeric_editor::processing_diagnostic_text(diagnostic);
    return {};
}
bool AudioNodeModel::add_configured_input() {
    auto node=configured_input_candidate();
    return node && edit_numeric(std::move(*node));
}
bool AudioNodeModel::remove_configured_input(application::editor_graph::PortId id) {
    if(!_numeric)return false;auto node=*_numeric;
    return numeric_editor::remove_input(node,id) && edit_numeric(std::move(node));
}
void AudioNodeModel::append_stream_menu(QMenu* menu) {
    const QPointer<AudioNodeModel> guard(this);
    QString error;
    auto* add=menu->addAction(ui::text("Add stream"));add->setEnabled(configured_input_candidate(&error).has_value());
    if(!error.isEmpty()){menu->setToolTipsVisible(true);add->setToolTip(error);}
    connect(add,&QAction::triggered,menu,[guard]{if(guard)guard->add_configured_input();});
    auto* remove=menu->addAction(ui::text("Remove last stream"));remove->setEnabled(_numeric->inputs.size()>application::editor_graph::data_outputs(*_numeric).size());
    connect(remove,&QAction::triggered,menu,[guard]{if(guard && guard->_numeric && !guard->_numeric->inputs.empty())guard->remove_configured_input(guard->_numeric->inputs.back().id);});
}
void AudioNodeModel::append_input_menu(QMenu* menu) {
    const QPointer<AudioNodeModel> guard(this);
    auto* add=menu->addAction(ui::text(_kind=="ArrayMultiply"?"Add factor":"Add input"));add->setEnabled(configured_input_candidate().has_value());
    connect(add,&QAction::triggered,menu,[guard]{if(guard)guard->add_configured_input();});
    auto* remove=menu->addMenu(ui::text(_kind=="ArrayMultiply"?"Remove factor":"Remove input"));remove->setEnabled(_numeric->inputs.size()>(_kind=="ArrayMultiply"?2u:1u));
    for(const auto& port:_numeric->inputs){auto* action=remove->addAction(ui::text(_kind=="ArrayMultiply"?"Factor %1":"Input %1").arg(unsigned(port.id)+1));
        connect(action,&QAction::triggered,menu,[guard,id=port.id]{if(guard)guard->remove_configured_input(id);});}
}
void AudioNodeModel::append_filter_state_menu(QMenu* menu) {
        const QPointer<AudioNodeModel> guard(this);
        const bool add=_numeric->inputs.size()==1;
        auto* action=menu->addAction(ui::text(add?"Add initial filter state":"Remove initial filter state"));
        if(add)action->setEnabled(configured_input_candidate().has_value());
        connect(action,&QAction::triggered,menu,[guard,add]{
            if(!guard)return;
            if(add)guard->add_configured_input();
            else guard->remove_configured_input(application::editor_graph::PortId(application::editor_graph::RecursiveFilterInput::InitialState));
        });
}
void AudioNodeModel::populate_selector_menu(QMenu* menu) {
    if(_numeric && _kind=="RecursiveFilter"){append_filter_state_menu(menu);return;}
    if(!_numeric || (_kind!="InputSelector" && _kind!="ArrayMultiply"))return;
    if(application::editor_graph::data_outputs(*_numeric).size()>1)append_stream_menu(menu);else append_input_menu(menu);
}
namespace {
void append_saved_visual_port(const AudioNodeModel& node,QtNodes::PortType side,const QJsonValue& value,
                             std::vector<QtNodes::PortIndex>& order,std::vector<bool>& seen) {
    const int id=value.toInt(-1);if(id<0 || id>65535)return;
    const auto index=node.port_index(side,application::editor_graph::PortId(id));
    if(index<seen.size() && !seen[index]){order.push_back(index);seen[index]=true;}
}
}
std::vector<QtNodes::PortIndex> AudioNodeModel::visual_port_order(QtNodes::PortType side) const {
    std::vector<QtNodes::PortIndex> order;
    const auto count=nPorts(side);order.reserve(count);
    std::vector<bool> seen(count,false);
    const auto saved_order=_presentation.value(side==QtNodes::PortType::In?"input_port_order":"output_port_order").toArray();
    for(const auto value:saved_order)append_saved_visual_port(*this,side,value,order,seen);
    for(unsigned id=0;id<count;++id)if(!seen[id])order.push_back(id);
    return order;
}
namespace {
bool edit_inline_parameter_keys(QJsonArray& keys,const QString& key,bool shown) {
    if(shown){if(keys.size()>=128)return false;keys.append(key);}
    else for(int i=keys.size()-1;i>=0;--i)if(keys[i]==key)keys.removeAt(i);
    return true;
}
bool scalar_view_kind(const QString& kind) {
    const auto id=application::editor_graph::node_kind(kind.toStdString());
    return id && application::editor_graph::is_scalar_view(*id);
}
}
bool AudioNodeModel::set_parameter_on_block(const QString& key,bool shown) {
    if(key=="numericEnabled" || key=="numericBypass")return false;
    if(key.isEmpty() || key.size()>128 || parameter_on_block(key)==shown)return false;
    auto value=_presentation;auto keys=value.value("inline_parameters").toArray();
    if(!edit_inline_parameter_keys(keys,key,shown))return false;
    value["inline_parameters"]=keys;
    if(_presentation_edit)return _presentation_edit(value);
    set_presentation(value);return true;
}
bool AudioNodeModel::add_scalar_input(){
    if(!_numeric || !scalar_view_kind(_kind) || !_admission_limits || _numeric->inputs.size()>=_admission_limits->max_ports_per_node)return false;
    auto node=*_numeric;if(!numeric_editor::add_input(node,*_admission_limits))return false;
    if(_scalar_topology_edit)return _scalar_topology_edit(node,_presentation);
    return edit_numeric(std::move(node));
}
bool AudioNodeModel::remove_scalar_input(application::editor_graph::PortId id){
    if(!_numeric || !scalar_view_kind(_kind))return false;
    auto node=*_numeric;if(!numeric_editor::remove_input(node,id))return false;
    auto presentation=_presentation;auto inputs=presentation.value("scalar_inputs").toObject();inputs.remove(QString::number(id));presentation["scalar_inputs"]=inputs;
    if(_scalar_topology_edit)return _scalar_topology_edit(node,presentation);
    if(!edit_numeric(std::move(node)))return false;set_presentation(presentation);return true;
}
bool AudioNodeModel::edit_scalar_input_name(application::editor_graph::PortId id,const QString& text){
    if(!_numeric || !scalar_view_kind(_kind) || port_index(QtNodes::PortType::In,id)==QtNodes::InvalidPortIndex)return false;
    auto presentation=_presentation;auto inputs=presentation.value("scalar_inputs").toObject();auto input=inputs.value(QString::number(id)).toObject();input["display_name"]=text.trimmed();inputs[QString::number(id)]=input;presentation["scalar_inputs"]=inputs;
    if(!valid_presentation(presentation))return false;
    if(_presentation_edit)return _presentation_edit(presentation);set_presentation(presentation);return true;
}
bool AudioNodeModel::set_scalar_input_enabled(application::editor_graph::PortId id,bool enabled){
    if(!_numeric || !scalar_view_kind(_kind) || port_index(QtNodes::PortType::In,id)==QtNodes::InvalidPortIndex)return false;
    auto presentation=_presentation;auto inputs=presentation.value("scalar_inputs").toObject();auto input=inputs.value(QString::number(id)).toObject();input["enabled"]=enabled;inputs[QString::number(id)]=input;presentation["scalar_inputs"]=inputs;
    if(_presentation_edit)return _presentation_edit(presentation);set_presentation(presentation);return true;
}
void AudioNodeModel::refresh_embedded_geometry() {
    if(_widget){_widget->layout()->invalidate();_widget->layout()->activate();}
    emit embeddedWidgetSizeUpdated();emit requestNodeUpdate();
}
QWidget* AudioNodeModel::numeric_parameter_widget(QWidget* parent,bool inline_form) {
    NodeParameterForm::CompositeFactory composite;
    if(_kind=="SignalGenerator")composite=[](auto* model,auto* owner){return new OscillatorBankWidget(model,owner);};
    auto* form=new NodeParameterForm(parameter_model(),inline_form,parent,false,std::move(composite));update_widget_style(form);
    connect(form,&NodeParameterForm::layoutChanged,this,&AudioNodeModel::refresh_embedded_geometry,Qt::QueuedConnection);
    if(!inline_form && (_kind=="InputSelector" || _kind=="Switch"))return selector_parameter_widget(parent,form);
    if(!scalar_view_kind(_kind) || inline_form)return form;
    return scalar_parameter_widget(parent,form,inline_form);
}
QWidget* AudioNodeModel::selector_parameter_widget(QWidget* parent,QWidget* form) {
    auto* container=new QWidget(parent);container->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    auto* layout=new QVBoxLayout(container);layout->setContentsMargins(0,0,0,0);
    layout->addWidget(stream_names_widget(container));layout->addWidget(form);return container;
}
QWidget* AudioNodeModel::scalar_parameter_widget(QWidget* parent,QWidget* form,bool inline_form) {
    auto* container=new QWidget(parent);auto* layout=new QVBoxLayout(container);layout->setContentsMargins(0,0,0,0);layout->addWidget(form);
    container->setSizePolicy(inline_form?QSizePolicy::Preferred:QSizePolicy::Ignored,QSizePolicy::Preferred);
    layout->addWidget(scalar_inputs_widget(container,inline_form));return container;
}
std::vector<unsigned> AudioNodeModel::stream_ids() const {
    std::vector<unsigned> result;if(!_numeric)return result;
    if(_kind=="InputSelector")return selector_stream_ids();
    for(unsigned i=0;i<std::get<application::editor_graph::RouteProcessingParameters>(_numeric->parameters).outputs;++i)result.push_back(i);
    return result;
}
std::vector<unsigned> AudioNodeModel::selector_stream_ids() const {
    std::vector<unsigned> result;
    const auto channels=application::editor_graph::data_outputs(*_numeric).size();if(!channels)return result;
    for(const auto& port:_numeric->inputs){
        const auto id=unsigned(port.id)/unsigned(channels);
        if(std::find(result.begin(),result.end(),id)==result.end())result.push_back(id);
    }
    return result;
}
void AudioNodeModel::edit_stream_name(unsigned id,const QString& name) {
    auto presentation=_presentation;auto names=presentation.value("stream_names").toArray();
    while(names.size()<=int(id))names.append(QString{});
    names[int(id)]=name.trimmed();presentation["stream_names"]=names;
    if(_presentation_edit)_presentation_edit(presentation);else set_presentation(presentation);
}
void AudioNodeModel::append_stream_name(QVBoxLayout* rows,unsigned id) {
    auto* edit=new QLineEdit(rows->parentWidget());edit->setMaxLength(256);edit->setObjectName(QString("streamName%1").arg(id));
    edit->setPlaceholderText(ui::text("Stream %1").arg(id+1));const auto names=_presentation.value("stream_names").toArray();
    if(id<unsigned(names.size()))edit->setText(names[int(id)].toString());rows->addWidget(edit);
    const QPointer<AudioNodeModel> guard(this);
    connect(edit,&QLineEdit::editingFinished,edit,[guard,edit,id]{if(guard)guard->edit_stream_name(id,edit->text());});
}
void AudioNodeModel::rebuild_stream_names(QWidget* groups) {
    const auto group_children=groups->findChildren<QWidget*>(QString{},Qt::FindDirectChildrenOnly);
    for(auto* child:group_children)delete child;
    delete groups->layout();auto* rows=new QVBoxLayout(groups);rows->setContentsMargins(0,0,0,0);
    for(const auto id:stream_ids())append_stream_name(rows,id);
}
QWidget* AudioNodeModel::stream_names_widget(QWidget* parent) {
    auto* groups=new QWidget(parent);groups->setObjectName("streamNamesEditor");const QPointer<AudioNodeModel> guard(this);
    auto rebuild=[guard,groups]{if(guard && guard->_numeric)guard->rebuild_stream_names(groups);};rebuild();
    auto schedule=[groups,rebuild]{if(groups->property("rebuildPending").toBool())return;groups->setProperty("rebuildPending",true);QTimer::singleShot(0,groups,[groups,rebuild]{groups->setProperty("rebuildPending",false);rebuild();});};
    connect(this,&AudioNodeModel::parameter_structure_changed,groups,schedule);connect(this,&AudioNodeModel::presentation_changed,groups,schedule);connect(&ui::Language::instance(),&ui::Language::changed,groups,schedule);
    return groups;
}
namespace {
QLineEdit* scalar_name_editor(QWidget* parent,application::editor_graph::PortId id,const QJsonObject& metadata) {
    auto* name=new QLineEdit(metadata.value("display_name").toString(),parent);
    name->setObjectName(QString("scalarInput%1Name").arg(id));name->setMaxLength(256);
    const auto generated=numeric_editor::presentation_label(metadata);
    name->setPlaceholderText(generated.isEmpty()?ui::text("Value %1").arg(unsigned(id)+1):generated);return name;
}
struct ScalarInputControls {QWidget* row;QCheckBox* enabled;QLineEdit* name;QPushButton* remove;};
ScalarInputControls scalar_input_controls(QWidget* parent,application::editor_graph::PortId id,const QJsonObject& metadata,bool removable) {
    auto* row=new QWidget(parent);auto* vertical=new QVBoxLayout(row);vertical->setContentsMargins(0,0,0,0);
    auto* fields=new QHBoxLayout;vertical->addLayout(fields);fields->setContentsMargins(0,0,0,0);
    auto* enabled=new QCheckBox(row);enabled->setObjectName(QString("scalarInput%1Enabled").arg(id));
    ui::bind(enabled,"toolTip","Show value");enabled->setChecked(metadata.value("enabled").toBool(true));fields->addWidget(enabled);
    auto* name=scalar_name_editor(row,id,metadata);vertical->insertWidget(0,name);
    auto* remove=new QPushButton(ui::text("Remove input"),row);remove->setObjectName(QString("scalarInput%1Remove").arg(id));
    remove->setEnabled(removable);fields->addWidget(remove);return {row,enabled,name,remove};
}
}
void AudioNodeModel::append_scalar_input(QVBoxLayout* rows,application::editor_graph::PortId id,const QJsonObject& metadata,bool inline_form) {
    const auto controls=scalar_input_controls(rows->parentWidget(),id,metadata,_numeric->inputs.size()>1);rows->addWidget(controls.row);
    if(!inline_form){controls.row->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);controls.remove->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);}
    const QPointer<AudioNodeModel> guard(this);
    connect(controls.enabled,&QCheckBox::toggled,controls.row,[guard,id](bool value){if(guard)guard->set_scalar_input_enabled(id,value);});
    connect(controls.name,&QLineEdit::editingFinished,controls.row,[guard,name=controls.name,id]{if(guard)guard->edit_scalar_input_name(id,name->text());});
    connect(controls.remove,&QPushButton::clicked,controls.row,[guard,id]{if(guard)guard->remove_scalar_input(id);});
}
void AudioNodeModel::append_scalar_input_action(QVBoxLayout* rows,bool inline_form) {
    auto* add=new QPushButton(ui::text("Add input"),rows->parentWidget());add->setObjectName("addScalarInput");
    add->setEnabled(_admission_limits && _numeric->inputs.size()<_admission_limits->max_ports_per_node);rows->addWidget(add);
    const QPointer<AudioNodeModel> guard(this);connect(add,&QPushButton::clicked,add,[guard]{if(guard)guard->add_scalar_input();});
    if(!inline_form)add->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
}
void AudioNodeModel::rebuild_scalar_inputs(QWidget* inputs,bool inline_form) {
    const auto input_children=inputs->findChildren<QWidget*>(QString{},Qt::FindDirectChildrenOnly);
    for(auto* child:input_children)delete child;
    delete inputs->layout();auto* rows=new QVBoxLayout(inputs);rows->setContentsMargins(0,0,0,0);
    if(!_numeric)return;
    const auto metadata=_presentation.value("scalar_inputs").toObject();
    for(const auto& port:_numeric->inputs)append_scalar_input(rows,port.id,metadata.value(QString::number(port.id)).toObject(),inline_form);
    append_scalar_input_action(rows,inline_form);
}
QWidget* AudioNodeModel::scalar_inputs_widget(QWidget* parent,bool inline_form){
    auto* inputs=new QWidget(parent);inputs->setObjectName("scalarInputsEditor");
    inputs->setSizePolicy(inline_form?QSizePolicy::Preferred:QSizePolicy::Ignored,QSizePolicy::Preferred);
    connect(this,&QObject::destroyed,inputs,[inputs]{inputs->setEnabled(false);});
    bind_scalar_input_updates(inputs,inline_form);
    return inputs;
}
void AudioNodeModel::bind_scalar_input_updates(QWidget* inputs,bool inline_form) {
    const QPointer<AudioNodeModel> guard(this);
    auto rebuild=[guard,inputs,inline_form]{if(guard)guard->rebuild_scalar_inputs(inputs,inline_form);};rebuild();
    auto schedule=[inputs,rebuild]{if(inputs->property("scalarRebuildPending").toBool())return;inputs->setProperty("scalarRebuildPending",true);QTimer::singleShot(0,inputs,[inputs,rebuild]{inputs->setProperty("scalarRebuildPending",false);rebuild();});};
    connect(this,&AudioNodeModel::parameter_structure_changed,inputs,schedule);connect(this,&AudioNodeModel::presentation_changed,inputs,schedule);connect(&ui::Language::instance(),&ui::Language::changed,inputs,schedule);
}
void AudioNodeModel::update_widget_style(QWidget *widget) {
    // Native controls inherit the application's palette and Fusion style.
    // Only the custom QtNodes body needs the explicit semantic colors above.
    widget->setAutoFillBackground(true);
    widget->installEventFilter(this);
}
void AudioNodeModel::edit_port_contracts(QWidget* parent) {
    QDialog dialog(parent);dialog.setObjectName("portContractsDialog");ui::bind(&dialog,"windowTitle","Port contracts");dialog.resize(560,620);
    auto* content=new QVBoxLayout(&dialog);auto* scroll=new QScrollArea(&dialog);scroll->setWidgetResizable(true);
    scroll->setWidget(new NodeParameterForm(parameter_model(),false,scroll,true));content->addWidget(scroll);
    auto* close=ui::make<QPushButton>("Close",&dialog);content->addWidget(close);
    connect(close,&QPushButton::clicked,&dialog,&QDialog::accept);dialog.exec();
}
std::pair<QString,QLineEdit*> AudioNodeModel::port_label_editor(QWidget* parent,QtNodes::PortType side,application::editor_graph::PortId port) const {
    const auto key=QString(side==QtNodes::PortType::In?"input%1":"output%1").arg(port);
    auto* edit=new QLineEdit(parent);edit->setObjectName("portLabel_"+key);edit->setMaxLength(256);
    edit->setText(_presentation.value("port_labels").toObject().value(key).toString());
    edit->setPlaceholderText(portCaption(side,port_index(side,port)).replace('\n'," · "));return {key,edit};
}
AudioNodeModel::PortLabelEdits AudioNodeModel::append_port_label_editors(QFormLayout* rows) const {
    PortLabelEdits edits;
    for(const auto side:{QtNodes::PortType::In,QtNodes::PortType::Out})for(const auto& port:side==QtNodes::PortType::In?_numeric->inputs:_numeric->outputs){
        auto editor=port_label_editor(rows->parentWidget(),side,port.id);
        rows->addRow(ui::text(side==QtNodes::PortType::In?"Input port %1":"Output port %1").arg(port.id),editor.second);edits.push_back(editor);
    }
    return edits;
}
void AudioNodeModel::apply_port_labels(const PortLabelEdits& edits) {
    auto presentation=_presentation;auto labels=presentation.value("port_labels").toObject();
    for(const auto& [key,edit]:edits){const auto text=edit->text().trimmed();if(text.isEmpty())labels.remove(key);else labels[key]=text;}
    if(labels.isEmpty())presentation.remove("port_labels");else presentation["port_labels"]=labels;
    if(_presentation_edit)_presentation_edit(presentation);else set_presentation(presentation);
}
namespace {
void append_dialog_buttons(QDialog& dialog,QVBoxLayout* content) {
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    content->addWidget(buttons);
    QObject::connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    QObject::connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
}
}
void AudioNodeModel::edit_port_labels(QWidget* parent) {
    if(!_numeric)return;const QPointer<AudioNodeModel> guard(this);
    QDialog dialog(parent);dialog.setObjectName("portLabelsDialog");ui::bind(&dialog,"windowTitle","Port labels");dialog.resize(560,420);
    auto* content=new QVBoxLayout(&dialog);auto* scroll=new QScrollArea(&dialog);scroll->setWidgetResizable(true);
    auto* body=new QWidget(scroll);auto* rows=new QFormLayout(body);scroll->setWidget(body);content->addWidget(scroll);
    const auto edits=append_port_label_editors(rows);
    append_dialog_buttons(dialog,content);
    if(dialog.exec()==QDialog::Accepted && guard)guard->apply_port_labels(edits);
}
void AudioNodeModel::append_contract_editors(QVBoxLayout* layout,QWidget* container) {
    auto* contracts=ui::make<ui::WrappingButton>("Edit port contracts…",container);
    contracts->setObjectName("editNodeContracts");layout->addWidget(contracts);
    auto* labels=ui::make<ui::WrappingButton>("Edit port labels…",container);
    labels->setObjectName("editPortLabels");layout->addWidget(labels);
    const QPointer<AudioNodeModel> guard(this);
    connect(contracts,&QPushButton::clicked,container,[guard,container]{if(guard)guard->edit_port_contracts(container);});
    connect(labels,&QPushButton::clicked,container,[guard,container]{if(guard)guard->edit_port_labels(container);});
}
QWidget* AudioNodeModel::numeric_inspector(QWidget* parent) {
    auto* container=new QWidget(parent);
    auto* layout=new QVBoxLayout(container);layout->setContentsMargins(0,0,0,0);
    append_contract_editors(layout,container);
    append_view_axis_editors(layout,container);
    layout->addWidget(numeric_parameter_widget(container));
    return container;
}
void AudioNodeModel::append_view_axis_editors(QVBoxLayout* layout,QWidget* owner) {
    const bool piano=_kind=="PianoView";
    if(!piano && _kind!="FFTView" && _kind!="AudioLineView" && _kind!="AudioPointView" &&
        _kind!="AudioBarView" && _kind!="AudioPieView")return;
    auto* fields=new QFormLayout;
    fields->setRowWrapPolicy(QFormLayout::WrapAllRows);
    fields->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    if(piano)append_view_axis_editor(fields,owner,"first_midi","First MIDI note",127,0,21);
    else {
        append_view_axis_editor(fields,owner,"bin_hz","Frequency step, Hz",UINT32_MAX,6,0);
        append_view_axis_editor(fields,owner,"first_bin","First bin index",UINT32_MAX,0,0);
    }
    layout->addLayout(fields);
}
static QDoubleSpinBox* add_view_axis_field(QFormLayout* fields,QWidget* owner,const QString& name,
    const char* title,double maximum,int decimals,double value) {
    auto* input=new QDoubleSpinBox(owner);
    input->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    input->setObjectName(name);
    input->setRange(0,maximum);
    input->setDecimals(decimals);
    input->setValue(value);
    auto* label=ui::make<QLabel>(title,owner);
    label->setWordWrap(true);label->setBuddy(input);
    fields->addRow(label,input);
    return input;
}
void AudioNodeModel::append_view_axis_editor(QFormLayout* fields,QWidget* owner,const char* key,
    const char* title,double maximum,int decimals,double fallback) {
    const auto name=QString::fromLatin1(key);
    auto* input=add_view_axis_field(fields,owner,name,title,maximum,decimals,_presentation.value(name).toDouble(fallback));
    connect(this,&AudioNodeModel::presentation_changed,input,[this,input,name,fallback] {
        const QSignalBlocker blocked(input);
        input->setValue(_presentation.value(name).toDouble(fallback));
    });
    const QPointer<AudioNodeModel> guard(this);
    connect(input,&QDoubleSpinBox::valueChanged,owner,[guard,name](double value) {
        if(!guard)return;
        auto options=guard->_presentation;
        options[name]=value;
        if(guard->_presentation_edit)guard->_presentation_edit(options);else guard->set_presentation(options);
    });
}
QWidget* AudioNodeModel::parameter_widget(QWidget* parent) {
    if(!_numeric_load_error.isEmpty()){auto* error=new QLabel(_numeric_load_error,parent);error->setWordWrap(true);return error;}
    if(_numeric)return numeric_inspector(parent);
    auto* error=ui::make<QLabel>("Unsupported numeric draft version",parent);error->setWordWrap(true);return error;
}
QVBoxLayout* AudioNodeModel::create_embedded_body() {
    _widget = new QWidget;
    _widget->setObjectName("pipelineNodeBody");
    if(_kind=="Fs")ui::bind(_widget,"toolTip","Sampling frequency, Hz");
    update_widget_style(_widget);
    // Equal embedded-body width; QtNodes still adds the actual port/caption
    // bounds independently, so semantic port labels remain fully visible.
    _widget->setFixedWidth(240);
    auto *layout = new QVBoxLayout(_widget);
    layout->setContentsMargins(8,8,8,8);
    layout->setSpacing(6);
    return layout;
}
void AudioNodeModel::add_embedded_summary(QVBoxLayout* layout) {
    auto* summary=new QLabel(_widget);summary->setObjectName("pipelineOperationSummary");summary->setWordWrap(true);summary->setText(operation_summary());layout->addWidget(summary);
    const QPointer<AudioNodeModel> modelGuard(this);const QPointer<QLabel> summaryGuard(summary);
    auto refreshSummary=[modelGuard,summaryGuard]{if(!modelGuard || !summaryGuard)return;const auto text=modelGuard->operation_summary();if(summaryGuard->text()!=text)summaryGuard->setText(text);};
    connect(this,&AudioNodeModel::parameter_values_changed,summary,refreshSummary);connect(this,&AudioNodeModel::parameter_structure_changed,summary,refreshSummary);connect(this,&AudioNodeModel::presentation_changed,summary,refreshSummary);connect(&ui::Language::instance(),&ui::Language::changed,summary,refreshSummary);
}
void AudioNodeModel::initialize_embedded_activity() {
    _processing_activity=new QLabel(_widget);_processing_activity->setObjectName("pipelineNodeActivity");
    _processing_activity->setTextFormat(Qt::PlainText);_processing_activity->hide();
    set_processing_activity(_activity_measured,_activity_active,_activity_hz);
    connect(&ui::Language::instance(),&ui::Language::changed,this,[this]{set_processing_activity(_activity_measured,_activity_active,_activity_hz);});
 }
QWidget* AudioNodeModel::embeddedWidget() {
    if(_kind=="Reroute" || _kind=="ArrayLength" || (numeric_editor::is_graph_view(_kind) && !scalar_view_kind(_kind)))return nullptr;
    if(_widget)return _widget;
    BARELIEF_PROFILE_FUNCTION();
    auto* layout=create_embedded_body();initialize_embedded_activity();add_embedded_summary(layout);
    if(_numeric)ensure_inline_parameter_form();else layout->addWidget(parameter_widget(_widget));
    return _widget;
}
void AudioNodeModel::ensure_inline_parameter_form() {
    if(!_widget || !_numeric || _inline_form)return;
    if(!numeric_editor::has_primary_parameters(_kind) && _presentation.value("inline_parameters").toArray().isEmpty())return;
    BARELIEF_PROFILE_FUNCTION();
    _inline_form=numeric_parameter_widget(_widget,true);
    _widget->layout()->addWidget(_inline_form);
}
namespace {
bool retain_preview_sequence(AudioNodeModel::DiagnosticPreview& value,const AudioNodeModel::DiagnosticPreview& previous) {
    if(value.sequence_seen && previous.sequence_seen &&
       std::tie(value.producer_epoch,value.generation,value.sequence)<=std::tie(previous.producer_epoch,previous.generation,previous.sequence))return false;
    if(!value.history_storage_revision)value.history_storage_revision=previous.history_storage_revision;
    if(!value.sequence_seen && !value.sequence_reset) {
        value.producer_epoch=previous.producer_epoch;value.generation=previous.generation;
        value.sequence=previous.sequence;value.sequence_seen=previous.sequence_seen;
    }
    return true;
}
bool admit_preview_replacement(AudioNodeModel::DiagnosticPreview& value,const AudioNodeModel::DiagnosticPreview& previous) {
    const pipeline::DeliveryStamp current_fence{value.revision,value.epoch},previous_fence{previous.revision,previous.epoch};
    if(pipeline::delivery_precedes(current_fence,previous_fence))return false;
    if(current_fence!=previous_fence)return true;
    using pipeline::HistoryStorageOrder;
    const auto order=pipeline::history_storage_order(value.history_storage_revision,current_fence,
        previous.history_storage_revision,previous_fence);
    if(order==HistoryStorageOrder::Older)return false;
    if(order==HistoryStorageOrder::Newer)return true;
    return retain_preview_sequence(value,previous);
}
}
bool AudioNodeModel::publish_preview(DiagnosticPreview value) {
    auto existing=std::find_if(_diagnostics.begin(),_diagnostics.end(),[&](const auto& p){return p.direction==value.direction && p.port==value.port;});
    if(existing!=_diagnostics.end()) {
        if(!admit_preview_replacement(value,*existing))return false;
        *existing=std::move(value);
    } else _diagnostics.push_back(std::move(value));
    update_previews();return true;
}
namespace {
AudioNodeModel::DiagnosticPreview preview_description(const pipeline::DeliveredNumericFrame& delivery,const application::editor_graph::ProcessingPort& port) {
    AudioNodeModel::DiagnosticPreview result;
    result.direction=application::editor_graph::PortDirection(delivery.context->endpoint.direction);result.port=delivery.context->endpoint.port;
    result.epoch=delivery.delivery.epoch;result.revision=delivery.delivery.graph_revision;
    result.description=numeric_editor::port_caption(port);return result;
}
void preview_stamp(AudioNodeModel::DiagnosticPreview& result,const pipeline::SessionFrameStamp& stamp,std::uint64_t sequence) {
    result.producer_epoch=stamp.producer_epoch;result.generation=stamp.generation;result.sequence=sequence;result.sequence_seen=true;
}
QString preview_count_source(application::editor_numeric::Axis axis) {
    switch(axis){case application::editor_numeric::Axis::Sample:return "Samples";case application::editor_numeric::Axis::Bin:return "Bins";case application::editor_numeric::Axis::Band:return "Bands";default:return "Values";}
}
bool finite_literal(const application::editor_numeric::NumericLiteral& literal) {
    return std::visit([](auto value){if constexpr(std::is_floating_point_v<decltype(value)>)return std::isfinite(value);else return true;},literal);
}
void set_preview_count_source(const application::editor_numeric::NumericContract& contract,
                              const pipeline::SessionNumericValue& first,
                              AudioNodeModel::DiagnosticPreview& result) {
    result.count_source=preview_count_source(contract.shape.axes[0]);
    if(contract.quantity==application::editor_numeric::Quantity::FilledFrameCount &&
       result.count==1 && std::holds_alternative<std::uint64_t>(first)) {
        result.count_source="Frames";
        result.count=std::get<std::uint64_t>(first);
    }
}
bool read_numeric_preview(const pipeline::SessionFrame& frame,const pipeline::SessionFrameDescription& dimensions,
                          const application::editor_numeric::NumericContract& contract,AudioNodeModel::DiagnosticPreview& result) {
    if(dimensions.ring_history)return false;
    result.count=std::uint64_t(dimensions.extents[0])*dimensions.extents[1]*dimensions.planes;
    const auto first=frame.number(0);
    if(result.count && (!first || !finite_literal(*first)))return false;
    if(first)result.exact_value=QString::fromStdString(pipeline::exact_scalar_text(*first));
    set_preview_count_source(contract,first.value_or(pipeline::SessionNumericValue{}),result);
    return true;
}
void read_history_preview(const pipeline::DeliveredNumericHistoryRow& row,const pipeline::SessionContract& history,
                          AudioNodeModel::DiagnosticPreview& result) {
    const auto& frame=row.compact.frame;
    if(row.compact.status!=pipeline::SessionStatus::ok || !frame || !frame.matches_physical_history_row(history))return;
    const auto stamp=frame.stamp();
    if(!stamp.available)return;
    preview_stamp(result,stamp,row.accepted_row_ordinal);
    result.history_storage_revision=row.compact.history_storage_revision;
    result.available=true;result.count=row.filled_count;
}
bool read_history_event(const pipeline::DeliveredNumericHistoryRow& row,const pipeline::SessionContract& history,
                        AudioNodeModel::DiagnosticPreview& result) {
    if(row.event==pipeline::NumericHistoryEvent::Row)read_history_preview(row,history,result);
    else if(row.event==pipeline::NumericHistoryEvent::Empty || row.event==pipeline::NumericHistoryEvent::Reset) {
        if(row.filled_count!=0)return false;
        result.available=true;result.sequence_reset=true;result.history_storage_revision=row.compact.history_storage_revision;
    }
    return true;
}
}
const application::editor_graph::ProcessingPort* AudioNodeModel::preview_port(const pipeline::DeliveredNumericFrame& delivery) const {
    if(!_numeric || !delivery.context || delivery.context->endpoint.node!=_numeric->id)return nullptr;
    const auto& endpoint=delivery.context->endpoint;
    const auto kind=application::editor_graph::node_kind(_numeric->kind);
    if(endpoint.direction==pipeline::PortDirection::Input &&
       (!kind || application::editor_graph::node_role(*kind)!=application::editor_graph::NodeRole::Sink))return nullptr;
    const auto& ports=endpoint.direction==pipeline::PortDirection::Output?_numeric->outputs:_numeric->inputs;
    const auto port=std::find_if(ports.begin(),ports.end(),[&](const auto& candidate){return candidate.id==endpoint.port && pipeline::PortDirection(candidate.direction)==endpoint.direction;});
    if(port==ports.end() || !port->contract || !delivery.context->contract || !port->contract.session_contract().matches(delivery.context->contract))return nullptr;
    return &*port;
}
QString AudioNodeModel::preview_failure(pipeline::SessionStatus status) const {
    if(status==pipeline::SessionStatus::overflow)return "Range overflow";
    if(status!=pipeline::SessionStatus::invalid_argument)return {};
    if(_kind=="NoteSpectrum" || _kind=="BroadbandRow" || _kind=="MusicalSpectrogram")return "Input spectrum must contain finite nonnegative values. Check correction coefficients and array operation.";
    return "Precision or value rejected";
}
bool AudioNodeModel::read_preview_value(const pipeline::SessionFrame& frame,
    const application::editor_graph::OwnedProcessingContract& declared,DiagnosticPreview& result) const {
    const auto shape=frame.description();
    if(!shape || !frame.matches_physical(declared.session_contract()))return false;
    const auto contract=declared.view();
    if(const auto* numeric=std::get_if<application::editor_numeric::NumericContract>(&contract))
        return read_numeric_preview(frame,*shape,*numeric,result);
    result.count=shape->structured_bytes;result.count_source="Bytes";return true;
}
bool AudioNodeModel::preview(const pipeline::DeliveredNumericFrame& delivery) {
    const auto* port=preview_port(delivery);if(!port)return false;
    auto result=preview_description(delivery,*port);result.failure=preview_failure(delivery.status);
    if(delivery.status!=pipeline::SessionStatus::ok || !delivery.frame)return publish_preview(std::move(result));
    const auto stamp=delivery.frame.stamp();preview_stamp(result,stamp,stamp.sequence);
    result.timestamp_ticks=stamp.timestamp_ticks;
    if(stamp.available)result.available=read_preview_value(delivery.frame,port->contract,result);
    return publish_preview(std::move(result));
}
bool AudioNodeModel::preview(const pipeline::DeliveredNumericHistoryRow& row) {
    using namespace application::editor_numeric;
    const auto& delivery=row.compact;
    const auto* port=preview_port(delivery);if(!port)return false;
    const auto contract=port->contract.view();const auto* history=std::get_if<NumericContract>(&contract);
    if(!history || history->semantic!=Semantic::History ||
       (history->shape.rank!=Rank::Matrix && history->shape.rank!=Rank::Vector) ||
       row.capacity!=history->shape.extents[0].maximum || row.filled_count>row.capacity)return false;
    auto result=preview_description(delivery,*port);
    result.count_source=history->shape.rank==Rank::Vector?"Values":"Frames";
    if(!read_history_event(row,port->contract.session_contract(),result))return false;
    return publish_preview(std::move(result));
}
namespace {
bool valid_history_snapshot(const pipeline::SessionFrame& frame,const pipeline::SessionContract& contract,
                            std::uint64_t ordinal,std::uint64_t filled_count) {
    const auto data=frame.description();
    const auto expected=contract.numeric();
    return data && expected && frame.matches_physical(contract) &&
        data->extents[0]==expected->extents[0].maximum && filled_count<=data->extents[0] && ordinal>=filled_count;
}
}
bool AudioNodeModel::preview_history_snapshot(const pipeline::DeliveredNumericFrame& delivery,std::uint64_t ordinal,std::uint64_t filled_count) {
    using namespace application::editor_numeric;
    const auto* port=preview_port(delivery);if(!port)return false;
    const auto declared=port->contract.view();const auto* history=std::get_if<NumericContract>(&declared);
    if(!history || history->semantic!=Semantic::History ||
       (history->shape.rank!=Rank::Matrix && history->shape.rank!=Rank::Vector))return false;
    auto result=preview_description(delivery,*port);
    result.count_source=history->shape.rank==Rank::Vector?"Values":"Frames";
    if(delivery.status!=pipeline::SessionStatus::ok || !delivery.frame)return publish_preview(std::move(result));
    return publish_history_snapshot_preview(delivery,port->contract.session_contract(),std::move(result),ordinal,filled_count);
}
bool AudioNodeModel::publish_history_snapshot_preview(const pipeline::DeliveredNumericFrame& delivery,
    const pipeline::SessionContract& history,DiagnosticPreview result,std::uint64_t ordinal,std::uint64_t filled_count) {
    if(!valid_history_snapshot(delivery.frame,history,ordinal,filled_count))return false;
    const auto stamp=delivery.frame.stamp();
    if(!stamp.available)return publish_preview(std::move(result));
    result.available=true;result.count=filled_count;
    preview_stamp(result,stamp,ordinal);
    result.history_storage_revision=delivery.history_storage_revision;
    return publish_preview(std::move(result));
}

void AudioNodeModel::set_preview_activity(const QString& status_key) {if(_preview_activity==status_key)return;_preview_activity=status_key;if(!status_key.isEmpty())_diagnostics.clear();update_previews();}
void AudioNodeModel::set_processing_activity(bool measured,bool active,double calls_hz) {
    const bool changed=_activity_measured!=measured || _activity_active!=active;
    _activity_measured=measured;_activity_active=active;_activity_hz=std::isfinite(calls_hz)?std::max(0.,calls_hz):0.;
    if(changed)emit activity_changed();
    if(!_processing_activity)return;
    refresh_processing_activity_label(measured,active);
}
void AudioNodeModel::refresh_processing_activity_label(bool measured,bool active) {
    const auto text=ui::text(!measured?"Activity: awaiting measurement":active?"Activity: processing":"Activity: no processing in interval");
    // A fixed status changes only when activity changes, never for every frame.
    if(_processing_activity->text()!=text)_processing_activity->setText(text);
    const auto tip=ui::text("Measured node executions: %1 Hz").arg(measured?QString::number(_activity_hz,'f',1):QStringLiteral("—"));
    if(_processing_activity->toolTip()!=tip)_processing_activity->setToolTip(tip);
    if(_widget)_widget->setToolTip(_kind=="Fs"?ui::text("Sampling frequency, Hz"):text+QStringLiteral("\n")+tip);
}
void AudioNodeModel::clear_preview() { _diagnostics.clear();update_previews(); }
QWidget *AudioNodeModel::preview_widget(QWidget *parent,bool compact) {
    auto *card=new NodePreviewCard(parent);
    card->set_compact(compact);
    _previews.append(card);
    update_previews();
    return card;
}
AudioNodeModel::DiagnosticPreview AudioNodeModel::preview_for_port(const application::editor_graph::ProcessingPort& port) const {
    auto found=std::find_if(_diagnostics.begin(),_diagnostics.end(),[&](const auto& p){
        return p.direction==port.direction && p.port==port.id;
    });
    DiagnosticPreview value;
    if(found!=_diagnostics.end())value=*found;
    value.direction=port.direction;value.port=port.id;
    value.description=numeric_editor::port_caption(port);
    if(port.contract) {
        const auto contract=port.contract.view();
        const auto* numeric=std::get_if<application::editor_numeric::NumericContract>(&contract);
        if(numeric && numeric->channel_order.size()>1 && !value.exact_value.isEmpty())
            value.description+=QStringLiteral(" · ")+ui::text("Channel %1").arg(numeric->channel_order[0]);
    }
    return value;
}
void AudioNodeModel::update_previews() {
    update_diagnostic_error();
    _previews.removeIf([](const auto& card){return card.isNull();});
    if(_previews.isEmpty())return;
    std::vector<DiagnosticPreview> values;
    application::editor_graph::ResolvedProcessingNode resolved;
    if(_numeric && application::editor_graph::resolve_processing_node(*_numeric,numeric_editor::limits(),resolved))
        for(const auto& port:resolved.role==application::editor_graph::NodeRole::Sink?_numeric->inputs:_numeric->outputs)
            values.push_back(preview_for_port(port));
    for(auto card:std::as_const(_previews))
        if(card) card->set_data(values,_numeric && _numeric->enabled,_preview_activity);
}
void AudioNodeModel::update_diagnostic_error() {
    QString errors;for(const auto& p:_diagnostics)errors+=p.failure;
    if(errors!=_diagnostic_error_key){_diagnostic_error_key=errors;emit diagnostics_changed();}
}
QString AudioNodeModel::diagnostic_failure(application::editor_graph::PortDirection direction,application::editor_graph::PortId port) const {
    for(const auto& p:_diagnostics)if(p.direction==direction && p.port==port)return p.failure.isEmpty()?QString{}:ui::text(p.failure.toUtf8().constData());
    return {};
}
unsigned AudioNodeModel::grouped_channels(QtNodes::PortType side) const {
    if(!_numeric)return 0;
    if(_kind=="InputSelector" && side==QtNodes::PortType::In)return unsigned(application::editor_graph::data_outputs(*_numeric).size());
    if(_kind=="Switch" && side==QtNodes::PortType::Out)return std::get<application::editor_graph::RouteProcessingParameters>(_numeric->parameters).channels_per_stream;
    return 0;
}
QString AudioNodeModel::stream_name(unsigned group) const {
    const auto names=_presentation.value("stream_names").toArray();const auto name=group<unsigned(names.size())?names[int(group)].toString().trimmed():QString{};
    return name.isEmpty()?ui::text("Stream %1").arg(group+1):name;
}
namespace {
QString selected_choice_text(const NodeParameterModel::Field& field,
                             const NodeParameterModel::Value& value) {
    const auto option=std::find_if(field.options.begin(),field.options.end(),
        [&](const auto& item){return item.value==value;});
    if(option==field.options.end())return {};
    auto text=option->translate?ui::text(option->label.toUtf8().constData()):option->label;
    for(const auto& argument:option->label_arguments)text=text.arg(argument);
    return text;
}
QString selected_field_text(const NodeParameterModel::Field& field) {
    const auto value=field.read();
    if(const auto* literal=std::get_if<application::editor_numeric::NumericLiteral>(&value))return numeric_editor::literal_text(*literal);
    const auto* integer=std::get_if<int>(&value);if(!integer)return {};
    if(field.editor!=NodeParameterModel::Editor::Choice)return QString::number(*integer);
    return selected_choice_text(field,value);
}
QString port_sample_rate(const std::vector<application::editor_graph::ProcessingPort>& ports) {
    if(ports.empty() || !ports[0].contract)return QStringLiteral("?");
    const auto contract=ports[0].contract.view();const auto* numeric=std::get_if<application::editor_numeric::NumericContract>(&contract);
    return numeric && numeric->clock.sample_rate?QString::number(numeric->clock.sample_rate):QStringLiteral("?");
}
}
QString AudioNodeModel::field_summary(const QString& key,bool caption) const {
    const auto* field=parameter_model()->field(key);if(!field || !field->read)return {};
    const auto text=selected_field_text(*field);if(text.isEmpty())return {};
    return caption?ui::text(field->label.toUtf8().constData())+QStringLiteral(": ")+text:text;
}
QString AudioNodeModel::routing_summary() const {
    if(_kind=="InputSelector")return ui::text("Selected stream: %1").arg(stream_name(unsigned(selected_input())))+QStringLiteral(" · ")+ui::text("Values per stream: %1").arg(application::editor_graph::data_outputs(*_numeric).size());
    if(_kind=="Switch")return ui::text("Selected stream: %1").arg(stream_name(std::get<application::editor_graph::RouteProcessingParameters>(_numeric->parameters).selected))+QStringLiteral(" · ")+ui::text("Channels: %1").arg(application::editor_graph::data_inputs(*_numeric).size());
    if(_kind=="Mixer")return ui::text("Inputs: %1").arg(application::editor_graph::data_inputs(*_numeric).size())+QStringLiteral(" · ")+ui::text(std::get<application::editor_graph::MixerProcessingParameters>(_numeric->parameters).mode==application::editor_graph::MixerMode::WeightedMean?"Normalized proportions":"Mixing operation");
    return {};
}
QString AudioNodeModel::parameter_operation_summary() const {
    if(_kind=="Window")return field_summary("size",true);
    if(_kind=="FrameBuffer")return field_summary("size",true)+QStringLiteral(" · ")+field_summary("hop_samples",true);
    if(_kind=="WindowFunction" || _kind=="MatrixWindowFunction")return field_summary("function",false);
    if(_kind=="MatrixCenter")return field_summary("method",false);
    if(_kind=="MatrixFFT")return field_summary("fft_size",true);
    if(_kind=="MatrixRow")return field_summary("row",true);
    return {};
}
QString AudioNodeModel::processing_summary() const {
    if(_kind=="PcmResampler")return ui::text("Sample rate, Hz")+QStringLiteral(": ")+port_sample_rate(_numeric->inputs)+QStringLiteral(" → ")+port_sample_rate(_numeric->outputs);
    if(_kind=="PcmSilence")return field_summary("threshold_db",true);
    if(_kind=="Spectrogram" || _kind=="NumberAccumulator")
        return ui::text(_kind=="NumberAccumulator"?"History capacity, values":"History capacity, frames")+QStringLiteral(": ")+
            QString::number(std::get<application::editor_graph::HistoryProcessingParameters>(_numeric->parameters).capacity);
    return parameter_operation_summary();
}
QString AudioNodeModel::operation_summary() const {
    if(!_numeric)return {};
    if(_kind=="AudioSource")return ui::text(numeric_editor::capture_source_kind(*_numeric)==0?"Loopback":"Microphone")+QStringLiteral(" · ")+ui::text("Saved outputs: %1").arg(application::editor_graph::data_outputs(*_numeric).size());
    if(_kind=="SignalGenerator")return ui::text("Oscillators: %1").arg(std::get<application::editor_graph::SignalGeneratorProcessingParameters>(_numeric->parameters).oscillators.size());
    const auto route=routing_summary();return route.isEmpty()?processing_summary():route;
}
namespace {
QString static_node_caption(const QString& kind) {
    static const QMap<QString,const char*> names{
        {"AbsoluteValue","Absolute value"},
        {"SpectralNovelty","Spectral novelty"},
        {"NormalizedFeatureFusion","Fuse normalized features"},
        {"AdaptiveOnsetSelection","Adaptive onset selection"},
        {"OnsetEvents","Onset events"},
        {"ActivationPeakSequence","Peaks in activation sequence"},
        {"SpectralDifferenceSequence","Spectral difference sequence"},
        {"InformationGain","Information gain"},
        {"ErbFilterBank","ERB filter bank"},
        {"BeatAgreement","Beat sequence agreement"},
        {"BandTempoFeatures","Tempo features by band"},
        {"PeriodPhaseTicks","Beat ticks from period and phase"},
        {"PeriodicPhaseResponse","Periodic phase response"},
        {"FrameSilencePolicy","Handle silent frames"},
        {"LagObservationPool","Pool lag observations"},
        {"TickSequenceRefinement","Refine beat tick sequence"},
        {"LagTempoVote","Tempo voting by lag"},
        {"LoopLengthFit","Fit loop length"},
        {"SpectralBandRatios","Spectral band energy ratios"},
        {"FrequencyBandEnergy","Frequency band energy"},
        {"BeatBandSalience","Beat salience by band"},
        {"OnsetBacktrack","Backtrack onsets to minima"},
        {"BeatStateSequence","Beat tracking with an HMM"},
        {"DownbeatStateSequence","Downbeat tracking with an HMM"},
        {"BarStateSequence","Bar tracking with an HMM"},
        {"GaussianMixtureScore","Gaussian mixture scoring"},
        {"PatternStateSequence","Rhythm pattern tracking"},
        {"BeatFeatureSynchronization","Align features to beats"},
        {"ModelPredictionSelection","Select model prediction"},
        {"TempoProbabilityHistogram","Tempo probability histogram"},
        {"PolarNovelty","Novelty from magnitude and phase"},
        {"HistogramOnset","Histogram-based onset feature"},
        {"SpectralWhitening","Spectral whitening"},
        {"SpectralRmsFlux","Spectral RMS flux"},
        {"SpectralOnset","Spectral onset feature"},
        {"BufferedMaximum","Sliding maximum"},
        {"CausalAverage","Causal moving average"},
        {"BufferedBandFlux","Band flux with buffered reference"},
        {"ContrastPeakPicker","Pick peaks by contrast"},
        {"ContrastPeakAccumulator","Accumulate peaks by contrast"},
        {"ContextBeatTracker","Contextual beat tracker"},
        {"PulseTrainScoring","Pulse train scoring"},
        {"LagTempoConsensus","Tempo consensus across lags"},
        {"FourierTempoCandidates","Tempo candidates from Fourier analysis"},
        {"WeightedTempoHistogram","Weighted tempo histogram"},
        {"FrameTempoPath","Tempo trajectory by frame"},
        {"BeatIntervalHistogram","Beat interval histogram"},
        {"HarmonicTempoCandidates","Harmonic tempo candidates"},
        {"TempoChangeSections","Tempo change regions"},
        {"DetrendedFluctuation","Detrended fluctuation analysis"},
        {"EssentiaSharedFeatures","Shared rhythm features"},
        {"EssentiaSharedOnsetRate","Onset rate"},
        {"EssentiaSharedPulseTempo","Tempo from pulse train"},
        {"EssentiaSharedLegacy","Legacy beat tracker"},
        {"EssentiaSharedLoopDecision","Select loop tempo"},
        {"EssentiaSharedTrajectory","Rhythm trajectory"},
        {"EssentiaSharedDanceability","Danceability estimate"},
        {"AdaptedBTrackOnset","Adapted onset strength"},
        {"AdaptedBTrackHistory","Adapted onset history"},
        {"AdaptedBTrackHistoryResample","Resample adapted onset history"},
        {"AdaptedBTrackCombObservation","Adapted tempo observations"},
        {"AdaptedBTrackBeatDecision","Adapted beat tracking (BTrack)"},
        {"EssentiaAdaptedBandNovelty","Adapted novelty by band"},
        {"EssentiaAdaptedFixedTempo","Adapted fixed tempo estimation"},
        {"EssentiaAdaptedNoveltyHistogram","Adapted novelty tempo histogram"},
        {"EssentiaAdaptedBandEmphasis","Adapted band emphasis"},
        {"ActivationPeakMatrix","Peaks in activation matrix"},
        {"OnsetStrengthSequence","Onset strength sequence"},
        {"OnsetDetection","Detect onsets in envelope"},
        {"TempoRatios","Tempo ratios"},
        {"EnvelopeLocalPulse","Local pulse from envelope"},
        {"TempoAnalysis","Tempo candidate analysis"},
        {"AdaptedBeatTrackingSequence","Adapted beat tracking (madmom)"},
        {"AdaptedCrfBeatSequence","Adapted CRF beat tracking"},
        {"TempogramSequence","ACF and Fourier tempograms"},
        {"OnsetMagnitude","Prepare magnitudes for onset detection"},
        {"AxisMaximum","Maximum along axis"},
        {"AxisSum","Sum along axis"},
        {"ArrayGather","Select by indices"},
        {"NumericMap","Numeric mapping"},
        {"OrderedPeaks","Ordered local peaks"},
        {"Clamp","Clamp values"},
        {"LinearExpansion","Linear expansion"},
        {"QuantileMask","Quantile mask"},
        {"BTrackAdaptiveThreshold","Adaptive onset threshold"},
        {"BTrackCombResponse","Tempo comb response"},
        {"AdaptivePeakPicker","Adaptive peak detection"},
        {"BTrackBeatDecision","BTrack beat tracking"},
        {"BTrackCombObservation","BTrack tempo observations"},
        {"BTrackHistory","Onset history for tempo"},
        {"BTrackHistoryResample","Resample onset history"},
        {"BTrackOnset","BTrack onset strength"},
        {"BeatIntervalSummary","Beat intervals and tempo"},
        {"BeatTrackingSequence","Beat grid tracking"},
        {"ContextBeatSequence","Beat context tracking"},
        {"CrfBeatSequence","CRF beat tracking"},
        {"EssentiaAgreement","Compare beat candidates"},
        {"EssentiaCandidateInputs","Group rhythm candidates"},
        {"EssentiaErbRows","ERB band analysis"},
        {"EssentiaInformationRows","Spectral information gain"},
        {"EssentiaNoveltyRows","Spectral change analysis"},
        {"EssentiaOnsetRows","Essentia onset curves"},
        {"HarmonicComb","Harmonic comb"},
        {"OnsetDecision","Onset event detection"},
        {"OnsetDescriptor","Spectral onset descriptor"},
        {"PcmSilence","Silence detection"},
        {"PeriodPath","Period sequence estimation"},
        {"RenewalBeatDecoder","Decode beat times"},
        {"AudioSource","Audio source"},
        {"Window","Sliding window"},
        {"WindowFunction","Window function"},
        {"WindowView","Audio vector graph"},
        {"WindowedView","Audio vector graph"},
        {"WindowFunctionView","Audio vector graph"},
        {"TestSignal","Test signal"},
        {"SignalGenerator","Signal generator"},
        {"SampleClock","Synchronization"},
        {"Mixer","Mixer"},
        {"Reroute","Routing point"},
        {"Fs","Sample rate"},
        {"UInt32Constant","Integer value"},
        {"ArrayLength","Array size"},
        {"FilterMatrixProjection","Filter bank projection"},
        {"LogCompression","Logarithmic scaling"},
        {"RecursiveFilter","Recursive filter"},
        {"DirectCorrelation","Correlation by lag"},
        {"InverseFourier","Inverse Fourier"},
        {"VectorNormalize","Normalize values"},
        {"TemporalFrameSequence","Split into analysis frames"},
        {"CurveInterpolation","Curve interpolation"},
        {"CombFilterBank","Comb filter bank"},
        {"ValueHistogram","Value histogram"},
        {"InterpolatedPeaks","Refine peak locations"},
        {"SameConvolution","Convolution"},
        {"SampleRate","Signal sample rate"},
        {"SpectrumMerge","Spectrum merge"},
        {"SpectrumGain","Spectrum scaling"},
        {"BarkWeighting","Bark weighting"},
        {"Mel","Mel"},
        {"Spectrogram","Array accumulator"},
        {"NumberAccumulator","Number accumulator"},
        {"FFTView","Audio vector graph"},
        {"MelView","Audio vector graph"},
        {"AudioView","Audio vector graph"},
        {"SpectrogramView","Audio matrix graph"},
        {"WLED","WLED"},
        {"Splitter","Splitter"},
        {"Switch","Output switch"},
        {"Gate","Gate"},
        {"ScalarReduce","Signal measurement"},
        {"ScalarView","Value graph"},
        {"ScalarMetricsView","Scalar values"},
        {"ScalarSignedBarView","Signed scalar bars"},
        {"VectorLineView","Line graph"},
        {"VectorPointView","Point graph"},
        {"VectorBarView","Bar graph"},
        {"VectorPieView","Pie graph"},
        {"MatrixImageView","Matrix image"},
        {"MatrixSurfaceView","Matrix surface"},
        {"AudioLineView","Audio line graph"},
        {"AudioPointView","Audio point graph"},
        {"AudioBarView","Audio bar graph"},
        {"AudioPieView","Audio pie graph"},
        {"ClassicSpectrogramView","Classical spectrogram 2D"},
        {"CompactSpectrogramView","Compact spectrogram 2D: frequencies and notes"},
        {"AudioImageView","2D spectrogram"},
        {"AudioSurfaceView","3D spectrogram"},
        {"WLEDEncode","WLED packet encoder"},
        {"WLEDOutput","WLED network output"},
        {"ChannelComparison","Channel comparison"},
        {"MatrixTranspose","Matrix transpose"},
        {"MatrixCenter","Matrix row centering"},
        {"MatrixAutocorrelation","Linear autocorrelation of rows"},
        {"TempoEvidence","Tempo evidence"},
        {"OnsetStrength","Onset strength (S input)"},
        {"SpectralFlux","Spectral flux"},
        {"ComplexSpectralDifference","Complex spectral difference"},
        {"PhaseDeviation","Phase deviation"},
        {"HighFrequencyContent","High frequency content"},
        {"PowerToDb","Power logarithm (dB)"},

        {"TempoEstimate","Tempo estimation"},
        {"DynamicBeatPath","Beat grid"},
        {"MatrixWindowFunction","Matrix window function"},
        {"MatrixFFT","Matrix row FFT"},
        {"MatrixRow","Matrix row selector"},
        {"IndexExtract","Extract values"},
        {"PcmResampler","PCM resampler"},
        {"RFFT","Real FFT (complex)"},
        {"Fourier","Fourier (complex input)"},
        {"RealFourier","Real Fourier"},
        {"FrameBuffer","Sample frame buffer"},
        {"FrameStride","Frame update cadence"},{"FeatureAggregate","Feature aggregation"},
        {"ArrayFill","Array coefficients"},
        {"AmplitudePhase","Spectrum amplitude and phase"},
        {"WindowGain","Window coefficient sum"},
        {"BroadbandRow","Broadband row"},
        {"RhythmFeatures","Rhythm features (R4 diagnostic)"},
        {"RhythmAnalyzer","Rhythm analyzer (experimental)"},
        {"PianoView","Piano: note activity"},
        {"NoteSpectrum","Note spectrum"},
        {"ArrayConcat","Join arrays"},
        {"FrequencyStep","Frequency step"},
        {"Number","Number"},
        {"ComplexPolar","Complex to polar"},
        {"SpectrumAmplitude","Spectral amplitude"},
        {"SpectrumPeak","Spectrum peak"},
        {"SpectrumProjection","Spectral projection"},
        {"BroadbandFeatures","Broadband features"},
        {"NoteSalience","Note salience (experimental)"},
        {"MusicalSpectrogram","Musical spectrogram row"},
        {"SpectralQuantize","Feature quantization"},
        {"NetworkInput","BDSP input (TCP)"},
        {"NetworkOutput","BDSP socket output"},
        {"InputSelector","Input switch"},
        {"Converter","Numeric converter"}};
    return ui::text(names.contains(kind)?names.value(kind):kind.toUtf8().constData());
}
QString normalizer_caption(const application::editor_graph::ConfiguredProcessingNode* node) {
    if(node && !node->inputs.empty()){
        const auto data=node->inputs[0].contract.view();const auto* numeric=std::get_if<application::editor_numeric::NumericContract>(&data);
        if(numeric && numeric->quantity==application::editor_numeric::Quantity::SpectrumPeakAmplitude)return ui::text("Amplitude normalizer");
    }
    return ui::text("Frequency profile normalizer");
}
}
QString AudioNodeModel::caption() const {
    const auto custom=numeric_editor::presentation_label(_presentation);
    if(_kind=="AudioSource" && _numeric)return (custom.isEmpty()?ui::text("Audio source"):custom)+QStringLiteral(" · ")+ui::text(numeric_editor::capture_source_kind(*_numeric)==0?"Loopback":"Microphone");
    if(!custom.isEmpty())return custom;
    if(_kind=="Fs")return QStringLiteral("Fs");
    if(!_source_library.isEmpty())return numeric_editor::research_node_caption(_kind,_research_caption_key,_source_library);
    if(_kind=="ArrayMultiply")return ui::text(array_math_node_title(numeric_editor::array_operation(numeric_node())));
    if(_kind=="FrequencyNormalizer")return normalizer_caption(numeric_node());
    return static_node_caption(_kind);
}

QString AudioNodeModel::default_caption(const QString& kind) {
    if(kind!="AudioSource" && kind!="ArrayMultiply" && kind!="FrequencyNormalizer")return static_node_caption(kind);
    const auto node=numeric_editor::default_node(kind);
    if(kind=="ArrayMultiply")return ui::text(array_math_node_title(numeric_editor::array_operation(&node)));
    if(kind=="FrequencyNormalizer")return normalizer_caption(&node);
    return ui::text("Audio source")+QStringLiteral(" · ")+ui::text(numeric_editor::capture_source_kind(node)==0?"Loopback":"Microphone");
}
