#include <application/editor_session.h>
#include <desktop/editor_project_access.h>
#include "../support/numeric_delivery_access.h"
#include "../support/frame_access.h"
#include <pipeline/graph_editor_access.h>
#include <domain/numeric/matrix_center.h>
#include <desktop/numeric_source_format.h>
#include "synthetic_engine_provider.h"
#include "core_app/gui_presenter.h"
#include "core_app/scheme_editor/editor_widget.h"
#include "core_app/scheme_editor/audio_node_model.h"
#include "core_app/scheme_editor/numeric_editor_model.h"
#include "core_app/scheme_editor/node_parameter_model.h"
#include "core_app/scheme_editor/node_parameter_form.h"
#include "core_app/scheme_editor/numeric_node_operations.h"
#include "core_app/scheme_editor/editor_geometry.h"
#include "core_app/ui/field_row.h"
#include "barelief/ui_text.h"
#include <desktop/numeric_project_document.h>
#include <pipeline/numeric_projection.h>
#include <QtNodes/DataFlowGraphicsScene>
#include <QApplication>
#include <QElapsedTimer>
#include <QPushButton>
#include <QLabel>
#include <QInputDialog>
#include <QTimer>
#include <QClipboard>
#include <QLineEdit>
#include <QCheckBox>
#include <QLineF>
#include <QVBoxLayout>
#include <QtNodes/GraphicsView>
#include <QTreeWidget>
#include <QMenu>
#include <QComboBox>
#include <QTableWidget>
#include <QDoubleSpinBox>
#include <QTransform>
#include <QGraphicsView>
#include <QtNodes/internal/ConnectionGraphicsObject.hpp>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtTest/QTest>
#include <QtTest/QSignalSpy>
#include <algorithm>
#include <array>
#include <bit>
#include <limits>
#include <stdexcept>
#include <vector>
static void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
static void run_editor_check(const char* name,void (*check)(),QStringList& failures){
    QElapsedTimer timer;timer.start();
    std::fprintf(stderr,"editor acceptance begin: %s\n",name);std::fflush(stderr);
    ui::Language::instance().set("en");
    try {check();}
    catch(const std::exception& error){failures.append(QString::fromLatin1(name)+": "+QString::fromUtf8(error.what()));}
    std::fprintf(stderr,"editor acceptance end: %s elapsed_ms=%lld\n",name,static_cast<long long>(timer.elapsed()));std::fflush(stderr);
}
static std::shared_ptr<QtNodes::NodeDelegateModelRegistry> inventory_registry(){
    auto registry=std::make_shared<QtNodes::NodeDelegateModelRegistry>();
    for(const auto kinds=numeric_editor::model_catalog();const auto& kind:kinds)registry->registerModel([kind]{return std::make_unique<AudioNodeModel>(kind);});
    return registry;
}
struct CatalogueSpec {const char* kind;unsigned inputs,outputs;const char* control;NodeParameterModel::Editor editor;};
static std::vector<CatalogueSpec> established_catalogue_specs(){
    using E=NodeParameterModel::Editor;
    // Established product oracles are independent of descriptor enumeration.
    return {
        {"AudioSource",0,1,"captureDevice",E::Choice},{"SignalGenerator",0,1,"oscillatorCount",E::Integer},
        {"SampleClock",0,0,"clockSampleRate",E::Integer},{"PcmResampler",1,1,"output_rate",E::Literal},
        {"Window",1,1,"size",E::Literal},{"WindowFunction",1,1,"function",E::Choice},
        {"WindowFunction",1,1,"periodic",E::Boolean},{"Fourier",2,2,"radix",E::Choice},
        {"RealFourier",1,2,"fft_size",E::Literal},{"AmplitudePhase",2,3,"normalize",E::Boolean},{"BarkWeighting",1,1,nullptr,E::Caption},
        {"Mel",1,1,"bands",E::Literal},{"SpectrumGain",1,1,"gain",E::Literal},
        {"Mel",1,1,"scale",E::Choice},{"Mel",1,1,"norm",E::Choice},
        {"Mixer",2,1,"mixerMode",E::Choice},{"InputSelector",2,1,"numericSelectorChannels",E::Integer},
        {"Switch",1,2,"numericRouteChannels",E::Integer},{"Gate",1,1,"numericGate",E::Choice},
        {"Spectrogram",1,2,"numericCapacity",E::Literal},{"IndexExtract",1,1,"index",E::Literal},
        {"Spectrogram",1,2,"numericFilledOnly",E::Boolean},{"NumberAccumulator",1,2,"numericFilledOnly",E::Boolean},
        {"MatrixTranspose",1,1,nullptr,E::Caption},
        {"MatrixCenter",1,1,"method",E::Choice},
        {"MatrixAutocorrelation",1,1,"max_lag",E::Literal},
        {"TempoEvidence",6,4,"frame_rate_fps",E::Literal},
        {"OnsetStrength",1,1,"lag",E::Literal},
        {"SpectralFlux",1,1,"half_wave",E::Boolean},{"ComplexSpectralDifference",1,1,"half_wave",E::Boolean},
        {"PhaseDeviation",1,1,"weighted",E::Boolean},{"HighFrequencyContent",1,1,"squared",E::Boolean},
        {"PowerToDb",1,1,"reference_mode",E::Choice},
        {"MatrixRow",1,1,"row",E::Literal},
        {"ScalarReduce",1,1,"numericReduction",E::Choice},{"Converter",1,1,"numericRounding",E::Choice},
        {"AudioView",1,0,nullptr,E::Caption},{"WindowView",1,0,nullptr,E::Caption},
        {"WindowedView",1,0,nullptr,E::Caption},{"FFTView",2,0,nullptr,E::Caption},
        {"MelView",1,0,nullptr,E::Caption},{"SpectrogramView",1,0,nullptr,E::Caption},
        {"ScalarView",1,0,nullptr,E::Caption},{"NetworkInput",0,1,"adapterHost",E::Text},
        {"NetworkOutput",1,0,nullptr,E::Caption},{"WLEDEncode",3,1,"gain",E::Literal},
        {"WLEDOutput",1,0,"destination",E::Text},{"ChannelComparison",2,1,"window_samples",E::Literal}
    };
}
static void catalogue_port_contract(NodeParameterModel& parameters,const QString& prefix){
    const auto* caption=parameters.field(prefix+"Caption");
    require(caption && caption->editor==NodeParameterModel::Editor::Caption && !caption->pinnable && caption->section==NodeParameterModel::Section::Contract,"Every data port needs a read-only contract role");
    for(const auto* unsupported:{"Channels","Unit","Layout","Semantic","Meaning"})require(!parameters.field(prefix+unsupported),"Descriptive contract controls must not be registered");
    for(int axis=0;axis<2;++axis)if(const auto* extent=parameters.field(prefix+QString("Extent%1").arg(axis)))require(extent->literal_type==1 && std::holds_alternative<std::uint64_t>(std::get<signal_contracts::NumericLiteral>(extent->read())),"Dimensional editor must use exact UInt64");
}
static void catalogue_contract_controls(AudioNodeModel& node){
    const auto* dto=node.numeric_node();
    for(auto direction:{application::editor_graph::PortDirection::Input,application::editor_graph::PortDirection::Output}){
        const auto& ports=direction==application::editor_graph::PortDirection::Input?dto->inputs:dto->outputs;
        for(const auto& port:ports)catalogue_port_contract(*node.parameter_model(),QString(direction==application::editor_graph::PortDirection::Input?"input%1":"output%1").arg(port.id));
    }
}
static void matrix_center_offset_availability(NodeParameterModel& parameters){
    for(const auto method:{application::editor_graph::MatrixCenterMethod::Mean,application::editor_graph::MatrixCenterMethod::Midrange}) {
        require(parameters.edit("method",int(method)),"Automatic centering method selection failed");
        const auto* offset=parameters.field("offset");
        require(offset && offset->available && !offset->available(),"Manual centering offset is enabled for an automatic method");
        require(!parameters.edit("offset",signal_contracts::NumericLiteral{1.0}),"Automatic centering accepted a manual offset edit");
    }
    require(parameters.edit("method",int(application::editor_graph::MatrixCenterMethod::ManualOffset)),"Manual centering method selection failed");
    const auto* offset=parameters.field("offset");
    require(offset && offset->available && offset->available(),"Manual centering offset remains disabled in manual mode");
    require(parameters.edit("offset",signal_contracts::NumericLiteral{0.0}),"Manual centering rejected a numeric offset edit");
    require(parameters.edit("method",int(application::editor_graph::MatrixCenterMethod::Mean)),"Default centering method could not be restored");
}
static void matrix_center_controls(const application::editor_graph::ConfiguredProcessingNode& dto,NodeParameterModel& parameters){
    const auto* method=parameters.field("method");const auto* offset=parameters.field("offset");
    require(method && offset,"Centering controls absent");
    require(method->options.size()==3 && std::get<int>(method->read())==int(application::editor_graph::MatrixCenterMethod::Mean) && dto.enabled && method->primary,
            "Row centering exposes all registered methods and defaults to mean subtraction");
    require(offset->editor==NodeParameterModel::Editor::Literal,"Manual centering uses a numeric offset");
    require(offset->literal_type==3 && std::holds_alternative<double>(std::get<signal_contracts::NumericLiteral>(offset->read())),"Centering offset preserves Float64 without a redundant type selector");
    require(offset->available && !offset->available(),"Manual centering offset is disabled for automatic methods");
    matrix_center_offset_availability(parameters);
}
static void matrix_operation_controls(AudioNodeModel& node,const QString& kind){
    using E=NodeParameterModel::Editor;auto* parameters=node.parameter_model();
    if(kind=="MatrixFFT"){
        const auto* size=parameters->field("fft_size");
        require(size && size->editor==E::Literal && std::visit([](auto value){return value==512;},std::get<signal_contracts::NumericLiteral>(size->read())),"Matrix FFT exposes an explicit numeric N with a 512-value default");
        require(!parameters->field("function") && !parameters->field("window_enabled"),"Matrix FFT must not contain a hidden window stage");
        const auto data=node.numeric_node()->outputs[1].contract.view();
        const auto& phase=std::get<application::editor_numeric::NumericContract>(data);
        require(phase.quantity==application::editor_numeric::Quantity::SpectrumImaginary && phase.unit==application::editor_numeric::NumericUnit::RawAmplitude,"Matrix Fourier imaginary plane is an explicit raw typed output");
    }
    if(kind=="MatrixWindowFunction"){
        const auto* window=parameters->field("function");
        require(window && window->editor==E::Choice && window->options.size()==signal_contracts::window_function_names.size() && std::get<int>(window->read())==int(signal_contracts::WindowFunction::Hann) && !node.numeric_node()->enabled,"Matrix window exposes the shared window functions and defaults to generic bypass");
    }
    if(kind=="MatrixRow")require(parameters->field("row")->numeric_minimum==0 && std::visit([](auto value){return value==0;},std::get<signal_contracts::NumericLiteral>(parameters->field("row")->read())),"Matrix row selection must begin at zero");
    if(kind=="MatrixCenter")matrix_center_controls(*node.numeric_node(),*parameters);
}
static void wled_encoder_port_contracts(const application::editor_graph::ConfiguredProcessingNode& node){
    using namespace application::editor_numeric;
    const auto frequency=std::get<NumericContract>(node.inputs[1].contract.view());
    const auto magnitude=std::get<NumericContract>(node.inputs[2].contract.view());
    require(node.inputs[0].id==0 && node.inputs[1].id==1 && node.inputs[2].id==2,"WLED encoder explicit inputs lost stable IDs");
    require(frequency.shape.rank==Rank::Scalar && frequency.dtype==DType::Float32 && frequency.unit==NumericUnit::Hertz,"WLED encoder needs its explicit scalar peak-frequency input");
    require(magnitude.shape.rank==Rank::Scalar && magnitude.dtype==DType::Float32 && magnitude.quantity==Quantity::SpectrumPeakAmplitude,"WLED encoder needs its explicit scalar peak-magnitude input");
    require(std::holds_alternative<StructuredContract>(node.outputs[0].contract.view()),"WLED encoder output must preserve its structured packet contract");
}
static void catalogue_specialized_controls(AudioNodeModel& node,const QString& kind){
    auto* parameters=node.parameter_model();
    if(numeric_editor::is_graph_view(kind))require(!parameters->field("input0Dtype") && !parameters->field("input0Extent0"),"View must derive its contract from upstream");
    if(kind=="AudioSource")require(!parameters->field("sample_rate") && parameters->field("source") && parameters->field("captureSavedFormat") && parameters->field("captureDeviceError") && parameters->field("refreshCaptureDevices"),"Capture operation and adapter responsibilities are not separated");
    if(kind=="NetworkInput")for(const auto* key:{"adapterProviderUuid","adapterStreamId","adapterHost","adapterPort","adapterDeviceIdentity","adapterGraphId","adapterNodeId","adapterPortIndex","adapterDirection"})require(parameters->field(key),"Network adapter route editor absent");
    if(kind=="Spectrogram"){
        using namespace application::editor_numeric;
        const auto& outputs=node.numeric_node()->outputs;
        const auto history=std::get<NumericContract>(outputs[0].contract.view());
        const auto count=std::get<NumericContract>(outputs[1].contract.view());
        require(outputs[0].id==application::editor_graph::history_output && history.semantic==Semantic::History && history.shape.rank==Rank::Matrix,
                "History output is a matrix on its stable port");
        require(outputs[1].id==application::editor_graph::filled_count_output && count.dtype==DType::UInt64 && count.shape.rank==Rank::Scalar &&
                count.quantity==Quantity::FilledFrameCount && count.unit==NumericUnit::Frames,"Filled frame count is a scalar on its stable port");
    }
    if(kind=="WLEDEncode")wled_encoder_port_contracts(*node.numeric_node());
    matrix_operation_controls(node,kind);
}
static void catalogue_form_appearance(AudioNodeModel& node,QWidget& form){
    auto* bypass=form.findChild<QCheckBox*>("numericBypass");
    require(bool(bypass)==node.parameter_model()->supportsBypass(),"Catalogue form exposes bypass only for supported identity operations");
    if(bypass)require(bypass->text()==ui::text("Bypass"),"Catalogue form fails live translated bypass");
    for(const auto controls=form.findChildren<QWidget*>();auto* control:controls)for(auto group:{QPalette::Active,QPalette::Inactive,QPalette::Disabled})
        require(control->palette().color(group,QPalette::WindowText)==QApplication::palette().color(group,QPalette::WindowText),"Catalogue control overrides centralized theme text colors");
    form.setEnabled(false);if(bypass)require(!bypass->isEnabled(),"Catalogue disabled controls ignore their inspector");form.setEnabled(true);
}
static void catalogue_live_preferences(AudioNodeModel& node,QWidget& form){
    const auto saved=node.save();
    for(const auto& language:{QString("ru"),QString("en")})for(const auto& theme:{QString("light"),QString("dark")}){
        ui::Language::instance().set(language);ui::Theme::instance().set(theme);QCoreApplication::processEvents();
        catalogue_form_appearance(node,form);
        require(node.save()==saved,"Catalogue localization/theme mutates processing configuration");
    }
}
static void catalogue_operation(const CatalogueSpec& spec){
    AudioNodeModel node(spec.kind);const auto* dto=node.numeric_node();auto* parameters=node.parameter_model();
    require(application::editor_graph::data_inputs(*dto).size()==spec.inputs && application::editor_graph::data_outputs(*dto).size()==spec.outputs,qPrintable(QString("Wrong mono data port roles for ")+spec.kind));
    if(spec.control){const auto* field=parameters->field(spec.control);require(field && field->editor==spec.editor,qPrintable(QString("Missing operation/adapter editor for ")+spec.kind));}
    catalogue_contract_controls(node);
    std::unique_ptr<QWidget> form(node.parameter_widget());
    const auto saved=node.save();node.set_processing_activity(true,true,120);require(node.save()==saved,"Catalogue diagnostics mutate a configured node");
    catalogue_specialized_controls(node,spec.kind);
    catalogue_live_preferences(node,*form);
}
static void oscillator_table_translation(){
    AudioNodeModel generator("SignalGenerator");std::unique_ptr<QWidget> form(generator.parameter_widget());auto* table=form->findChild<QTableWidget*>("oscillatorTable");require(table,"Generator table absent");
    const auto saved=generator.save();
    for(const auto& language:{QString("ru"),QString("en"),QString("ru")}){
        ui::Language::instance().set(language);QCoreApplication::processEvents();
        const char* labels[]{"Enabled","Frequency, Hz","Amplitude","Phase, radians","Attack, seconds","Release, seconds"};
        for(int column=0;column<6;++column)require(table->horizontalHeaderItem(column+1)->text()==ui::text(labels[column]),"Open oscillator headers fail live language update");
        require(generator.save()==saved,"Language switching changes oscillator parameters");
    }
    ui::Language::instance().set("en");
}
static void catalogue_acceptance_checks(){
    const auto specs=established_catalogue_specs();
    const auto actual=numeric_editor::catalog();
    for(const auto* retired:{"StereoFFT","RFFT","MatrixFFT","MatrixWindowFunction","ComplexPolar","SpectrumAmplitude","SpectrumProjection","WindowGain"})require(!actual.contains(retired),"Internal reference blocks remain in the editor catalogue");
    for(const auto* kind:{"MatrixFFT","ComplexPolar","RFFT"})require(numeric_editor::model_catalog().contains(kind),"Hidden operations remain registered for graph loading");
    for(const auto& spec:specs)require(actual.contains(spec.kind),qPrintable(QString("Missing established catalogue operation: ")+spec.kind));
    for(const auto& kind:actual){AudioNodeModel node(kind);require(node.numeric_node() && node.parameter_model(),"Catalogue operation has no numeric UI contract");}
    for(const auto& spec:specs)catalogue_operation(spec);
    oscillator_table_translation();
}
static void configure_oscillator_fixture(NumericEditorGraphModel& graph,QtNodes::NodeId id,AudioNodeModel& node){
    auto configured=*node.numeric_node();auto& tones=std::get<application::editor_graph::SignalGeneratorProcessingParameters>(configured.parameters).oscillators;
    tones.resize(3);tones[0].id=7;tones[0].frequency_hz=440.123456789;tones[1].id=19;tones[1].frequency_hz=880;tones[2].id=41;tones[2].frequency_hz=1320;
    require(graph.edit_node(id,configured),"Exact oscillator fixture rejected");
}
static void oscillator_exact_edits(AudioNodeModel& node,QWidget& form,QUndoStack& undo){
    auto* edit=form.findChild<QLineEdit*>("oscillator0frequency_hz");
    const auto before=node.save();const int index=undo.index();
    require(edit->text().toDouble()==440.123456789,"Oscillator display loses Float64 precision");
    QMetaObject::invokeMethod(edit,"editingFinished",Qt::DirectConnection);
    require(node.save()==before && undo.index()==index,"Untouched oscillator creates lossy undo command");
    edit->setText("440.123456789");edit->setModified(true);emit edit->textEdited(edit->text());
    QMetaObject::invokeMethod(edit,"editingFinished",Qt::DirectConnection);
    require(node.save()==before && undo.index()==index,"Exact no-op oscillator edit creates undo command");
}
static void oscillator_draft_validation(AudioNodeModel& node,QWidget& form,QUndoStack& undo){
    auto* model=node.parameter_model();
    auto* edit=form.findChild<QLineEdit*>("oscillator0frequency_hz");
    edit->setText("987.654321987");edit->setModified(true);emit edit->textEdited(edit->text());
    model->setBypassed(true);ui::Language::instance().set("ru");QCoreApplication::processEvents();
    require(edit->text()=="987.654321987" && model->editState("oscillator0frequency_hz").dirty,"Bypass/language overwrites oscillator draft");
    ui::Language::instance().set("en");
    const auto invalidBefore=node.save();const int invalidIndex=undo.index();
    edit->setText("-1");edit->setModified(true);emit edit->textEdited(edit->text());
    QMetaObject::invokeMethod(edit,"editingFinished",Qt::DirectConnection);
    require(node.save()==invalidBefore && undo.index()==invalidIndex && !model->editState("oscillator0frequency_hz").error.isEmpty(),"Invalid oscillator frequency mutates model or lacks error");
    require(form.findChild<QLabel*>("oscillator0frequency_hz_error")->text().size()>0,"Oscillator validation is not visible");
}
static void oscillator_remove_undo(AudioNodeModel& node,QWidget& form,QUndoStack& undo){
    auto* model=node.parameter_model();
    model->setDraftInput("oscillator2amplitude","0.123456789",3);
    const auto original=*node.numeric_node();const int removeIndex=undo.index();
    auto* remove=form.findChild<QPushButton*>("oscillator1Remove");require(remove,"Per-row remove action missing");remove->click();
    const auto& remaining=std::get<application::editor_graph::SignalGeneratorProcessingParameters>(node.numeric_node()->parameters).oscillators;
    require(remaining.size()==2 && remaining[0].id==7 && remaining[1].id==41 && undo.index()==removeIndex+1,"Middle removal renumbers stable oscillator IDs");
    require(model->editState("oscillator1amplitude").input=="0.123456789" && !model->editState("oscillator2amplitude").dirty,"Draft does not follow oscillator ID after middle removal");
    QCoreApplication::processEvents();
    require(form.findChild<QLabel*>("oscillator1Id")->text()=="41","Oscillator row identity not displayed");
    undo.undo();QCoreApplication::processEvents();
    require(application::editor_graph::same_processing_parameters(original.parameters,node.numeric_node()->parameters),"Undo does not restore exact oscillator bank and IDs");
    require(model->editState("oscillator2amplitude").input=="0.123456789" && !model->editState("oscillator1amplitude").dirty,"Undo does not remap surviving oscillator draft by ID");
}
static void oscillator_bank_acceptance_checks(){
    NumericEditorGraphModel graph(inventory_registry());QUndoStack undo;graph.set_undo_stack(&undo);
    const auto id=graph.addNode("SignalGenerator");auto* node=graph.delegateModel<AudioNodeModel>(id);
    configure_oscillator_fixture(graph,id,*node);
    std::unique_ptr<QWidget> form(node->parameter_widget());
    require(form->findChild<QLineEdit*>("oscillator0frequency_hz"),"Exact oscillator text editor missing");
    oscillator_exact_edits(*node,*form,undo);
    oscillator_draft_validation(*node,*form,undo);
    oscillator_remove_undo(*node,*form,undo);
}
static void check_dimensional_field(AudioNodeModel& node,QWidget& form,QWidget& contracts,const QString& key){
    auto* model=node.parameter_model();
    const auto saved=node.save();const auto value=std::get<signal_contracts::NumericLiteral>(model->field(key)->read());
    const auto text=QString::number(std::get<std::uint64_t>(value));
    // Contract extents live in the dedicated contracts form, outside the inspector.
    auto* fieldForm=model->field(key)->section==NodeParameterModel::Section::Contract?&contracts:&form;
    auto* type=fieldForm->findChild<QComboBox*>(key+"_type");auto* edit=fieldForm->findChild<QLineEdit*>(key);
    require(!type && edit && model->field(key)->literal_type==1,"Fixed UInt64 field must not create a redundant type chooser");
    if(edit->isEnabled()) {
        edit->setText(text);edit->setModified(true);emit edit->textEdited(text);
        QMetaObject::invokeMethod(edit,"editingFinished",Qt::DirectConnection);
        require(!edit->isModified() && node.save()==saved,qPrintable(QString("Fixed UInt64 editor does not commit an exact no-op: %1/%2").arg(node.name(),key)));
    }
    for(int unsupported:{0,2,3})require(!model->editLiteral(key,text,unsupported) && node.save()==saved,"Size editor accepted unsupported literal representation");
}
static void check_dimensional_model_field(AudioNodeModel& node,const QString& key){
    auto* model=node.parameter_model();const auto* field=model->field(key);
    require(field && field->editor==NodeParameterModel::Editor::Literal && field->literal_type==1 && field->read,"Dimensional field must expose an exact UInt64 reader");
    const auto saved=node.save();const auto value=std::get<signal_contracts::NumericLiteral>(field->read());
    require(std::holds_alternative<std::uint64_t>(value),"Dimensional reader must retain UInt64 representation");
    const auto text=QString::number(std::get<std::uint64_t>(value));
    const bool available=!field->available || field->available();
    const bool accepted=model->editLiteral(key,text,1);
    require(accepted==available,"Dimensional no-op must respect the field availability");
    require(node.save()==saved,"Dimensional no-op changes the saved node");
    if(accepted)require(!model->editState(key).dirty,"Dimensional no-op retains a dirty model draft");
    for(int unsupported:{0,2,3})require(!model->editLiteral(key,text,unsupported) && node.save()==saved,"Size editor accepted unsupported literal representation");
}
static void check_dimensional_controls(const QString& kind){
    AudioNodeModel node(kind);auto* model=node.parameter_model();std::unique_ptr<QWidget> form(node.parameter_widget());
    NodeParameterForm contracts(model,false,nullptr,true);
    QStringList sizes;
    for(const auto& field:model->fields())if(field.editor==NodeParameterModel::Editor::Literal && field.literal_type==1)sizes.append(field.key);
    for(const auto& key:sizes)check_dimensional_field(node,*form,contracts,key);
}

static void check_dimensional_node(const QString& kind){
    AudioNodeModel node(kind);auto* model=node.parameter_model();
    QStringList sizes;
    for(const auto& field:model->fields())if(field.editor==NodeParameterModel::Editor::Literal && field.literal_type==1)sizes.append(field.key);
    for(const auto& key:sizes)check_dimensional_model_field(node,key);
}
static void check_registered_size_writers(){
    struct Size {const char* kind;const char* key;int type;};
    for(const auto& size:std::array<Size,5>{{{"Window","size",0},{"Mel","bands",0},{"ChannelComparison","window_samples",0},{"IndexExtract","index",0},{"Spectrogram","numericCapacity",1}}}){
        AudioNodeModel node(size.kind);auto* model=node.parameter_model();const auto* field=model->field(size.key);
        require(field && field->literal_type==size.type,"Operation size editor lacks its registered exact writer type");
        const auto saved=node.save();for(int unsupported:{2,3})require(!model->editLiteral(size.key,"512",unsupported) && node.save()==saved,"Operation size accepted a floating point literal");
    }
 }
static void dimensional_editor_acceptance_checks(){
    for(const auto kinds=numeric_editor::catalog();const auto& kind:kinds)check_dimensional_node(kind);
    for(const auto* kind:{"Spectrogram","MatrixRow"})check_dimensional_controls(kind);
    AudioNodeModel history("Spectrogram");require(history.parameter_model()->editLiteral("numericCapacity","17",1),"UInt64 History capacity edit rejected");
    require(std::get<application::editor_graph::HistoryProcessingParameters>(history.numeric_node()->parameters).capacity==17,"Capacity writer does not retain UInt64 size");
    check_registered_size_writers();
}
static void grouped_stream_name_roundtrip(NumericEditorGraphModel& connected,QUndoStack& history,QtNodes::NodeId route,const QString& longName){
    auto* routeModel=connected.delegateModel<AudioNodeModel>(route);auto presentation=routeModel->presentation();presentation["stream_names"]=QJsonArray{"Generator",longName};routeModel->set_presentation(presentation);
    const int before=history.index();require(routeModel->select_input(1),"Named stream selection failed");require(routeModel->operation_summary().contains(longName),"Selected stream name absent from card summary");
    history.undo();require(routeModel->selected_input()==0 && routeModel->operation_summary().contains("Generator"),"Undo leaves stale selected stream name");history.redo();require(history.index()==before+1 && routeModel->operation_summary().contains(longName),"Redo loses selected stream name");
    NumericEditorGraphModel restored(inventory_registry());restored.load(connected.save());auto* restoredRoute=restored.delegateModel<AudioNodeModel>(route);require(restoredRoute && restoredRoute->selected_input()==1 && restoredRoute->operation_summary().contains(longName),"Document reload loses selected stream name");
}
static void connected_grouped_stream_checks(const QString& longName){
    const auto registry=inventory_registry();
    NumericEditorGraphModel connected(registry);QUndoStack history;connected.set_undo_stack(&history);
    const auto producer=connected.addNode("AudioSource"),route=connected.addNode("InputSelector");
    connected.addConnection({producer,0,route,1});require(connected.connectionExists({producer,0,route,1}),"Connected selector fixture absent");
    const auto saved=connected.save();const int checkpoint=history.index();auto changed=*connected.delegateModel<AudioNodeModel>(route)->numeric_node();
    require(numeric_editor::set_selector_channels(changed,2),"Candidate grouped C rejected");
    require(connected.edit_node(route,changed) && history.index()==checkpoint+1 && connected.connectionExists({producer,0,route,1}),"Grouped draft edit must retain the existing stable endpoint in one Undo command");
    require(connected.delegateModel<AudioNodeModel>(route)->grouped_channels(QtNodes::PortType::In)==2,"Grouped draft edit did not retain the explicit channel setting");
    history.undo();
    require(connected.save()==saved && history.index()==checkpoint && connected.connectionExists({producer,0,route,1}),"Grouped draft Undo must restore geometry and the existing edge atomically");
    grouped_stream_name_roundtrip(connected,history,route,longName);
}
class GroupedLayoutChecks {
    NumericEditorGraphModel graph;
    QUndoStack undo;
    QtNodes::DataFlowGraphicsScene scene;
    QGraphicsView canvas;
    QtNodes::NodeId source,selector,router;
    QString longName;
    EditorNodeGeometry& geometry(){return static_cast<EditorNodeGeometry&>(scene.nodeGeometry());}
    void configure_capture(unsigned channels){
        auto* capture=graph.delegateModel<AudioNodeModel>(source);
        auto physical=*capture->numeric_node();const auto mono=physical.outputs.front();physical.outputs.clear();
        for(unsigned lane=0;lane<channels;++lane){auto port=mono;port.id=lane;physical.outputs.push_back(port);}
        capture->set_numeric_node(physical);
        capture->set_presentation(QJsonObject{{"display_name",longName}});
    }
    void configure_routes(unsigned channels){
        for(auto id:{selector,router}){
            auto* node=graph.delegateModel<AudioNodeModel>(id);auto dto=*node->numeric_node();
            require(id==selector?numeric_editor::set_selector_channels(dto,channels):numeric_editor::set_route_channels(dto,channels),"Configure grouped layout channels");
            require(id==selector?numeric_editor::set_input_count(dto,3):numeric_editor::set_output_count(dto,3),"Configure three grouped streams");node->set_numeric_node(dto);
            auto presentation=node->presentation();presentation["display_name"]=longName;presentation["stream_names"]=QJsonArray{longName,longName+" 2",longName+" 3"};node->set_presentation(presentation);
        }
    }
    void check_caption(QtNodes::NodeId id){
        auto captionFont=QApplication::font();
        const bool nickname= !graph.nodeData(id,QtNodes::NodeRole::Label).toString().isEmpty();
        captionFont.setBold(!nickname);captionFont.setItalic(nickname);
        const QFontMetricsF captionMetrics(captionFont);
        const auto captionText=graph.nodeData(id,QtNodes::NodeRole::Caption).toString();
        const auto textBounds=captionMetrics.boundingRect(captionText);
        const auto baseline=geometry().captionPosition(id);
        const double captionCenter=baseline.x()+geometry().captionRect(id).width()/2.;
        const QRectF paintedCaption(captionCenter-textBounds.width()/2.,baseline.y()-captionMetrics.ascent(),
        std::max(textBounds.width(),captionMetrics.horizontalAdvance(captionText)),captionMetrics.height());
        require(geometry().boundingRect(id).contains(paintedCaption),"Long user node name clips its painted header bounds");
    }
    void check_port_spacing(AudioNodeModel& node,QtNodes::NodeId id,QtNodes::PortType side,unsigned port,unsigned channels){
        if(!node.grouped_channels(side) || port==0)return;
        const double spacing=geometry().portPosition(id,side,port).y()-geometry().portPosition(id,side,port-1).y();
        const double pitch=id==selector && side==QtNodes::PortType::In?QFontMetricsF(geometry().label_font()).height()+16:geometry().pitch();
        require(std::abs(spacing-pitch-(port%channels==0?12.:0.))<1e-6,"Ports are not compact within a stream and separated between streams");
    }
    void check_port_zoom(QtNodes::NodeId id,QtNodes::PortType side,unsigned port,QPointF pin){
        for(double zoom:{.25,1.,2.}){
            canvas.setTransform(QTransform::fromScale(zoom,zoom));const auto local=canvas.viewportTransform().inverted().map(QPointF(canvas.mapFromScene(pin)));
            require(geometry().checkPortHit(id,side,local)==port,"Zoom changes multichannel pin hit routing");
        }
    }
    void check_selector_button(QtNodes::NodeId id,QtNodes::PortType side,unsigned port,unsigned channels){
        if(id!=selector || side!=QtNodes::PortType::In)return;
        const auto button=geometry().selectorButtonRect(id,port);
        if(port%channels==0)require(!button.isEmpty() && geometry().selectorButtonHit(id,button.center())==port,"Grouped selector button does not select the first port of its stream");
        else require(button.isEmpty(),"Grouped selector exposes a separate button for an interior channel");
    }
    void check_port(AudioNodeModel& node,QtNodes::NodeId id,QtNodes::PortType side,unsigned port,unsigned channels){
        const auto pin=geometry().portPosition(id,side,port),label=geometry().portTextPosition(id,side,port);
        QFontMetricsF metrics(geometry().label_font());
        for(const auto lines=node.portCaption(side,port).split('\n');const auto& line:lines)require(label.x()>=0 && label.x()+metrics.horizontalAdvance(line)<=geometry().size(id).width(),"Long RU/EN port caption clips node bounds");
        require(geometry().checkPortHit(id,side,pin)==port,"Multichannel pin hit loses actual port index");
        check_port_spacing(node,id,side,port,channels);
        check_port_zoom(id,side,port,pin);
        check_selector_button(id,side,port,channels);
    }
    void check_node(QtNodes::NodeId id,unsigned channels){
        auto* node=graph.delegateModel<AudioNodeModel>(id);auto* body=node->embeddedWidget();geometry().recomputeSize(id);
        require(geometry().boundingRect(id).contains(QRectF(geometry().widgetPosition(id),body->size())),"Multichannel card clips embedded controls");
        check_caption(id);
        for(auto side:{QtNodes::PortType::In,QtNodes::PortType::Out}){
            const auto numeric=side==QtNodes::PortType::In?node->numeric_node()->inputs.size():node->numeric_node()->outputs.size();
            const auto painted=geometry().port_positions(id,side);
            for(unsigned port=0;port<painted.size();++port)
                require(QLineF(painted[port],geometry().portPosition(id,side,port)).length()<1e-8,"Painted ports differ from wire and hit-test positions");
            for(unsigned port=0;port<numeric;++port)check_port(*node,id,side,port,channels);
        }
    }
    void check_preferences(unsigned channels){
        for(const auto& language:{QString("ru"),QString("en")})for(const auto& theme:{QString("light"),QString("dark")}){
            ui::Language::instance().set(language);ui::Theme::instance().set(theme);QCoreApplication::processEvents();
            for(auto id:{source,selector,router})check_node(id,channels);
        }
    }
public:
    GroupedLayoutChecks():graph(inventory_registry()),scene(graph),canvas(&scene){
        graph.set_undo_stack(&undo);
        scene.setNodeGeometry(std::make_unique<EditorNodeGeometry>(graph,[]{return QJsonObject{};}));
        canvas.resize(1000,700);
        source=graph.addNode("AudioSource");selector=graph.addNode("InputSelector");router=graph.addNode("Switch");
        longName=QString::fromUtf8("Длинное пользовательское имя потока — генераторы и источник звука для анализа частот");
    }
    void run(){
        for(unsigned channels:{1u,2u,4u,8u}){configure_capture(channels);configure_routes(channels);check_preferences(channels);}
        ui::Language::instance().set("en");ui::Theme::instance().set("dark");
        connected_grouped_stream_checks(longName);
    }
};
static void grouped_layout_acceptance_checks(){GroupedLayoutChecks checks;checks.run();}
static void node_activity_checks(AudioNodeModel& model,QWidget* body){
    if(!body)return;
    auto* activity=body->findChild<QLabel*>("pipelineNodeActivity");require(activity,"Block processing activity indicator absent");
    const auto configured=model.save();model.set_processing_activity(true,true,120.);
    require(activity->text()==ui::text("Activity: processing") && activity->toolTip().contains("120.0"),"Activity indicator ignores measured node telemetry");
    const auto statusText=activity->text();
    for(int i=0;i<100;++i)model.set_processing_activity(true,true,100.+i);
    require(activity->text()==statusText && model.save()==configured,"Execution counter refresh changes status/processing parameters");
    model.set_processing_activity(true,false,0.);require(activity->text()==ui::text("Activity: no processing in interval"),"Inactive interval retains active node indicator");
    model.set_processing_activity(false,false,120.);require(activity->toolTip().contains(QStringLiteral("—")),"Unmeasured activity displays configured target as measured rate");
}
static void scalar_inspector_order(QWidget* body,QWidget& inspector){
    auto* form=inspector.findChild<QWidget*>("numericNodeParameters");require(form,"Scalar parameter form absent");
    auto* wrapper=form->parentWidget();
    require(wrapper && wrapper->layout() && wrapper->layout()->count()==2 && wrapper->layout()->itemAt(0)->widget()==form && wrapper->layout()->itemAt(1)->widget() && wrapper->layout()->itemAt(1)->widget()->objectName()=="scalarInputsEditor","Scalar wrappers must place parameter form before metric input controls");
    require(!body || !body->findChild<QWidget*>("scalarInputsEditor"),"Scalar input management belongs to the inspector");
}
static void bypass_edit_checks(AudioNodeModel& model,QCheckBox& inspector){
    const auto presentation=model.presentation();
    model.parameter_model()->setBypassed(true);
    require(!model.numeric_node()->enabled && inspector.isChecked() && model.presentation()==presentation,"Bypass changes execution mode and synchronizes the inspector");
    inspector.setChecked(false);
    require(model.numeric_node()->enabled && !inspector.isChecked(),"Inspector must restore processing");
    model.set_numeric_edit_handler([](const auto&){return false;});inspector.setChecked(true);
    require(model.numeric_node()->enabled && !inspector.isChecked(),"Rejected bypass edit must restore bound controls");
}
static void bypass_policy_checks(AudioNodeModel& model,QWidget* body,QWidget& inspector,const QString& kind){
    require(!body || !body->findChild<QCheckBox*>("numericBypass"),"Inline node bypass uses the shared node painter");
    auto* toggle=inspector.findChild<QCheckBox*>("numericBypass");
    require(bool(toggle)==model.parameter_model()->supportsBypass(),"Only supported identity operations expose inspector bypass");
    require(!model.parameter_model()->field("numericEnabled") && !model.parameter_model()->field("numericBypass") && !inspector.findChild<QAction*>("showOnBlock_numericEnabled") && !inspector.findChild<QAction*>("showOnBlock_numericBypass"),"Bypass must not be a pinnable processing parameter");
    require(!model.set_parameter_on_block("numericBypass",false) && !model.parameter_model()->setOnBlock("numericEnabled",true),"Presentation pinning cannot hide or duplicate bypass");
    if(kind=="ScalarView")scalar_inspector_order(body,inspector);
    if(!toggle)return;
    const bool defaultBypass=kind=="MatrixWindowFunction";
    require(model.numeric_node()->enabled==!defaultBypass && toggle->isChecked()==defaultBypass,"Matrix window defaults to identity bypass; other identity operations process");
    auto* form=inspector.findChild<QWidget*>("numericNodeParameters");
    require(form && form->layout()->itemAt(0)->widget()==toggle,"Inspector bypass stays at the top of its parameter form");
    bypass_edit_checks(model,*toggle);
}
static QString bypass_round_trip_diagnostic(const QString& kind,bool defaultBypass,bool restored,const QJsonObject& before,const QJsonObject& after){
    const auto beforeText=before.value("numeric_processing").toString(),afterText=after.value("numeric_processing").toString();
    const auto beforeNode=QJsonDocument::fromJson(beforeText.toUtf8()).object(),afterNode=QJsonDocument::fromJson(afterText.toUtf8()).object();
    QStringList snapshotKeys,processingKeys;
    const auto beforeKeys=before.keys();
    const auto processingBeforeKeys=beforeNode.keys();
    for(const auto& key:beforeKeys)if(before.value(key)!=after.value(key))snapshotKeys.append(key);
    for(const auto& key:processingBeforeKeys)if(beforeNode.value(key)!=afterNode.value(key))processingKeys.append(key);
    qsizetype first=0;const auto common=std::min(beforeText.size(),afterText.size());
    while(first<common && beforeText[first]==afterText[first])++first;
    const auto start=first>60?first-60:0;
    return QString("Bypass round trip changes processing parameters or ports: kind=%1 initial_enabled=%2 default_bypass=%3 restored=%4 snapshot_keys=%5 processing_keys=%6 offset=%7 before=%8 after=%9")
        .arg(kind).arg(beforeNode.value("enabled").toBool()).arg(defaultBypass).arg(restored).arg(snapshotKeys.join(','),processingKeys.join(','))
        .arg(first).arg(beforeText.mid(start,160),afterText.mid(start,160));
}

static void bypass_model_edit_checks(AudioNodeModel& model,const QString& kind){
    auto* parameters=model.parameter_model();const auto saved=model.save();const auto presentation=model.presentation();
    if(!parameters->supportsBypass()){
        require(!parameters->setBypassed(true) && model.save()==saved,"Unsupported bypass changes the saved node");
        require(parameters->setBypassed(false) && model.save()==saved,"Unsupported processing no-op changes the saved node");
        return;
    }
    const bool defaultBypass=kind=="MatrixWindowFunction";
    require(model.numeric_node()->enabled==!defaultBypass,"Matrix window defaults to identity bypass; other identity operations process");
    require(parameters->setBypassed(true) && !model.numeric_node()->enabled && model.presentation()==presentation,"Model bypass changes execution mode without presentation changes");
    require(parameters->setBypassed(false) && model.numeric_node()->enabled,"Model must restore processing");
    const auto beforeRefused=model.save();model.set_numeric_edit_handler([](const auto&){return false;});
    require(!parameters->setBypassed(true) && model.numeric_node()->enabled && model.save()==beforeRefused,"Rejected bypass changes the model or its ports");
    model.set_numeric_edit_handler({});
    const bool restored=parameters->setBypassed(defaultBypass);const auto after=model.save();
    require(restored && after==saved && model.presentation()==presentation,
        qPrintable(bypass_round_trip_diagnostic(kind,defaultBypass,restored,saved,after)));
}
static void canonicalize_bypass_fixture(AudioNodeModel& model){
    const auto initial=*model.numeric_node();model.set_numeric_node(initial);
    const auto* canonical=model.numeric_node();
    require(canonical && canonical->id==initial.id && canonical->kind==initial.kind && canonical->enabled==initial.enabled && application::editor_graph::same_processing_parameters(initial.parameters,canonical->parameters),"Canonical bypass setup changes node identity, enabled state or parameters");
    const auto samePort=[](const application::editor_graph::ProcessingPort& left,const application::editor_graph::ProcessingPort& right){
        return left.id==right.id && left.direction==right.direction && application::editor_numeric::same_contract(left.contract.view(),right.contract.view());
    };
    require(std::is_permutation(initial.inputs.begin(),initial.inputs.end(),canonical->inputs.begin(),canonical->inputs.end(),samePort) &&
        std::is_permutation(initial.outputs.begin(),initial.outputs.end(),canonical->outputs.begin(),canonical->outputs.end(),samePort),"Canonical bypass setup changes port IDs, directions or full contracts");
}

static void bypass_model_checks(const QString& kind){
    AudioNodeModel model(kind);canonicalize_bypass_fixture(model);
    const auto saved=model.save();auto* parameters=model.parameter_model();
    require(!parameters->field("numericEnabled") && !parameters->field("numericBypass"),"Bypass must not be a pinnable processing parameter");
    require(!model.set_parameter_on_block("numericBypass",false) && !parameters->setOnBlock("numericEnabled",true),"Presentation pinning cannot hide or duplicate bypass");
    require(model.save()==saved,"Rejected bypass pinning changes the saved node");
    bypass_model_edit_checks(model,kind);
}
static void bypass_ui_checks(const QString& kind){
    AudioNodeModel model(kind);
    std::unique_ptr<QWidget> body(model.embeddedWidget()),inspector(model.parameter_widget());
    node_activity_checks(model,body.get());bypass_policy_checks(model,body.get(),*inspector,kind);
}

static void bypass_controls_checks(){
    for(const auto kinds=numeric_editor::catalog();const auto& kind:kinds)bypass_model_checks(kind);
    for(const auto* kind:{"ScalarView","SpectrumGain","MatrixWindowFunction","Converter","Window","Spectrogram","NumberAccumulator"})bypass_ui_checks(kind);
    AudioNodeModel accumulator("Window");const auto* parameters=accumulator.parameter_model();
    require(parameters->field("size") && !parameters->field("input_rate") && !parameters->field("hop_samples") && !parameters->field("pad_start"),"Accumulator has only N and data, without audio framing parameters");
    require(!parameters->supportsBypass(),"Accumulator never exposes bypass");
}
static void selector_repair_and_names_checks(){
    AudioNodeModel broken("InputSelector");auto malformed=*broken.numeric_node();malformed.outputs.clear();broken.set_numeric_node(malformed);
    const auto before=broken.save();std::unique_ptr<QWidget> brokenBody(broken.embeddedWidget()),brokenInspector(broken.parameter_widget());
    require(std::get<int>(broken.parameter_model()->field("numericInputs")->read())==0,"Empty selector outputs must show unavailable stream geometry safely");
    require(!broken.select_input(99) && broken.save()==before,"Rejected malformed selector selection must be atomic");
    AudioNodeModel mono("InputSelector");auto sparse=*mono.numeric_node();require(numeric_editor::set_input_count(sparse,3) && numeric_editor::remove_input(sparse,1),"Sparse mono selector fixture rejected");mono.set_numeric_node(sparse);
    std::unique_ptr<QWidget> inspector(mono.parameter_widget());auto* retained=inspector->findChild<QLineEdit*>("streamName2");
    require(retained && !inspector->findChild<QLineEdit*>("streamName1"),"Mono stream name controls must follow retained stable port IDs");
    retained->setText("Retained stream");QMetaObject::invokeMethod(retained,"editingFinished",Qt::DirectConnection);
    require(mono.stream_name(2)=="Retained stream" && mono.portCaption(QtNodes::PortType::In,mono.port_index(QtNodes::PortType::In,2)).contains("Retained stream"),"Retained stream rename must update its actual port caption");
}
static void canonical_selector_checks(){
    AudioNodeModel selector("InputSelector");require(selector.parameter_model()->field("numericSelectorChannels"),"Selector channels field filtered by suffix");
    auto grouped=*selector.numeric_node();require(numeric_editor::set_selector_channels(grouped,2) && numeric_editor::set_input_count(grouped,3),"Grouped selector geometry rejected");
    selector.set_numeric_node(grouped);
    require(selector.grouped_channels(QtNodes::PortType::In)==2 && application::editor_graph::data_inputs(*selector.numeric_node()).size()==6,"Selector requires three groups of two ports");
    require(selector.portCaption(QtNodes::PortType::In,0).contains(ui::text("Channel %1").arg(1)) && selector.portCaption(QtNodes::PortType::In,1).contains(ui::text("Channel %1").arg(2)),"Selector channel captions lose positions");
    require(selector.parameter_model()->edit("numericResetSettings",false),"Grouped selector reset rejected");
    const auto& parameters=std::get<application::editor_graph::TransformProcessingParameters>(selector.numeric_node()->parameters).values;
    require(std::count_if(parameters.begin(),parameters.end(),[](const auto& value){return value.key=="channels_per_stream";})==1,"Selector reset duplicates registered channel setting");
    require(application::editor_graph::data_inputs(*selector.numeric_node()).size()==6 && application::editor_graph::data_outputs(*selector.numeric_node()).size()==2,"Selector reset changes explicit port geometry");
}
static void canonical_routing_checks(){
    AudioNodeModel router("Switch");auto route=*router.numeric_node();
    require(numeric_editor::set_route_channels(route,2) && numeric_editor::set_output_count(route,3),"Grouped output switch rejected");router.set_numeric_node(route);
    require(application::editor_graph::data_inputs(*router.numeric_node()).size()==2 && application::editor_graph::data_outputs(*router.numeric_node()).size()==6 && router.grouped_channels(QtNodes::PortType::Out)==2,"Output switch must preserve C channels across S groups");
    AudioNodeModel clock("SampleClock");const auto clockPin=clock.configuration_port(QtNodes::PortType::Out,application::editor_graph::ConfigurationRole::SampleClock);
    require(clockPin!=QtNodes::InvalidPortIndex && clock.configuration_role(QtNodes::PortType::Out,clockPin)==application::editor_graph::ConfigurationRole::SampleClock,"Configuration clock port not exposed");
}
static void canonical_processing_controls_checks(){
    AudioNodeModel window("WindowFunction");auto* function=window.parameter_model()->field("function");
    require(function && function->editor==NodeParameterModel::Editor::Choice && function->options.size()==7,"Window function requires the complete shared enumerated editor");
    constexpr auto choice=signal_contracts::WindowFunction::Hamming;
    require(window.parameter_model()->edit("function",int(choice)),"Window choice edit rejected");
    application::editor_graph::ResolvedProcessingNode resolved;application::editor_graph::ProcessingParameterView value;
    require(bool(application::editor_graph::resolve_processing_node(*window.numeric_node(),numeric_editor::limits(),resolved)) &&
            application::editor_graph::resolve_processing_parameter(resolved,"function",value)==application::editor_numeric::Status::ok &&
            std::get<std::string_view>(value)==signal_contracts::window_function_name(choice),
            "Window choice roundtrips the canonical enum identifier");
    AudioNodeModel history("Spectrogram");auto* capacity=history.parameter_model()->field("numericCapacity");
    require(capacity && capacity->literal_type==1,"History capacity must retain UInt64 representation");
    AudioNodeModel generator("SignalGenerator");require(generator.parameter_model()->edit("generatorBank1",false),"Generator bank action rejected");
    require(std::get<application::editor_graph::SignalGeneratorProcessingParameters>(generator.numeric_node()->parameters).oscillators.size()==8,"Multitone bank not reflected in ordinary parameters");
    std::unique_ptr<QWidget> panel(generator.parameter_widget());require(panel->findChild<QWidget*>("oscillatorTable"),"Generator bank table absent");
}
static void sparse_node_parameter_checks(){
    namespace graph=application::editor_graph;
    namespace numeric=application::editor_numeric;
    const auto kind=graph::node_kind("FrameBuffer");
    require(kind && *kind==graph::NodeKind::FrameBuffer,"FrameBuffer must resolve by its registered kind ID");
    const auto* hop=graph::parameter_descriptor(*kind,"hop_samples");
    require(hop && hop->default_number==512,"FrameBuffer must expose its registered hop descriptor");
    AudioNodeModel buffer("FrameBuffer");
    require(buffer.parameter_model()->field("hop_samples"),"FrameBuffer inspector must expose the hop setting");
    graph::ResolvedProcessingNode resolved;
    graph::ProcessingParameterView value;
    require(bool(graph::resolve_processing_node(*buffer.numeric_node(),numeric_editor::limits(),resolved)) &&
            graph::resolve_processing_parameter(resolved,"hop_samples",value)==numeric::Status::ok &&
            std::get<numeric::NumericLiteral>(value)==numeric::NumericLiteral{std::int64_t{512}},
            "FrameBuffer resolves its registered default hop as an exact integer");
    require(graph::parameter_descriptors(static_cast<graph::NodeKind>(65535)).empty(),"Unknown numeric kinds must have no descriptor entry");
}
static void literal_device_caption_checks(){
    AudioNodeModel capture("AudioSource");
    capture.set_capture_device_provider([](int,QString*){return QJsonArray{QJsonObject{{"id","literal-caption"},{"name","Input %1"}}};});
    std::unique_ptr<QWidget> inspector(capture.parameter_widget());
    auto* devices=inspector->findChild<QComboBox*>("captureDevice");
    require(devices && devices->findText("Input %1")>=0,"Literal device caption was interpreted as a numbered port label");
    require(ui::Language::instance().set("ru"),"RU language unavailable");
    require(devices->findText("Input %1")>=0,"Literal device caption was translated during language refresh");
    require(ui::Language::instance().set("en"),"EN language unavailable");
}
static void canonical_capture_controls_checks(){
    AudioNodeModel capture("AudioSource");int generation=0;
    capture.set_capture_device_provider([&](int,QString*){QJsonArray devices;for(int i=0;i<generation;++i)devices.append(QJsonObject{{"id",QString::number(i)},{"name",QString("Device %1").arg(i)}});return devices;});
    generation=2;require(capture.parameter_model()->edit("refreshCaptureDevices",false),"Capture refresh rejected");
    require(capture.parameter_model()->field("captureDevice")->options.size()==3,"Capture refresh retains old choices");
}
static void canonical_mixer_controls_checks(){
    AudioNodeModel mixer("Mixer");require(mixer.parameter_model()->field("mixerInputCount")->minimum==1,"Mixer cannot use one independent input");
    auto node=*mixer.numeric_node();auto& parameters=std::get<application::editor_graph::MixerProcessingParameters>(node.parameters);
    parameters.mode=application::editor_graph::MixerMode::WeightedMean;
    for(auto& weight:parameters.weights)weight.weight=std::numeric_limits<double>::max();
    mixer.set_numeric_node(node);
    const auto key=QString("mixerShare%1").arg(parameters.weights.front().port);
    require(std::get<QString>(mixer.parameter_model()->field(key)->read())=="50.00 %","Large finite weights overflow normalized UI proportion");
    for(auto& weight:parameters.weights)weight.weight=0;
    mixer.set_numeric_node(node);require(std::get<QString>(mixer.parameter_model()->field(key)->read())=="0.00 %","All-zero weights must show zero proportion");
}
static void explicit_profile_controls_checks(){
    AudioNodeModel selector("InputSelector");auto node=*selector.numeric_node();
    require(numeric_editor::set_selector_channels(node,2) && numeric_editor::set_input_count(node,3),"Profile fixture geometry rejected");selector.set_numeric_node(node);
    auto profile=numeric_editor::limits();profile.max_ports_per_node=2;
    const auto before=selector.save();selector.set_admission_limits(profile);
    std::unique_ptr<QWidget> inspector(selector.parameter_widget());auto* count=inspector->findChild<QSpinBox*>("numericInputs");
    require(count && count->value()==3,"Profile refresh clamps an existing draft value");
    require(selector.save()==before && selector.parameter_model()->field("numericInputs")->maximum==1,"Profile refresh changes draft or ignores geometry budget");
    require(!selector.parameter_model()->edit("numericInputs",2) && selector.save()==before,"Profile-dependent edit exceeds supplied execution profile");
    selector.set_admission_limits(std::nullopt);QApplication::processEvents();count=inspector->findChild<QSpinBox*>("numericInputs");
    require(count && count->value()==3 && !count->isEnabled() && selector.save()==before,"Missing profile uses fallback policy or mutates draft");
}
static void add_stream_uses_negotiated_profile() {
    AudioNodeModel selector("InputSelector");
    auto node=*selector.numeric_node();
    auto profile=numeric_editor::limits();
    const auto original_ports=profile.max_ports_per_node;
    require(numeric_editor::set_selector_channels(node,2) &&
        numeric_editor::set_input_count(node,std::uint16_t(original_ports/2)),"Grouped selector at the draft default limit");
    selector.set_numeric_node(node);
    profile.max_ports_per_node=original_ports+2;
    selector.set_admission_limits(profile);
    QMenu allowed;selector.populate_selector_menu(&allowed);
    const auto allowed_actions=allowed.actions();
    auto* add=allowed_actions.front();
    require(add->isEnabled(),"Add stream ignores the wider negotiated limit");
    add->trigger();
    require(selector.numeric_node()->inputs.size()==profile.max_ports_per_node,"Enabled Add stream did not add both ports");
    const auto after=selector.save();
    QMenu full;selector.populate_selector_menu(&full);
    const auto full_actions=full.actions();
    require(!full_actions.front()->isEnabled() && full.toolTipsVisible(),"Add stream gives no diagnostic at the negotiated limit");
    add->trigger();
    require(selector.save()==after,"A previously enabled Add stream bypassed action-time admission");

    auto mono=*AudioNodeModel("InputSelector").numeric_node();
    require(numeric_editor::set_input_count(mono,std::uint16_t(profile.max_ports_per_node/2),profile),"Set up mono streams below the negotiated limit");
    selector.set_numeric_node(mono);
    require(selector.parameter_model()->edit("numericSelectorChannels",2) &&
        selector.numeric_node()->inputs.size()==profile.max_ports_per_node,"Selector width edit ignores the negotiated limit");
}
static void literal_operation_summary_checks(){
    AudioNodeModel fft("MatrixFFT");
    require(fft.parameter_model()->editLiteral("fft_size","512",0),"Matrix FFT size edit rejected");
    require(fft.operation_summary().contains("512"),"Matrix FFT summary infers size from a removed choice index");
    AudioNodeModel row("MatrixRow");
    require(row.parameter_model()->editLiteral("row","1",0),"Matrix row selection rejected");
    require(row.operation_summary().endsWith(": 1"),"Matrix row summary reads a literal as an integer editor index");
}
static void canonical_parameter_checks(){
    literal_operation_summary_checks();canonical_selector_checks();canonical_routing_checks();canonical_processing_controls_checks();sparse_node_parameter_checks();canonical_capture_controls_checks();literal_device_caption_checks();canonical_mixer_controls_checks();explicit_profile_controls_checks();add_stream_uses_negotiated_profile();
}
struct PreviewPools {
    alignas(64) std::array<std::byte,8192> payload{},metadata{};
    std::array<signal_contracts::BufferSlot,4> ps{},ms{};
    signal_contracts::BufferPool p{payload,ps,2048},m{metadata,ms,2048};
};
static pipeline::DeliveredNumericFrame scalar_delivery(PreviewPools& pools,const application::editor_graph::ConfiguredProcessingNode& node,
    pipeline::DeliveryStamp delivery,std::uint64_t value,std::uint64_t sequence) {
    using namespace signal_contracts;
    auto context=std::make_shared<pipeline::NumericDeliveryContext>();context->endpoint={"main",node.id,pipeline::PortDirection::Input,0};context->contract=node.inputs[0].contract.session_contract();
    auto contract=std::get<NumericContract>(pipeline::contract_view(context->contract));
    alignas(64) std::array<std::byte,8> bytes{};const std::array<PlaneLayout,1> planes{{{0,{8,8}}}};
    MutableNumericView numeric{&contract,bytes,planes,{1,1},{},{}};require(store_element(numeric,{},value)==Status::ok,"Fixture UInt64 storage");
    FrameStamp stamp;stamp.sequence=sequence;stamp.producer_epoch=1;stamp.epoch=delivery.epoch;stamp.graph_revision=delivery.graph_revision;
    DataFrameView frame{stamp,numeric.view()};pipeline::DeliveredNumericFrame result;
    require(pipeline::retain_numeric_delivery(context,delivery,frame,Status::ok,pipeline::core_editor_limits(numeric_editor::limits()).frame,pools.p,pools.m,result)==Status::ok,"Fixture bounded retention");return result;
}
class ScalarPreviewChecks {
    using Status=signal_contracts::Status;
    using DType=application::editor_numeric::DType;
    using NumericContract=application::editor_numeric::NumericContract;
    using Semantic=application::editor_numeric::Semantic;
    AudioNodeModel model;
    application::editor_graph::ConfiguredProcessingNode node;
    std::unique_ptr<QWidget> card;
    QLabel* exact=nullptr;QLabel* status=nullptr;
    PreviewPools pools;
    void foreign_and_unavailable(const pipeline::DeliveredNumericFrame& frame,const pipeline::DeliveredNumericFrame& stale){
    auto foreign=frame;auto wrong=std::make_shared<pipeline::NumericDeliveryContext>(*frame.context);wrong->endpoint.node=13;foreign.context=wrong;
    require(!model.preview(foreign) && exact->text()=="18446744073709551615","Foreign endpoint changed preview");
    auto unavailable=frame;unavailable.status=pipeline::SessionStatus::unavailable;require(model.preview(unavailable) && exact->text()==QStringLiteral("—"),"Unavailable frame retained stale value");
    require(!model.preview(stale),"Unavailable discarded sequence fence");
    }
    void sequence_fences(){
        auto frame=scalar_delivery(pools,node,{3,5},std::numeric_limits<std::uint64_t>::max(),8);const auto snapshot=model.save();
    require(model.preview(frame) && exact->text()=="18446744073709551615","Preview rounds UInt64 maximum");
    require(model.save()==snapshot,"Diagnostic changed configured parameters");
    auto stale=scalar_delivery(pools,node,{3,5},7,7);require(!model.preview(stale) && exact->text()=="18446744073709551615","Late frame replaced newer exact value");
    foreign_and_unavailable(frame,stale);
    model.clear_preview();frame={};stale={};
    require(pools.p.in_use()==0 && pools.m.in_use()==0,"Preview retains pooled frame storage");
    }
    void preferences(){
    auto next=scalar_delivery(pools,node,{3,5},9007199254740993ULL,9);require(model.preview(next) && exact->text()=="9007199254740993","Preview loses integer above binary64 exact range");
    for(const auto& theme:{QString("light"),QString("dark")}){
        require(ui::Theme::instance().set(theme),"Theme switch refused");QApplication::processEvents();
        require(card->palette().color(QPalette::WindowText)==QApplication::palette().color(QPalette::WindowText),"Preview breaks inherited palette");
        require(exact->text()=="9007199254740993","Theme mutates diagnostic value");
    }
    require(ui::Language::instance().set("ru"),"RU language unavailable");require(status->text()==QString::fromUtf8("Входной порт 0 · Данные доступны"),"Live preview status not translated");
    require(card->findChild<QLabel*>("previewUnit")->text().contains(QString::fromUtf8("Входной порт")),"Live endpoint label not translated");
    require(ui::Language::instance().set("en"),"EN language unavailable");require(status->text()=="Input port 0 · Available","Preview fails live EN language update");
    }
    void bypass(){
    node.enabled=false;model.set_numeric_node(node);require(status->text()=="Input port 0 · Bypass · Waiting for data" && exact->text()==QStringLiteral("—"),"Bypass transition reused stale diagnostics");
    auto bypassZero=scalar_delivery(pools,node,{3,5},0,10);
    require(model.preview(bypassZero) && status->text()=="Input port 0 · Bypass · Available" && exact->text()=="0","Bypass must preview actual typed-zero output instead of reporting a stopped node");
    auto bypassUnavailable=bypassZero;bypassUnavailable.status=pipeline::SessionStatus::unavailable;
    require(model.preview(bypassUnavailable) && status->text()=="Input port 0 · Bypass · Unavailable" && exact->text()==QStringLiteral("—"),"Bypass must preserve actual unavailability diagnostics");
    bypassZero={};bypassUnavailable={};
    node.enabled=true;model.set_numeric_node(node);require(exact->text()==QStringLiteral("—"),"Reenable reused old diagnostic");
    }
    void passive_tag(){
    auto tagged=std::get<NumericContract>(node.inputs[0].contract.view());tagged.semantic=Semantic::History;
    require(numeric_editor::set_contract(node,application::editor_graph::PortDirection::Input,0,tagged),"Passive preview tag fixture");model.set_numeric_node(node);
    auto taggedScalar=scalar_delivery(pools,node,{3,5},42,11);
    require(model.preview(taggedScalar) && exact->text()=="42","A passive History tag must not suppress a physical scalar preview");taggedScalar={};
    }
public:
    ScalarPreviewChecks():model("ScalarView"),node(*model.numeric_node()){
        node.id=12;
    require(numeric_editor::set_dtype(node,application::editor_graph::PortDirection::Input,0,DType::UInt64),"UInt64 scalar contract");model.set_numeric_node(node);
    card.reset(model.preview_widget());exact=card->findChild<QLabel*>("previewExactValue");status=card->findChild<QLabel*>("previewStatus");
    }
    void run(){sequence_fences();preferences();bypass();passive_tag();}
};
static void encode_history_coordinate(double value,std::span<std::byte> bytes){
    const auto bits=std::bit_cast<std::uint64_t>(value);
    for(unsigned byte=0;byte<8;++byte)bytes[byte]=std::byte((bits>>(8*byte))&255);
}
struct PreviewHistoryCoordinates {
    std::array<std::byte,32> times{};
    std::array<std::byte,50*8> frequencies{};
    PreviewHistoryCoordinates(){
        for(std::size_t rowIndex=1;rowIndex<4;++rowIndex)encode_history_coordinate(double(77+rowIndex)/60.,std::span(times).subspan(rowIndex*8,8));
        for(std::size_t band=0;band<50;++band)encode_history_coordinate(double(band+1)*100.,std::span(frequencies).subspan(band*8,8));
    }
    signal_contracts::CoordinateView view(bool compact)const{
        signal_contracts::CoordinateView result;
        if(!compact)result.axes[0]=times;
        result.axes[compact?0:1]=frequencies;
        return result;
    }
};
class HistoryPreviewChecks {
    using NumericContract=signal_contracts::NumericContract;
    using Status=signal_contracts::Status;
    PreviewPools pools;
    AudioNodeModel history;
    std::unique_ptr<QWidget> historyCard;
    std::shared_ptr<pipeline::NumericDeliveryContext> context;
    pipeline::DeliveredNumericHistoryRow row;
    static void configure_frequency_input(application::editor_graph::ConfiguredProcessingNode& node){
        using namespace application::editor_numeric;
        auto input=std::get<application::editor_numeric::NumericContract>(node.inputs[0].contract.view());
        input.coordinates[0]={CoordinateMode::ExplicitFloat64LE,NumericUnit::Hertz,{0,1},{1,1}};
        require(application::editor_graph::own_processing_contract(input,numeric_editor::limits().frame,2048,node.inputs[0].contract)==application::editor_numeric::Status::ok,"History fixture frequency input contract");
    }
    void configure_contract(){
        using namespace application::editor_numeric;
        auto h=*history.numeric_node();h.id=14;
        configure_frequency_input(h);
    auto historyContract=std::get<application::editor_numeric::NumericContract>(h.outputs[0].contract.view());historyContract.shape.extents[0].maximum=4;
    historyContract.coordinates[1]={CoordinateMode::ExplicitFloat64LE,NumericUnit::Hertz,{0,1},{1,1}};
    require(application::editor_graph::own_processing_contract(historyContract,numeric_editor::limits().frame,2048,h.outputs[0].contract)==application::editor_numeric::Status::ok,"Bounded History preview fixture contract");h.parameters=application::editor_graph::HistoryProcessingParameters{4};history.set_numeric_node(h);historyCard.reset(history.preview_widget());
        require(historyContract.coordinates[0].mode==CoordinateMode::ExplicitFloat64LE && historyContract.coordinates[0].unit==NumericUnit::Seconds,"History fixture must preserve the explicit source-clock contract");
    context=std::make_shared<pipeline::NumericDeliveryContext>();context->endpoint={"main",14,pipeline::PortDirection::Output,0};context->contract=history.numeric_node()->outputs[0].contract.session_contract();
    row.compact.context=context;row.compact.delivery={3,5};row.event=pipeline::NumericHistoryEvent::Empty;
    row.capacity=std::get<NumericContract>(pipeline::contract_view(context->contract)).shape.extents[0].maximum;
    }
    void event_checks(){
    require(history.preview(row) && historyCard->findChild<QLabel*>("previewValues")->text()==QStringLiteral("0\n—"),"Empty history count not available zero");
    row.filled_count=row.capacity+1;require(!history.preview(row),"Invalid filled count accepted");
    row.filled_count=0;row.event=pipeline::NumericHistoryEvent::Unavailable;require(history.preview(row) && historyCard->findChild<QLabel*>("previewValues")->text()==QStringLiteral("—\n—"),"Unavailable history retained count");
    require(historyCard->findChild<QLabel*>("previewStatus")->text().split('\n').size()==2 && !historyCard->findChild<QLabel*>("previewStatus")->text().contains("Input port"),"Processor preview advertises unsupported input callback");
    }
    NumericContract retained_contract(bool compact)const{
        using namespace signal_contracts;
        auto contract=std::get<NumericContract>(pipeline::contract_view(context->contract));
        if(compact){contract.semantic=contract.history_element;contract.history_element=Semantic::Numeric;contract.shape={Rank::Vector,{contract.shape.axes[1],Axis::None},{contract.shape.extents[1],ExtentBounds{}}};contract.coordinates={contract.coordinates[1],AxisCoordinates{}};}
        return contract;
    }
    static signal_contracts::FrameStamp retained_stamp(bool compact,std::uint64_t sequence){
        signal_contracts::FrameStamp stamp;
        stamp.producer_epoch=701;stamp.generation=17;stamp.sequence=sequence;stamp.epoch=3;stamp.graph_revision=5;stamp.timestamp_ticks=compact?64800:64000;
        return stamp;
    }
    pipeline::DeliveredNumericFrame retained_history(bool compact,std::uint64_t sequence){
        using namespace signal_contracts;
        auto contract=retained_contract(compact);
        std::array<float,200> values{};values.fill(7);
        if(!compact)std::fill_n(values.begin(),50,0.f);
        PlaneLayout plane{0,compact?std::array<std::size_t,2>{4,0}:std::array<std::size_t,2>{200,4}};
        PreviewHistoryCoordinates coordinates;
        DataFrameView input{retained_stamp(compact,sequence),NumericView{&contract,std::as_bytes(std::span(values)),std::span(&plane,1),compact?std::array<std::size_t,2>{50,1}:std::array<std::size_t,2>{4,50},compact?RingRows{}:RingRows{4,0},coordinates.view(compact)}};
        pipeline::DeliveredNumericFrame result{context,{3,5},{},pipeline::SessionStatus::ok};
        require(retain_frame(input,pipeline::core_editor_limits(numeric_editor::limits()).frame,pools.p,pools.m,result.frame)==Status::ok,"Cold History fixture retention");
        return result;
    }
    void continue_compact(pipeline::DeliveredNumericFrame& full,const QJsonObject& historyConfigured){
    row.compact=retained_history(true,801);row.event=pipeline::NumericHistoryEvent::Row;row.filled_count=4;row.accepted_row_ordinal=81;
    row.has_time_coordinate=true;encode_history_coordinate(81./60.,row.time_coordinate);
    require(history.preview(row) && historyCard->findChild<QLabel*>("previewValues")->text()==QStringLiteral("4\n—"),"Compact History does not continue after cold snapshot");
    require(!history.preview_history_snapshot(full,80,3) && historyCard->findChild<QLabel*>("previewValues")->text()==QStringLiteral("4\n—"),"Late cold snapshot replaces newer compact ordinal");
    require(history.save()==historyConfigured,"Cold History preview mutates parameters");full={};row.compact={};require(pools.p.in_use()==0 && pools.m.in_use()==0,"Cold History preview retains pooled storage");
    }
    void cold_snapshot_checks(){
        const auto historyConfigured=history.save();
    auto full=retained_history(false,800);const auto beforeCold=historyCard->findChild<QLabel*>("previewValues")->text();const auto retainedPayload=pools.p.in_use(),retainedMetadata=pools.m.in_use();
    const auto retainedTimes=std::get<signal_contracts::NumericView>(pipeline::frame_view(full.frame).payload).coordinates.axes[0];
    require(retainedTimes.size()==32 && pipeline::decode_coordinate(retainedTimes.subspan(0,8))==0 && pipeline::decode_coordinate(retainedTimes.subspan(8,8))==78./60. && pipeline::decode_coordinate(retainedTimes.subspan(24,8))==80./60.,"Cold History fixture must own individual real row times after its donor expires");
    require(!history.preview_history_snapshot(full,2,3) && historyCard->findChild<QLabel*>("previewValues")->text()==beforeCold && history.save()==historyConfigured && pools.p.in_use()==retainedPayload && pools.m.in_use()==retainedMetadata,"Malformed cold ordinal changes preview/count/parameters/storage");
    require(history.preview_history_snapshot(full,80,3) && historyCard->findChild<QLabel*>("previewValues")->text()==QStringLiteral("3\n—"),"Cold History snapshot count unavailable");
        continue_compact(full,historyConfigured);
    }
public:
    HistoryPreviewChecks():history("Spectrogram"){configure_contract();}
    void run(){event_checks();cold_snapshot_checks();}
};
static void preview_model_checks(){
    ScalarPreviewChecks scalar;scalar.run();
    HistoryPreviewChecks history;history.run();
}
static QStringList catalogue_item_path(const QTreeWidgetItem& item){
    QStringList path;
    for(auto* entry=&item;entry;entry=entry->parent())path.prepend(entry->text(0));
    return path;
}
using CataloguePaths=QMap<QString,QStringList>;
static CataloguePaths catalogue_paths(QTreeWidget& tree){
    CataloguePaths paths;
    for(QTreeWidgetItemIterator item(&tree);*item;++item){
        const auto kind=(*item)->data(0,Qt::UserRole).toString();
        if(kind.isEmpty())continue;
        const auto path=catalogue_item_path(**item);
        require(path.size()>=3,qPrintable("Missing catalog group for "+kind));
        require(!paths.contains(kind),qPrintable("Duplicate catalog entry for "+kind));
        paths.insert(kind,path);
    }
    return paths;
}
static void verify_catalogue_groups(const CataloguePaths& paths){
    require(paths.value("AxisSum").mid(0,3)==QStringList{"Processors","Numeric operations","Arrays and matrices"},"Shared arithmetic in its own section");
    require(paths.value("InverseFourier").mid(0,3)==QStringList{"Processors","Signal analysis","Fourier transforms"},"Inverse Fourier alongside Fourier transforms");
    require(paths.value("NoteSpectrum").mid(0,3)==QStringList{"Processors","Musical analysis","Pitch and notes"},"Pitch separate from rhythm analysis");
    require(paths.value("RhythmAnalyzer").mid(0,3)==QStringList{"Processors","Rhythm analysis","Tempo and pulse"},"Shared rhythm operations without a library owner");
    const QMap<QString,QString> library_kinds{{"OnsetDescriptor","aubio"},{"BTrackBeatDecision","BTrack"},
        {"PeriodPath","Essentia"},{"BufferedBandFlux","Essentia"},{"BeatIntervalSummary","Essentia"},
        {"OnsetStrength","librosa"},{"TempoRatios","librosa"},{"ActivationPeakMatrix","madmom"}};
    for(auto it=library_kinds.cbegin();it!=library_kinds.cend();++it)
        require(paths.value(it.key()).mid(0,3)==QStringList{"Processors","Rhythm analysis",it.value()},qPrintable("Wrong library section for "+it.key()));
}
static void verify_localized_catalogue(const CataloguePaths& english,const CataloguePaths& russian){
    require(std::equal(english.keyBegin(),english.keyEnd(),russian.keyBegin(),russian.keyEnd()),"Switching language changes selectable kinds");
    const QStringList brands{"aubio","BTrack","Essentia","librosa","madmom","Mel","WLED","BDSP"};
    for(auto it=english.cbegin();it!=english.cend();++it){
        const auto localized=russian.value(it.key());
        require(localized.size()==it.value().size(),"Switching language changes the catalog hierarchy");
        for(qsizetype index=0;index<localized.size();++index){
            const auto& source=it.value()[index];
            require(localized[index]!=source || brands.contains(source),qPrintable("Missing Russian catalog label for "+source));
        }
    }
    const auto novelty=russian.value("SpectralNovelty");
    require(!novelty.isEmpty() && novelty.last()==QString::fromUtf8("Спектральная новизна"),"Missing translated caption for spectral novelty");
}
static void verify_catalogue_filter(QTreeWidget& tree){
    numeric_editor::filter_catalog(&tree,QString::fromUtf8("Анализ ритма"));
    for(QTreeWidgetItemIterator item(&tree);*item;++item){
        const auto kind=(*item)->data(0,Qt::UserRole).toString();
        if(kind=="TempoRatios")require(!(*item)->isHidden() && (*item)->parent()->isExpanded(),"Translated search reveals rhythm nodes");
        if(kind=="NoteSpectrum")require((*item)->isHidden(),"Rhythm search excludes note analysis");
    }
}
static void widget_catalogue_checks(SchemeEditorWidget& editor){
    auto* library=editor.findChild<QTreeWidget*>("pipelineNodeLibrary");require(library && library->topLevelItemCount()==4,"Sidebar must expose sources, processors, outputs and graphs");
    auto* scene=editor.findChild<QtNodes::DataFlowGraphicsScene*>();require(scene,"Editor scene absent");
    std::unique_ptr<QMenu> menu(scene->createSceneMenu({9000,9000}));
    auto* context=menu->findChild<QTreeWidget*>("numericContextCatalog");require(context && context->topLevelItemCount()==4,"Context catalog must expose the same four root sections");
    auto expected=numeric_editor::visible_catalog();expected.sort();
    const auto english=catalogue_paths(*library);
    require(catalogue_paths(*context)==english && std::equal(english.keyBegin(),english.keyEnd(),expected.cbegin(),expected.cend()),
        "Sidebar and context menu must share the complete catalog hierarchy");
    verify_catalogue_groups(english);
    require(ui::Language::instance().set("ru"),"Load Russian catalog labels");
    const auto russian=catalogue_paths(*library);
    require(catalogue_paths(*context)==russian,"Sidebar and context menu must update the same labels");
    verify_localized_catalogue(english,russian);
    verify_catalogue_filter(*context);
    ui::Language::instance().set("en");
}
static void connection_policy_checks(SchemeEditorWidget& editor,NumericEditorGraphModel& graph){
    const auto source=graph.addNode("AudioSource"),sink=graph.addNode("Converter");auto node=*graph.delegateModel<AudioNodeModel>(sink)->numeric_node();
    numeric_editor::set_dtype(node,application::editor_graph::PortDirection::Input,0,application::editor_numeric::DType::UInt16);graph.edit_node(sink,node);
    const QtNodes::ConnectionId edge{source,0,sink,0};graph.addConnection(edge);
    auto* scene=editor.findChild<QtNodes::DataFlowGraphicsScene*>();scene->connectionGraphicsObject(edge)->setSelected(true);
    auto* policy=editor.findChild<QComboBox*>("connectionConversionPolicy");require(policy && policy->currentIndex()==0 && editor.findChild<QLabel*>("connectionRisk"),"Selecting a dtype edge must expose its actual policy in the existing inspector");
    policy->setCurrentIndex(3);require(graph.connection_policy(edge)==3,"Inspector policy must edit the processing graph");
    editor.history().undo();require(graph.connection_policy(edge)==0 && policy->currentIndex()==0,"Inspector policy undo must refresh both representations");
    graph.deleteNode(sink);graph.deleteNode(source);
}
static application::editor_graph::NumericProcessingGraph pinned_capture_graph(){
    application::editor_graph::NumericProcessingGraph graph;graph.graph_id="main";
    auto source=numeric_editor::default_node("AudioSource");source.id=1;
    auto view=numeric_editor::default_node("AudioView");view.id=2;view.inputs[0].contract=source.outputs[0].contract;
    graph.nodes={source,view};graph.edges={{1,2,0,0}};QString error;
    require(desktop::resolve_numeric_source_format(graph,1,44100,3,numeric_editor::limits(),&error),"Prepare saved three-output contract");
    graph.edges[0].output_port=2;return graph;
}
static void rejected_pinned_import(SchemeEditorWidget& editor,NumericEditorGraphModel& model,const application::editor_graph::NumericProcessingGraph& graph,const QJsonObject& adapters){
    const auto before=editor.document();const auto undoIndex=editor.history().index(),undoCount=editor.history().count();QString error;
    require(!editor.load_numeric_draft(graph,&error,adapters) && editor.document()==before && editor.history().index()==undoIndex && editor.history().count()==undoCount && model.delegateModel<AudioNodeModel>(1)->adapter().value("device_identity")=="saved-three","Rejected widget pinned import changed graph, bindings or Undo");
}
static void install_pinned_capture_lookup(NumericEditorGraphModel& model,const std::shared_ptr<QJsonArray>& devices){
    model.set_capture_device_provider([](int,QString*){return QJsonArray{};},
        [devices](int,const QString& id,QString*){
            if(id=="saved-three")return devices->at(1).toObject();
            return id.isEmpty()?devices->at(0).toObject():QJsonObject{};
        });
}
static void pinned_capture_import(SchemeEditorWidget& editor,NumericEditorGraphModel& model){
    auto devices=std::make_shared<QJsonArray>(QJsonArray{QJsonObject{{"id","default-mono"},{"is_default",true},{"native_sample_rate",48000},{"native_channels",1}},QJsonObject{{"id","saved-three"},{"is_default",false},{"native_sample_rate",44100},{"native_channels",3}}});
    model.set_admission_limits(numeric_editor::limits());install_pinned_capture_lookup(model,devices);
    const auto graph=pinned_capture_graph();const QJsonObject adapters{{"1",QJsonObject{{"device_identity","saved-three"}}}};QString error;
    require(editor.load_numeric_draft(graph,&error,adapters),"Atomic widget pinned graph and adapter import");
    application::editor_graph::NumericProcessingGraph applied;
    require(editor.numeric_draft(applied,&error) && applied.edges==graph.edges && application::editor_graph::data_outputs(applied.nodes[0]).size()==3 && model.delegateModel<AudioNodeModel>(1)->adapter().value("device_identity")=="saved-three","Widget load rewired pinned output three to default mono");
    (*devices)[1]=QJsonObject{{"id","saved-three"},{"is_default",false},{"native_sample_rate",999},{"native_channels",3}};
    rejected_pinned_import(editor,model,graph,adapters);model.set_admission_limits(numeric_editor::limits());model.set_capture_device_provider({});
}
static void inspector_bypass_translation(QCheckBox& bypass){
    ui::Language::instance().set("ru");require(bypass.text()==ui::text("Bypass"),"Inspector bypass is not live translated");
    ui::Language::instance().set("en");require(bypass.text()==ui::text("Bypass"),"Inspector bypass does not restore English");
}
static void connected_bypass_undo(SchemeEditorWidget& editor,NumericEditorGraphModel& graph){
    auto node=numeric_editor::default_node("Converter");node.id=42;
    application::editor_graph::NumericProcessingGraph draft;draft.graph_id="main";draft.nodes.push_back(node);
    require(editor.load_numeric_draft(draft),"Identity bypass fixture load");
    auto* model=graph.delegateModel<AudioNodeModel>(42);std::unique_ptr<QWidget> controls(model->parameter_widget());
    auto* bypass=controls->findChild<QCheckBox*>("numericBypass");require(bypass,"Identity operation inspector bypass absent");
    const int before=editor.history().index();bypass->setChecked(true);
    require(!model->numeric_node()->enabled && editor.history().index()==before+1,"Bypass edit bypasses editor command/undo path");
    editor.history().undo();require(model->numeric_node()->enabled && !bypass->isChecked(),"Undo fails to restore bypass control");
    editor.history().redo();require(!model->numeric_node()->enabled && bypass->isChecked(),"Redo fails to restore bypass control");
    editor.history().undo();inspector_bypass_translation(*bypass);
}
class CaptureStatusChecks {
    SchemeEditorWidget& editor_;GuiPresenter& presenter_;QLabel* capture_;QLabel* validation_;
    QJsonObject before_;int undo_;QString warning_;
public:
    CaptureStatusChecks(SchemeEditorWidget& editor,GuiPresenter& presenter):editor_(editor),presenter_(presenter),
        capture_(editor.toolbar()->findChild<QLabel*>("pipelineCaptureStatus")),validation_(editor.toolbar()->findChild<QLabel*>("pipelineValidation")),before_(editor.document()),undo_(editor.history().index()) {
        require(capture_ && validation_,"Capture status indicator absent");
    }
    void failure(){
        emit presenter_.apply_status_changed("Not applied: fixture contract");warning_=validation_->toolTip();
        emit presenter_.component_status_changed("capture",int(pipeline::State::Failed),"fixture: loopback device unavailable");
        require(capture_->isVisibleTo(editor_.toolbar()) && capture_->text()==ui::text("Capture failed") && capture_->toolTip().contains("fixture: loopback device unavailable"),"Projected capture failure is not visible with backend error");
        emit presenter_.apply_status_changed("Applied");emit presenter_.component_status_changed("analyzer",int(pipeline::State::Running),{});
        require(capture_->text()==ui::text("Capture failed") && validation_->toolTip()==warning_,"Apply or analyzer status masks capture/admission failure");
    }
    void recovery(){
        ui::Language::instance().set("ru");require(capture_->text()==QString::fromUtf8("Ошибка захвата") && capture_->toolTip().contains("fixture: loopback device unavailable"),"Live capture failure is not translated to RU");
        emit presenter_.component_status_changed("capture",int(pipeline::State::Starting),{});
        require(capture_->text()==ui::text("Capture starting") && !capture_->toolTip().contains("fixture:"),"Capture starting retains stale failure");
        emit presenter_.component_status_changed("capture",int(pipeline::State::Running),{});
        require(capture_->text()==ui::text("Audio capture: receiving") && validation_->toolTip()==warning_,"Capture recovery overwrites admission warning");
        ui::Language::instance().set("en");require(capture_->text()=="Audio capture: receiving","Live capture recovery fails EN refresh");
    }
    void inactive(){
        emit presenter_.component_status_changed("capture",int(pipeline::State::Stopped),{});
        require(capture_->isVisibleTo(editor_.toolbar()) && capture_->text()==ui::text("Audio capture: inactive") && !capture_->toolTip().isEmpty() && !capture_->toolTip().contains("fixture:") && capture_->textInteractionFlags()==Qt::NoTextInteraction,"Inactive capture status loses independence or visibility");
        require(validation_->toolTip()==warning_ && editor_.document()==before_ && editor_.history().index()==undo_,"Capture status mutates draft/history/admission warning");
    }
};
static void capture_status_checks(SchemeEditorWidget& editor,GuiPresenter& presenter){
    CaptureStatusChecks checks(editor,presenter);checks.failure();checks.recovery();checks.inactive();
}
static application::editor_graph::NumericProcessingGraph exact_converter_graph(){
    auto converter=numeric_editor::default_node("Converter");converter.id=3;
    std::get<application::editor_graph::ConverterProcessingParameters>(converter.parameters).policy.nan_replacement=std::uint64_t{9007199254740993ULL};
    application::editor_graph::NumericProcessingGraph graph;graph.graph_id="main";graph.nodes.push_back(converter);return graph;
}
static void clipboard_shortcuts(QtNodes::GraphicsView& view){
    int actions=0;
    for(const auto view_actions=view.actions();auto* action:view_actions)if(action->shortcuts().contains(QKeySequence(QKeySequence::Copy)) || action->shortcuts().contains(QKeySequence(QKeySequence::Paste))){
        ++actions;require(action->shortcutContext()==Qt::WidgetWithChildrenShortcut && !action->autoRepeat(),"Graph clipboard shortcuts escape the focused view or repeat");
    }
    require(actions==2,"Graph Ctrl+C/V shortcuts were remapped or missing");
}
class ExactDocumentChecks {
    SchemeEditorWidget& editor;NumericEditorGraphModel& graph;GuiPresenter& presenter;GuiState& state;
    QSignalSpy& typedSave;QSignalSpy& applied;
    application::editor_graph::NumericProcessingGraph draft=exact_converter_graph();
    std::unique_ptr<QWidget> settings;QLineEdit* rate=nullptr;application::editor_numeric::Ratio interval;QString preset;
public:
    ExactDocumentChecks(SchemeEditorWidget& e,NumericEditorGraphModel& g,GuiPresenter& p,GuiState& s,QSignalSpy& saves,QSignalSpy& replies)
        :editor(e),graph(g),presenter(p),state(s),typedSave(saves),applied(replies){}
    void load(){
        QString error;require(editor.load_numeric_draft(draft,&error),"Widget canonical load failed");application::editor_graph::NumericProcessingGraph exported;
        require(editor.numeric_draft(exported,&error) && exported.nodes.size()==1 && exported.nodes[0].id==3,"Widget export lost owning node/id");
        require(!editor.toolbar()->findChild<QLineEdit*>("pipelineAnalysisRate") && editor.toolbar()->findChild<QLabel*>("pipelineProcessingRate"),"Toolbar must show measured rate, with editable target in settings only");
        auto* status=editor.toolbar()->findChild<QLabel*>("pipelineCaptureStatus");
        require(status && !status->toolTip().isEmpty() && status->textInteractionFlags()==Qt::NoTextInteraction,"Capture must be a descriptive noninteractive status");
        settings.reset(editor.execution_settings_widget());rate=settings->findChild<QLineEdit*>("pipelineAnalysisRate");require(rate,"Execution settings missing rational rate editor");
        interval=graph.numeric_graph().execution_interval;
    }
    void rational_rate(){
        const auto before=editor.history().index();rate->setText("24000/1001");emit rate->editingFinished();
        require(graph.numeric_graph().execution_interval.numerator==1001 && graph.numeric_graph().execution_interval.denominator==24000 && editor.history().index()==before+1,"Rational analysis rate loses exact numerator/denominator or undo");
        editor.history().undo();require(graph.numeric_graph().execution_interval==interval,"Rate settings undo fails");
        rate->setText("120/0");emit rate->editingFinished();require(graph.numeric_graph().execution_interval==interval && editor.history().index()==before,"Malformed settings rate changes graph");
        auto sixty=draft;sixty.execution_interval={1,60};require(editor.load_numeric_draft(sixty) && rate->text()=="60","Loading a graph leaves existing rate settings on previous target");
        require(editor.load_numeric_draft(draft) && rate->text()=="120","Restoring graph does not synchronize persistent rate settings");
    }
    void rejected_load(){
        const auto before=editor.document();auto invalid=draft;invalid.nodes[0].kind="UnknownNumericNode";QString error;
        require(!editor.load_numeric_draft(invalid,&error) && editor.document()==before,"Rejected load changed current draft");
    }
    void inspector_order(QPushButton* rename){
        auto* inspector=editor.findChild<QWidget*>("pipelineInspector");require(inspector,"Node inspector absent");
        auto* preview=inspector->findChild<QWidget*>("pipelineDataStatus");auto* form=inspector->findChild<QWidget*>("numericNodeParameters");
        require(preview && form,"Inspector data availability or parameter form missing");
        auto* owner=preview->parentWidget();
        auto* parameters=form;
        while(parameters && parameters->parentWidget()!=owner)parameters=parameters->parentWidget();
        require(parameters && owner->layout(),"Inspector parameter wrapper missing from preview layout");
        const int previewIndex=owner->layout()->indexOf(preview),parameterIndex=owner->layout()->indexOf(parameters),renameIndex=owner->layout()->indexOf(rename);
        require(previewIndex>=0 && previewIndex<parameterIndex && parameterIndex<renameIndex,"Inspector data availability and parameters must precede rename/options");
    }
    void clipboard(){
        auto* view=editor.findChild<QtNodes::GraphicsView*>();require(view,"Graph clipboard view missing");clipboard_shortcuts(*view);
        auto* text=editor.findChild<QLineEdit*>("numericNan");require(text,"Exact numeric text editor absent");
        const auto count=graph.allNodeIds().size();text->setFocus();text->selectAll();QTest::keyClick(text,Qt::Key_C,Qt::ControlModifier);
        require(QApplication::clipboard()->text()=="9007199254740993" && graph.allNodeIds().size()==count,"Copy inside a parameter field copied graph nodes instead of text");
    }
    void rename(){
        graph.setNodeData(3,QtNodes::NodeRole::Position,QPointF(420,230));auto* model=graph.delegateModel<AudioNodeModel>(3);
        require(model->set_parameter_on_block("numericNan",true),"Preset visibility edit failed");
        Q_EMIT editor.findChild<QtNodes::DataFlowGraphicsScene*>()->nodeSelected(3);auto* button=editor.findChild<QPushButton*>("pipelineRenameNode");require(button,"Ordinary processor inspector lacks rename control");
        inspector_order(button);clipboard();rename_command(*model,*button);
    }
    void rename_command(AudioNodeModel& model,QPushButton& button){
        const auto before=editor.history().index();
        QTimer::singleShot(0,&editor,[]{for(const auto widgets=QApplication::topLevelWidgets();auto* widget:widgets)if(auto* dialog=qobject_cast<QInputDialog*>(widget)){dialog->setTextValue("Exact converter");dialog->accept();}});
        button.click();require(model.caption()=="Exact converter" && model.name()=="Converter" && editor.history().index()==before+1,"Inspector rename did not update user caption with one undo command");
        editor.history().undo();require(model.caption()!="Exact converter","Inspector rename undo did not restore default");editor.history().redo();
    }
    void reload_preset(){
        require(editor.save_preset("exact snapshot"),"Canonical preset save failed");preset=state.file_configs.ui.pipeline_presets.last().toObject()["id"].toString();
        rate->setText("90");emit rate->editingFinished();graph.deleteNode(3);require(editor.load_preset(preset),"Canonical preset reload failed");
        require(rate->text()=="120" && graph.numeric_graph().execution_interval==interval,"Preset replacement leaves stale persistent analysis target");
        verify_preset();
    }
    void verify_preset(){
        application::editor_graph::NumericProcessingGraph exported;QString error;require(editor.numeric_draft(exported,&error),qPrintable(QString("Preset export failed: ")+error));
        const auto& replacement=std::get<application::editor_graph::ConverterProcessingParameters>(exported.nodes[0].parameters).policy.nan_replacement;
        require(std::holds_alternative<std::uint64_t>(replacement),"Preset changes UInt64 literal tag");
        require(std::get<std::uint64_t>(replacement)==9007199254740993ULL,qPrintable(QString("Preset rounds exact UInt64 literal to ")+QString::number(std::get<std::uint64_t>(replacement))));
        require(graph.nodeData(3,QtNodes::NodeRole::Position).toPointF()==QPointF(420,230),"Preset loses node position");
        require(graph.delegateModel<AudioNodeModel>(3)->parameter_on_block("numericNan"),"Preset loses presentation flag");
        require(graph.delegateModel<AudioNodeModel>(3)->caption()=="Exact converter","Preset loses the user display name");
    }
    void inject_typed_extensions() {
        QByteArray encoded;
        require(bool(desktop::encode_numeric_graph(graph.numeric_graph(),encoded)), "Typed extension fixture encode failed");
        auto document=QJsonDocument::fromJson(encoded).object();
        auto nodes=document.value("nodes").toArray();
        auto node=nodes[0].toObject();
        const auto visual=editor.document().value("nodes").toArray()[0].toObject();
        node["position"]=visual.value("position");
        node["presentation"]=visual.value("internal-data").toObject().value("presentation");
        node["future_node"]=QJsonObject{{"value",42}};
        nodes[0]=node;
        document["nodes"]=nodes;
        document["future_graph"]=QJsonObject{{"value","retained"}};
        auto entries=state.file_configs.ui.pipeline_presets;
        auto saved=entries.last().toObject();
        saved["graph"]=document;
        entries[entries.size()-1]=saved;
        state.file_configs.ui.pipeline_presets=entries;
    }
    void typed_extensions() {
        inject_typed_extensions();
        require(editor.load_preset(preset),"Typed extension preset load failed");
        const auto saved=editor.document();
        const auto node=saved.value("nodes").toArray()[0].toObject();
        require(saved.value("future_graph").toObject().value("value")=="retained","Typed import loses graph extension");
        require(node.value("future_node").toObject().value("value")==42,"Typed import loses node extension");
        require(!node.contains("kind") && node.value("internal-data").toObject().contains("numeric_processing"),"Canonical processing fields polluted visual projection");
        verify_preset();
    }

    void apply(){
        applied.clear();editor.findChild<QPushButton*>("applyPipeline")->click();
        for(int i=0;i<100 && applied.isEmpty();++i)QTest::qWait(10);
        require(!applied.isEmpty() && applied.last()[1].toBool() && typedSave.count()>=1,"Canonical Apply not acknowledged by executor");
        require(!QJsonDocument(presenter.active_graph_document()).toJson().contains("inline_parameters"),"Presentation flags reached engine Apply snapshot");
        const auto snapshot=presenter.client().snapshot();
        const auto actual=pipeline::read_editor_graph(snapshot.processing);
        require(actual && actual->nodes.size()==1 && actual->nodes[0].id==3,"Apply did not reach canonical engine snapshot");
        graph.deleteNode(3);editor.flush_presentation();require(graph.has_numeric_nodes() && typedSave.count()>=2,"Empty draft drops owning save notification");
        require(editor.remove_preset(preset),"Preset removal failed");
    }
};
static void exact_document_checks(SchemeEditorWidget& editor,NumericEditorGraphModel& graph,GuiPresenter& presenter,GuiState& state,QSignalSpy& typedSave,QSignalSpy& applied){
    ExactDocumentChecks checks(editor,graph,presenter,state,typedSave,applied);
    checks.load();checks.rational_rate();checks.rejected_load();checks.rename();checks.reload_preset();checks.typed_extensions();checks.apply();
}
static application::editor_graph::NumericProcessingGraph diagnostic_graph(){
    auto scalar=numeric_editor::default_node("ScalarView");scalar.id=12;
    require(numeric_editor::set_dtype(scalar,application::editor_graph::PortDirection::Input,0,application::editor_numeric::DType::UInt64),"Diagnostic UInt64 input");
    application::editor_graph::NumericProcessingGraph graph;graph.graph_id="main";graph.nodes.push_back(scalar);return graph;
}
class PreviewLifecycleChecks {
    SchemeEditorWidget& editor;NumericEditorGraphModel& graph;GuiPresenter& presenter;QSignalSpy& applied;
    application::editor_graph::NumericProcessingGraph diagnostic=diagnostic_graph();AudioNodeModel* model=nullptr;
    std::unique_ptr<QWidget> card;QLabel* exact=nullptr;pipeline::EngineSnapshot snapshot;QJsonObject parameters;
    // Frame handles die before their arena; the fixture owns both across fences.
    PreviewPools pools;pipeline::DeliveredNumericFrame frame;
public:
    PreviewLifecycleChecks(SchemeEditorWidget& e,NumericEditorGraphModel& g,GuiPresenter& p,QSignalSpy& replies):editor(e),graph(g),presenter(p),applied(replies){}
    void load(){
        require(editor.load_numeric_draft(diagnostic),"Diagnostic graph load");applied.clear();editor.findChild<QPushButton*>("applyPipeline")->click();
        for(int i=0;i<100 && applied.isEmpty();++i)QTest::qWait(10);
        require(!applied.isEmpty() && applied.last()[1].toBool(),"Diagnostic graph Apply failed");
        model=graph.delegateModel<AudioNodeModel>(12);card.reset(model->preview_widget());exact=card->findChild<QLabel*>("previewExactValue");require(exact,"Registered diagnostic preview value absent");
        Q_EMIT editor.findChild<QtNodes::DataFlowGraphicsScene*>()->nodeSelected(12);
    }
    void publish(){
        for(int i=0;i<200 && presenter.client().snapshot().statuses.value("analyzer").state!=pipeline::State::Running;++i)QTest::qWait(10);
        require(presenter.client().snapshot().statuses.value("analyzer").state==pipeline::State::Running,"Preview fixture must run actual current graph");
        snapshot=presenter.client().snapshot();frame=scalar_delivery(pools,diagnostic.nodes[0],{snapshot.graph_revision,snapshot.epoch},9007199254740993ULL,1);
        emit presenter.numeric_frame_ready(frame);require(exact->text()=="9007199254740993","Connected presenter signal fails inline preview");parameters=model->save();
    }
    void visibility(){
        editor.hide();require(exact->text()==QStringLiteral("—"),"Hidden editor retains available stale diagnostic");
        emit presenter.numeric_frame_ready(frame);require(exact->text()==QStringLiteral("—"),"Hidden editor consumes numeric delivery");editor.show();
        emit presenter.numeric_frame_ready(frame);require(exact->text()=="9007199254740993","Reopened editor fails current delivery");
    }
    void revision_fence(){
        presenter.apply_pipeline_graph(editor.document());
        for(int i=0;i<200 && (presenter.client().snapshot().graph_revision==snapshot.graph_revision || presenter.graph_request_pending());++i)QTest::qWait(10);
        QCoreApplication::processEvents();
        require(presenter.client().snapshot().graph_revision>snapshot.graph_revision && presenter.client().snapshot().statuses.value("analyzer").state==pipeline::State::Running,"Apply did not advance the continuous graph");
        emit presenter.numeric_frame_ready(frame);require(exact->text()==QStringLiteral("—"),"New graph revision accepts stale preview frame");
    }
    void divergent_draft(){
        auto changed=*model->numeric_node();changed.enabled=false;require(graph.edit_node(12,changed),"Draft parameter edit failed");changed.enabled=true;require(graph.edit_node(12,changed),"Draft reenable failed");
        auto alternate=*model->numeric_node();numeric_editor::set_dtype(alternate,application::editor_graph::PortDirection::Input,0,application::editor_numeric::DType::Int64);require(graph.edit_node(12,alternate),"Diverging contract edit failed");
        emit presenter.numeric_frame_ready(frame);require(exact->text()==QStringLiteral("—"),"Divergent draft displays active graph data");require(parameters!=model->save(),"Fixture draft edit failed to change typed snapshot");
    }
    void foreign_graph(){
        auto bad=frame;auto context=std::make_shared<pipeline::NumericDeliveryContext>(*frame.context);context->endpoint.graph_id="foreign";bad.context=context;
        emit presenter.numeric_frame_ready(bad);require(exact->text()==QStringLiteral("—"),"Foreign graph populates inline preview");
        std::unique_ptr<QWidget> controls(model->parameter_widget());require(!controls->findChild<QCheckBox*>("numericBypass"),"Scalar sink must not expose identity bypass");
    }
};
static void editor_layout_checks(SchemeEditorWidget&,NumericEditorGraphModel&);
static void preview_lifecycle_checks(SchemeEditorWidget& editor,NumericEditorGraphModel& graph,GuiPresenter& presenter,QSignalSpy& applied){
    PreviewLifecycleChecks checks(editor,graph,presenter,applied);
    checks.load();checks.publish();checks.visibility();checks.revision_fence();checks.divergent_draft();checks.foreign_graph();
    editor_layout_checks(editor,graph);
}
static QJsonValue processing_snapshot(SchemeEditorWidget& editor){return editor.document().value("nodes").toArray().first().toObject().value("internal-data").toObject().value("numeric_processing");}
static void ordinary_layout_checks(SchemeEditorWidget& editor,NumericEditorGraphModel& graph,QtNodes::GraphicsView& view){
    const auto position=graph.nodeData(12,QtNodes::NodeRole::Position).toPointF();const auto scale=view.getScale();
    editor.hide();editor.show();QApplication::processEvents();
    require(graph.nodeData(12,QtNodes::NodeRole::Position).toPointF()==position && view.getScale()==scale,"Ordinary show resets explicit layout");
}
static void one_time_layout_checks(SchemeEditorWidget& editor,NumericEditorGraphModel& graph,QtNodes::GraphicsView& view){
    editor.hide();graph.setNodeData(12,QtNodes::NodeRole::Position,QPointF(9000,7000));editor.initialize_default_layout();QApplication::processEvents();
    require(graph.nodeData(12,QtNodes::NodeRole::Position).toPointF()==QPointF(9000,7000),"Default layout runs before editor viewport visible");
    const auto before=processing_snapshot(editor);editor.show();QApplication::processEvents();const auto arranged=graph.nodeData(12,QtNodes::NodeRole::Position).toPointF();
    require(arranged!=QPointF(9000,7000) && processing_snapshot(editor)==before,"One-time default layout missing or mutates processing");
    auto* scene=editor.findChild<QtNodes::DataFlowGraphicsScene*>();
    require(QLineF(view.mapToScene(view.viewport()->rect().center()),scene->itemsBoundingRect().center()).length()<5/view.getScale(),"Default fit fails to center ready viewport");
}
static void replacement_layout_checks(SchemeEditorWidget& editor,NumericEditorGraphModel& graph){
    graph.setNodeData(12,QtNodes::NodeRole::Position,QPointF(111,222));editor.hide();editor.show();QApplication::processEvents();
    require(graph.nodeData(12,QtNodes::NodeRole::Position).toPointF()==QPointF(111,222),"Default layout repeats and destroys user positions");
    editor.hide();editor.initialize_default_layout();require(editor.load_numeric_draft(diagnostic_graph()),"Explicit typed replacement rejected");graph.setNodeData(12,QtNodes::NodeRole::Position,QPointF(333,444));
    editor.show();QApplication::processEvents();require(graph.nodeData(12,QtNodes::NodeRole::Position).toPointF()==QPointF(333,444),"Stale initial layout overwrites explicit typed replacement");
}
static void editor_layout_checks(SchemeEditorWidget& editor,NumericEditorGraphModel& graph){
    auto* view=editor.findChild<QtNodes::GraphicsView*>();require(view,"Editor viewport absent");
    ordinary_layout_checks(editor,graph,*view);one_time_layout_checks(editor,graph,*view);replacement_layout_checks(editor,graph);
}
static std::shared_ptr<NumericEditorGraphModel> widget_graph(GuiState& state){
    state.file_configs.ui.autosave_enabled=false;state.file_configs.ui.pipeline_auto_apply=false;
    state.delegate_model_registry=std::make_shared<QtNodes::NodeDelegateModelRegistry>();
    for(const auto kinds=numeric_editor::model_catalog();const auto& kind:kinds)state.delegate_model_registry->registerModel([kind]{return std::make_unique<AudioNodeModel>(kind);},numeric_editor::category(kind));
    auto graph=std::make_shared<NumericEditorGraphModel>(state.delegate_model_registry);state.data_flow_graph=graph;
    application::editor_graph::NumericProcessingGraph empty;empty.graph_id="main";require(graph->set_numeric_graph(empty),"Empty canonical fixture rejected");state.file_configs.scene_graph=graph->save();return graph;
}
static void capability_refresh_preserves_draft(GuiState& state,NumericEditorGraphModel& graph) {
    const auto id=graph.addNode("Number");
    auto* node=graph.delegateModel<AudioNodeModel>(id);
    require(node,"Capability test node absent");
    QSignalSpy refreshed(node,&AudioNodeModel::parameter_structure_changed);
    const auto before=graph.save();
    state.editor_draft_modified=false;
    graph.set_admission_limits(numeric_editor::limits());
    require(refreshed.count()==1,"Capability refresh must update parameter controls");
    require(!state.editor_draft_modified && graph.save()==before,"Capability refresh must not record a graph edit");
    graph.deleteNode(id);
}
static void widget_acceptance_checks(){
        GuiState state;auto graph=widget_graph(state);
        GuiPresenter presenter(state,test_fixture::synthetic_engine_provider(false));SchemeEditorWidget editor(presenter);editor.resize(1000,700);editor.show();QApplication::processEvents();
        QSignalSpy typedSave(&editor,&SchemeEditorWidget::numeric_draft_changed),applied(&presenter,&GuiPresenter::graph_apply_finished);
        capture_status_checks(editor,presenter);
        capability_refresh_preserves_draft(state,*graph);
        widget_catalogue_checks(editor);connection_policy_checks(editor,*graph);pinned_capture_import(editor,*graph);connected_bypass_undo(editor,*graph);
        exact_document_checks(editor,*graph,presenter,state,typedSave,applied);
        preview_lifecycle_checks(editor,*graph,presenter,applied);
}
static void report_editor_phase(const char* phase) {
    QElapsedTimer timer;timer.start();
    std::fprintf(stderr,"editor phase=%s monotonic_ms=%lld\n",phase,static_cast<long long>(timer.msecsSinceReference()));
    std::fflush(stderr);
}

static void check_inline_validation_message(QWidget& body){
    auto* row=dynamic_cast<ui::FieldRow*>(body.findChild<QWidget*>("numericNan_row"));
    require(row,"Pinned field must have a validation row");
    auto* editor=row->editor();
    auto* layout=row->layout();
    require(layout && layout->count()==1 && !row->findChild<QLabel*>("validationMessage"),"A clean row must have a layout without decoration");
    const auto size=row->sizeHint(),minimum=row->minimumSizeHint();
    row->setHelp({});
    row->setError({});
    require(layout->count()==1 && editor->property("validationError").isValid() &&
            !editor->property("validationError").toBool() && editor->accessibleDescription().isEmpty() && editor->toolTip().isEmpty(),
            "Empty help and a clean update must avoid decoration and clear the accessible description and tooltip");
    const QString error=QStringLiteral("Inline field error");
    row->setError(error);
    auto* label=row->findChild<QLabel*>("validationMessage");
    require(label && label->isVisibleTo(row) && label->text()==error && label->accessibleName()==error &&
            editor->property("validationError").toBool() && editor->accessibleDescription()==error,
            "The first error must create a visible and accessible validation label");
    const QString help=QStringLiteral("Inline field help");
    row->setHelp(help);
    auto* help_label=qobject_cast<QLabel*>(layout->itemAt(1) ? layout->itemAt(1)->widget() : nullptr);
    require(layout->count()==3 && help_label && help_label->isVisibleTo(row) && help_label->text()==help &&
            layout->indexOf(label)==2 && editor->toolTip()==help && editor->accessibleDescription()==help,
            "Help added after an error must appear before the error and update the accessible description");
    row->setError({});
    require(row->findChild<QLabel*>("validationMessage")==label && label->isHidden() &&
            !editor->property("validationError").toBool() && editor->accessibleDescription()==help,
            "Clearing an error must retain the hidden label and restore the accessible help");
    row->setHelp({});
    require(help_label->isHidden() && editor->toolTip().isEmpty() && editor->accessibleDescription().isEmpty() &&
            row->sizeHint()==size && row->minimumSizeHint()==minimum,
            "Clearing help must restore clean geometry and clear the tooltip and accessible description");
    row->setError(error);
    row->setHelp(help);
    require(row->findChild<QLabel*>("validationMessage")==label && label->isVisibleTo(row) &&
            layout->indexOf(help_label)==1 && help_label->isVisibleTo(row),
            "Repeated errors and help must reuse their labels");
    row->setError({});
    row->setHelp({});
}

static void lazy_inline_fields_checks(){
    report_editor_phase("lazy node construct begin");
    AudioNodeModel node("Converter");
    report_editor_phase("lazy node construct end / embeddedWidget begin");
    std::unique_ptr<QWidget> body(node.embeddedWidget());
    report_editor_phase("lazy embeddedWidget end");
    const auto processing=node.numeric_node()->parameters;
    require(!body->findChild<QLineEdit*>("numericNan"),"Unpinned field eagerly creates an editor");
    report_editor_phase("lazy pin begin");
    require(node.set_parameter_on_block("numericNan",true),"Pinning a lazy field failed");
    report_editor_phase("lazy pin processEvents begin");QCoreApplication::processEvents();
    report_editor_phase("lazy pin end");
    QPointer<QLineEdit> edit=body->findChild<QLineEdit*>("numericNan");require(edit,"Pinned field was not materialized");
    check_inline_validation_message(*body);
    edit->setText("-");edit->setModified(true);emit edit->textEdited(edit->text());
    report_editor_phase("lazy unpin begin");
    require(node.set_parameter_on_block("numericNan",false),"Unpinning field failed");
    report_editor_phase("lazy unpin processEvents begin");QCoreApplication::processEvents();
    report_editor_phase("lazy unpin end");
    require(edit && body->findChild<QWidget*>("numericNan_row")->isHidden(),"Unpinning destroys the retained draft editor");
    report_editor_phase("lazy repin begin");
    require(node.set_parameter_on_block("numericNan",true),"Repinning field failed");
    report_editor_phase("lazy repin processEvents begin");QCoreApplication::processEvents();
    report_editor_phase("lazy repin end");
    require(edit && body->findChild<QLineEdit*>("numericNan")==edit && edit->text()=="-","Repinning loses the draft or rebuilds its editor");
    require(application::editor_graph::same_processing_parameters(processing,node.numeric_node()->parameters),"Presentation edits change numeric processing settings");
    report_editor_phase("lazy checks end / owners unwind begin");
}
static void model_acceptance_checks(){
    QStringList failures;
    const std::pair<const char*,void (*)()> checks[]{
        {"catalogue",catalogue_acceptance_checks},{"oscillator bank",oscillator_bank_acceptance_checks},
        {"dimensional editors",dimensional_editor_acceptance_checks},{"grouped layout",grouped_layout_acceptance_checks},
        {"bypass controls",bypass_controls_checks},{"canonical parameters",canonical_parameter_checks},
        {"selector repair",selector_repair_and_names_checks},{"preview model",preview_model_checks}};
    run_editor_check("lazy inline fields",lazy_inline_fields_checks,failures);
    for(const auto& [name,check]:checks)run_editor_check(name,check,failures);
    require(failures.isEmpty(),qPrintable(failures.join('\n')));
}
static bool run_editor_phase(const QByteArray& phase,QStringList& failures){
    const std::pair<const char*,void (*)()> phases[]{
        {"lazy",lazy_inline_fields_checks},{"catalogue",catalogue_acceptance_checks},
        {"oscillator",oscillator_bank_acceptance_checks},{"dimensional",dimensional_editor_acceptance_checks},
        {"grouped",grouped_layout_acceptance_checks},{"bypass",bypass_controls_checks},
        {"preview",preview_model_checks},{"widget",widget_acceptance_checks}};
    for(const auto& [name,check]:phases)if(phase==name){run_editor_check(name,check,failures);return true;}
    if(phase!="canonical")return false;
    run_editor_check("canonical parameters",canonical_parameter_checks,failures);
    run_editor_check("selector repair",selector_repair_and_names_checks,failures);
    return true;
}

int main(int argc,char** argv) {
    QApplication app(argc,argv);
    try {
        if(argc==2 && QByteArray(argv[1])=="--grouped-layout"){
            grouped_layout_acceptance_checks();qInfo("Grouped layout and painted port routing PASS");return 0;
        }
        QStringList failures;
        if(argc>1 && QByteArray(argv[1])=="--phase"){
            require(argc==3,"Expected --phase <editor acceptance phase>");
            require(run_editor_phase(QByteArray(argv[2]),failures),"Unknown editor acceptance phase");
            require(failures.isEmpty(),qPrintable(failures.join('\n')));
            return 0;
        }
        run_editor_check("model acceptance",model_acceptance_checks,failures);
        run_editor_check("widget acceptance",widget_acceptance_checks,failures);
        require(failures.isEmpty(),qPrintable(failures.join('\n')));
        qInfo("Canonical editor: catalog, atomic import, presets, Apply, exact bounded diagnostic, fences, live theme/RU/EN passed");return 0;
    }catch(const std::exception& error){qCritical("%s",error.what());return 1;}
}
