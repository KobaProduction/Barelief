#include <application/display_analysis.h>
#include "../support/desktop_frame_fixture.h"
#include <pipeline/graph_editor_access.h>
#include "../support/frame_access.h"
#include "isolated_gui_platform.h"
#include "../support/test_assertions.h"
#include "../support/synthetic_capture.h"
#include "music_gui_diagnostics.h"
#include <core_app/core_application.h>
#include <core_app/main_window.h>
#include <core_app/numeric_default_graph.h>
#include <core_app/numeric_view_adapter.h>
#include <core_app/plot_composition.h>
#include <graph_core/graph_lifecycle.h>
#include <core_app/scheme_editor/editor_widget.h>
#include <core_app/scheme_editor/numeric_editor_model.h>
#include <core_app/scheme_editor/audio_node_model.h>
#include <core_app/scheme_editor/node_parameter_model.h>
#include <desktop/editor_project_access.h>
#include <offline/profile_json.h>
#include <dsp_kernels/window_math.h>
#include <barelief/numeric_image_view.h>
#include <barelief/ui_text.h>
#include <QtNodes/internal/NodeGraphicsObject.hpp>
#include <QAction>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMenu>
#include <QLabel>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QThread>
#include <QStatusBar>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <mutex>

using namespace application::editor_numeric;
using signal_contracts::NumericView;
#define CHECK(x) do { if(!test_assertions::verify(bool(x),#x,__FILE__,__LINE__))return 1; } while(false)
static void trace_music_application() {
    if(!music_gui_diagnostics::enabled())return;
    music_gui_diagnostics::event("APPLICATION_QUERY_BEGIN");
    auto* app=qobject_cast<CoreApplication*>(QCoreApplication::instance());
    if(app)music_gui_diagnostics::application(app->presenter().client().snapshot().graph_revision,app->presenter().graph_request_pending());
    music_gui_diagnostics::event("APPLICATION_QUERY_END");
}
static bool wait_until(const std::function<bool()>& predicate,int timeout=7000) {
    music_gui_diagnostics::Scope trace("wait_until");
    music_gui_diagnostics::event("WAIT_TIMEOUT",timeout);trace_music_application();
    QElapsedTimer timer;timer.start();
    std::uint64_t iteration=0;
    while(timer.elapsed()<timeout){
        music_gui_diagnostics::iteration(++iteration);music_gui_diagnostics::event("PROCESS_EVENTS_BEGIN");
        QCoreApplication::processEvents();music_gui_diagnostics::event("PROCESS_EVENTS_END");
        music_gui_diagnostics::event("PREDICATE_BEGIN");const bool ready=predicate();music_gui_diagnostics::event("PREDICATE_END",ready);
        if(ready){trace_music_application();return true;}
        if(iteration%100==0)trace_music_application();
        QThread::msleep(5);
    }
    music_gui_diagnostics::event("FINAL_PREDICATE_BEGIN");const bool ready=predicate();music_gui_diagnostics::event("FINAL_PREDICATE_END",ready);
    trace_music_application();return ready;
}
static void trace_music_frame(int node,signal_contracts::Status status,const pipeline::DeliveredNumericFrame& frame,long long filled=-1) {
    if(!music_gui_diagnostics::enabled())return;
    if(!frame.frame){music_gui_diagnostics::endpoint(node,int(status),false,0,0,filled);return;}
    const auto& value=pipeline::frame_view(frame.frame);const auto* view=std::get_if<NumericView>(&value.payload);
    if(!view || !view->contract){music_gui_diagnostics::endpoint(node,int(status),value.stamp.available,0,0,filled);return;}
    music_gui_diagnostics::endpoint(node,int(status),value.stamp.available,view->actual[0],view->contract->shape.rank==signal_contracts::Rank::Matrix?view->actual[1]:1,filled);
}
static QByteArray read(const QString& path) {QFile f(path);return f.open(QIODevice::ReadOnly)?f.readAll():QByteArray{};}
static bool write_tones(const QString& path) {
    constexpr unsigned rate=48000,samples=48000;
    QByteArray bytes;auto word=[&](unsigned value,unsigned width){for(unsigned b=0;b<width;++b)bytes.append(char(value>>(8*b)));};
    bytes.append("RIFF",4);word(36+samples*2,4);bytes.append("WAVEfmt ",8);word(16,4);word(1,2);word(1,2);word(rate,4);word(rate*2,4);word(2,2);word(16,2);bytes.append("data",4);word(samples*2,4);
    for(unsigned i=0;i<samples;++i) {
        double value=0;for(unsigned tone=0;tone<8;++tone)value+=.04*std::sin(6.283185307179586*(130.+tone*tone*173.)*i/rate+.3*std::sin(double(i)/rate+tone));
        word(unsigned(std::int16_t(value*32767)),2);
    }
    QFile file(path);return file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size();
}
static bool separated_layout(MainWindow* window,NumericEditorGraphModel* model) {
    auto* editor=window->findChild<SchemeEditorWidget*>();if(!editor)return false;
    auto* scene=editor->findChild<QtNodes::DataFlowGraphicsScene*>();if(!scene)return false;
    std::vector<QRectF> bounds;
    for(auto id:model->allNodeIds()) {
        auto* item=scene->nodeGraphicsObject(id);if(!item)return false;
        const auto rectangle=item->sceneBoundingRect();if(rectangle.isEmpty())return false;
        for(const auto& previous:bounds)if(rectangle.intersects(previous))return false;
        bounds.push_back(rectangle);
    }
    return !bounds.empty();
}
static bool finite_values(const pipeline::DeliveredNumericFrame& frame) {
    if(!frame.frame.stamp().available)return false;
    const auto view=frame.frame.description();
    if(!view || !view->dtype)return false;
    const auto columns=view->shape==pipeline::SessionFrameShape::Matrix?view->extents[1]:1;
    for(size_t plane=0;plane<view->planes;++plane)
        for(size_t row=0;row<view->extents[0];++row)for(size_t column=0;column<columns;++column) {
            const auto value=frame.frame.number(plane,row,column);
            if(!value || !std::visit([](auto x){return std::isfinite(double(x));},*value))return false;
        }
    return true;
}
// Test-only capture adapter keeps all eight moving tones below every selected
// native Nyquist; no branch opens a host audio device or playback stream.
class MusicCapture final : public pipeline::IAudioSource {
    std::unique_ptr<pipeline::IAudioSource> worker_;
    static QJsonObject bounded(QJsonObject parameters) {parameters["maximum_hz"]=10000.;parameters["tones"]=8;return parameters;}
public:
    explicit MusicCapture(pipeline::AudioSourceKind kind):worker_(std::make_unique<test_fixture::SyntheticCapture>(kind,true,kind==pipeline::AudioSourceKind::SystemOutput)){}
    void start()override{worker_->start();}void stop()override{worker_->stop();}
    void configure(const QJsonObject& p)override{worker_->configure(bounded(p));}
    bool reconfigure_live(const QJsonObject& p)override{return worker_->reconfigure_live(bounded(p));}
    bool is_running()const override{return worker_->is_running();}
    pipeline::AudioSourceKind source()const override{return worker_->source();}
    pipeline::AudioSourceDiagnostics diagnostics()const override{return worker_->diagnostics();}
    void set_audio_handler(AudioHandler h)override{worker_->set_audio_handler(std::move(h));}
    void set_status_handler(StatusHandler h)override{worker_->set_status_handler(std::move(h));}
    void set_lifecycle_handler(LifecycleHandler h)override{worker_->set_lifecycle_handler(std::move(h));}
};
static int analysis_dialog_workflow(MainWindow* window,QMenu* tools,const QTemporaryDir& directory) {
    music_gui_diagnostics::Scope trace("analysis_dialog_workflow");
    auto* analyze=tools->findChild<QAction*>("musicFileAnalysis");CHECK(analyze);analyze->trigger();
    auto* analysis=window->findChild<QDialog*>("musicAnalysisDialog");CHECK(analysis);
    auto* files=analysis->findChild<QListWidget*>("musicFiles");auto* analyze_run=analysis->findChild<QPushButton*>("musicRun");
    auto* analysis_status=analysis->findChild<QLabel*>("musicStatus");
    auto* save=analysis->findChild<QPushButton*>("musicSaveScan");
    auto* statistics=analysis->findChild<QTableWidget*>("musicCompositionStatistics");
    CHECK(files&&analyze_run&&analysis_status&&save&&statistics);
    const auto wav=directory.filePath("eight-changing-tones.wav");CHECK(write_tones(wav));files->addItem(wav);analyze_run->click();
    const bool completed=wait_until([&]{return save->isEnabled()&&statistics->rowCount()==1;});
    if(!completed)std::fprintf(stderr,"Music analysis results: run=%d save=%d rows=%d status=%s\n",int(analyze_run->isEnabled()),int(save->isEnabled()),statistics->rowCount(),qPrintable(analysis_status->text()));
    CHECK(completed);
    CHECK(!analyze_run->isEnabled()&&statistics->rowCount()==1);
    CHECK(wait_until([&]{return analysis->findChild<QPushButton*>("musicSaveProfile")->isEnabled();}));
    delete analysis;
    return 0;
}
static int benchmark_restart(MainWindow* window,QAction* comparison,QDialog* dialog) {
    delete dialog;
    comparison->trigger();dialog=window->findChild<QDialog*>("resamplerComparisonDialog");CHECK(dialog);
    auto* run=dialog->findChild<QPushButton*>("runResamplerComparison");CHECK(run);run->click();delete dialog;QCoreApplication::processEvents();
return 0;
}

static int benchmark_results(QDialog* dialog,QPushButton* run) {
    auto* table=dialog->findChild<QTableWidget*>("resamplerComparisonResults");CHECK(table);
    CHECK(wait_until([&]{return run->isEnabled()&&table->item(5,1)!=nullptr;}));
    for(int row=0;row<6;++row) {
        CHECK(table->item(row,1)&&table->item(row,1)->text().toUInt()>0);
        std::printf("Benchmark mode %d Fs=%s prepare_us=%s p50_us=%s p95_us=%s owned_bytes=%s delay_input_samples=%s\n",row,
            table->item(row,1)->text().toUtf8().constData(),table->item(row,2)->text().toUtf8().constData(),
            table->item(row,3)->text().toUtf8().constData(),table->item(row,4)->text().toUtf8().constData(),
            table->item(row,5)->text().toUtf8().constData(),table->item(row,6)->text().toUtf8().constData());
    }
return 0;
}
static int benchmark_dialog_lifecycle(MainWindow* window,QMenu* menu) {
    music_gui_diagnostics::Scope trace("benchmark_dialog_lifecycle");
    // Benchmark normal completion and destruction while its worker is running.
    auto* tools=window->findChild<QMenu*>("analysisToolsMenu");CHECK(tools);
    CHECK(!menu->findChild<QAction*>("resamplerComparison") && !menu->findChild<QAction*>("musicFileAnalysis"));
    auto* comparison=tools->findChild<QAction*>("resamplerComparison");CHECK(comparison);
    comparison->trigger();auto* dialog=window->findChild<QDialog*>("resamplerComparisonDialog");CHECK(dialog);
    auto* run=dialog->findChild<QPushButton*>("runResamplerComparison");CHECK(run);run->click();
    if(const auto result=benchmark_results(dialog,run))return result;
    if(const auto result=benchmark_restart(window,comparison,dialog))return result;
return 0;
}

static int publish_reloaded_music(CoreApplication& app,MainWindow* window,const QString& input_path,const QByteArray& original,const auto& reloaded,const auto& saved,const auto& query) {
    music_gui_diagnostics::Scope trace("publish_reloaded_music");
pipeline::DeliveredNumericFrame note;
    desktop::NumericDraftPresentation reloaded_display;CHECK(desktop::read_numeric_presentation(saved,reloaded_display));
    auto* editor=window->findChild<SchemeEditorWidget*>();CHECK(editor);QString reload_error;
    CHECK(editor->load_numeric_draft(reloaded,&reload_error,reloaded_display.node_adapters));
    const auto reload_revision=app.presenter().client().snapshot().graph_revision;CHECK(app.presenter().apply_pipeline_graph({}));
    CHECK(wait_until([&]{return !app.presenter().graph_request_pending()&&app.presenter().client().snapshot().graph_revision>reload_revision&&query(7,note);}));
    CHECK(read(input_path)==original);
return 0;
}

static bool profile_gains_preserved(const application::editor_graph::NumericProcessingGraph& graph,const std::vector<float>& expected) {
    for(const auto& node:graph.nodes)if(node.id==6)
        for(const auto& parameter:std::get<application::editor_graph::TransformProcessingParameters>(node.parameters).values)
            if(parameter.key=="gains")return std::get<application::editor_graph::NumericArray>(parameter.value).values==expected;
    return false;
}
static int save_reload_workflow(CoreApplication& app,MainWindow* window,NumericEditorGraphModel* model,const QString& input_path,const QString& saved_path,const QByteArray& original,const QByteArray& profile_json,const auto& query) {
    music_gui_diagnostics::Scope trace("save_reload_workflow");
pipeline::DeliveredNumericFrame note;
    CHECK(read(input_path)==original);app.save_configuration_as(saved_path);CHECK(QFile::exists(saved_path));
    desktop::NumericProjectDocument saved;application::editor_graph::NumericProcessingGraph reloaded;CHECK(desktop::load_numeric_project(saved_path,saved,reloaded));
    CHECK(reloaded.execution_interval==(Ratio{1,64}));CHECK(reloaded.nodes.size()==model->numeric_graph().nodes.size());
    desktop_analysis::offline::ProfileDocument profile;QString profile_error;
    CHECK(desktop_analysis::offline::decode_profile(profile_json,profile,profile_error));
    CHECK(profile_gains_preserved(reloaded,profile.profile.gains));
    if(const auto result=publish_reloaded_music(app,window,input_path,original,reloaded,saved,query))return result;
return 0;
}

static int select_music_stream(CoreApplication& app,NumericEditorGraphModel* model,const auto& query,int stream) {
    music_gui_diagnostics::Scope trace("select_music_stream");
pipeline::DeliveredNumericFrame note;
        auto* selector=model->delegateModel<AudioNodeModel>(200);CHECK(selector);
        const auto revision=app.presenter().client().snapshot().graph_revision;CHECK(selector->select_input(domain::PortId(stream)));
        CHECK(wait_until([&]{return !app.presenter().graph_request_pending()&&app.presenter().client().snapshot().graph_revision>revision&&query(7,note);}));
return 0;
}
static int select_music_source(CoreApplication& app,NumericEditorGraphModel* model,const auto& query) {
    for(int stream:{1,0}) {
        if(const auto result=select_music_stream(app,model,query,stream))return result;
    }
return 0;
}
static QString profile_gains_text(const std::vector<float>& gains) {
    QStringList values;
    for(const auto gain:gains)values.append(QString::number(gain,'g',9));
    return values.join(',');
}
static int load_music_profile(NumericEditorGraphModel* model,const QString& path,const QByteArray& original,const auto& edit) {
    music_gui_diagnostics::Scope trace("load_music_profile");
    desktop_analysis::offline::ProfileDocument loaded;QString error;
    CHECK(desktop_analysis::offline::load_profile(path,loaded,error));
    CHECK(desktop_analysis::offline::encode_profile(loaded)==original);
    const auto* normalizer=model->delegateModel<AudioNodeModel>(6)->numeric_node();
    const auto input=std::get<NumericContract>(normalizer->inputs[0].contract.view());
    CHECK(loaded.profile.compatibility.sample_rate==input.clock.sample_rate && loaded.profile.gains.size()==input.shape.extents[0].maximum);
    CHECK(edit(6,"gains",profile_gains_text(loaded.profile.gains)));
    CHECK(edit(6,"mode",2));
    const auto* status=model->delegateModel<AudioNodeModel>(6)->parameter_model()->field("frequencyProfileStatus");
    CHECK(status && std::get<QString>(status->read())==ui::text("Frequency profile attached"));
    return 0;
}
static int profile_and_source_selection(CoreApplication& app,NumericEditorGraphModel* model,const QTemporaryDir& directory,const auto& query,const auto& edit,QByteArray& profile_json) {
    music_gui_diagnostics::Scope trace("profile_and_source_selection");
pipeline::DeliveredNumericFrame note;
    // A real canonical profile document from the offline export adapter.
    desktop_analysis::offline::ProfileDocument profile;
    profile.profile.compatibility.resampler_mode=application::frequency_analysis::ResamplerMode::CompactFir;
    profile.profile.gains.assign(2049,1.f);profile.profile.mean_spectrum.assign(2049,.1);
    profile.preserved["future_padding"]=QString(96*1024,QLatin1Char('p'));
    profile_json=desktop_analysis::offline::encode_profile(profile);CHECK(profile_json.size()>64*1024&&profile_json.size()<=1024*1024);
    std::printf("Canonical test profile JSON bytes=%lld\n",static_cast<long long>(profile_json.size()));std::fflush(stdout);
    const auto profile_path=directory.filePath("frequency-profile.json");
    {QFile file(profile_path);CHECK(file.open(QIODevice::WriteOnly)&&file.write(profile_json)==profile_json.size());}
    if(const auto result=load_music_profile(model,profile_path,profile_json,edit))return result;
    CHECK(std::get<int>(model->delegateModel<AudioNodeModel>(6)->parameter_model()->field("mode")->read())==2);
    if(const auto result=select_music_source(app,model,query))return result;
    CHECK(model->edit_execution_interval({1,64}));
    CHECK(wait_until([&]{return !app.presenter().graph_request_pending()&&query(7,note);}));
return 0;
}

static int music_projection_representations(const auto& edit) {
    music_gui_diagnostics::Scope trace("music_projection_representations");
    using enum application::display_analysis::SpectrumProjection;
    const auto choices=application::display_analysis::amplitude_spectrum_projections();
    for(const auto representation:{Magnitude,PeakAmplitude,Psd,RmsAmplitude,BinPower,WindowScaledMagnitude,Power}){
        const auto found=std::find(choices.begin(),choices.end(),representation);
        CHECK(found!=choices.end() && edit(30,"representation",int(found-choices.begin())));
    }
return 0;
}
static int broadband_projection_cells(const auto& query,const auto& edit) {
    music_gui_diagnostics::Scope trace("broadband_projection_cells");
pipeline::DeliveredNumericFrame broad;
    if(const auto result=music_projection_representations(edit))return result;
    CHECK(edit(33,"bits",1));CHECK(query(7,broad));CHECK(std::get<NumericView>(pipeline::frame_view(broad.frame).payload).contract->dtype==signal_contracts::DType::UInt16);
    CHECK(edit(33,"bits",0));
    CHECK(edit(31,"boundaries_hz",QString{"0,60,120,300,650,1250,3500,7000,16000"}));
    CHECK(query(7,broad));CHECK(std::get<NumericView>(pipeline::frame_view(broad.frame).payload).actual[1]==56);
return 0;
}
static int projection_and_cells(NumericEditorGraphModel* model,const auto& query,const auto& edit) {
    music_gui_diagnostics::Scope trace("projection_and_cells");
pipeline::DeliveredNumericFrame note;
    if(const auto result=broadband_projection_cells(query,edit))return result;
    CHECK(edit(32,"notes",NumericLiteral{std::int64_t{24}}));CHECK(query(7,note));CHECK(std::get<NumericView>(pipeline::frame_view(note.frame).payload).actual[1]==32);
    auto* notes=model->delegateModel<AudioNodeModel>(32);CHECK(notes&&notes->parameter_model()->field("noteGridReadout"));
    CHECK(std::get<QString>(notes->parameter_model()->field("noteGridReadout")->read()).contains("C3"));
    CHECK(edit(6,"manual_gain",NumericLiteral{2.}));CHECK(edit(6,"mode",1));
return 0;
}

static int music_resampler_mode(const auto& query,const auto& edit,int mode) {
    music_gui_diagnostics::Scope trace("music_resampler_mode");
    music_gui_diagnostics::edit(201,"mode",mode);
pipeline::DeliveredNumericFrame pcm;
        CHECK(edit(201,"mode",mode));CHECK(query(201,pcm));
        CHECK(std::get<NumericView>(pipeline::frame_view(pcm.frame).payload).contract->clock.sample_rate==32768);
return 0;
}
static int verify_music_bypass_draft(CoreApplication& app,NumericEditorGraphModel* model,const application::editor_graph::NumericProcessingGraph& working,std::uint64_t revision) {
    application::editor_graph::NumericProcessingGraph exported;QString error;
    CHECK(!model->export_numeric_graph(exported,&error)&&!error.isEmpty());
    const auto applied=app.presenter().applied_numeric_graph();
    CHECK(applied&&application::editor_graph::same_numeric_processing_graph(working,*applied));
    CHECK(!app.presenter().graph_request_pending()&&app.presenter().client().snapshot().graph_revision==revision);
    return 0;
}
static int music_resampler_bypass_draft(CoreApplication& app,NumericEditorGraphModel* model) {
    music_gui_diagnostics::Scope trace("music_resampler_bypass_draft");
    const auto working=app.presenter().applied_numeric_graph();CHECK(working);
    const auto revision=app.presenter().client().snapshot().graph_revision;
    auto* resampler=model->delegateModel<AudioNodeModel>(201);
    const auto* field=resampler?resampler->parameter_model()->field("mode"):nullptr;CHECK(field&&field->read);
    const auto original=field->read();
    music_gui_diagnostics::edit(201,"bypass_mode",0);music_gui_diagnostics::event("BYPASS_EDIT_BEGIN");
    CHECK(resampler->parameter_model()->edit("mode",0));
    music_gui_diagnostics::event("BYPASS_EDIT_END");
    if(const int failure=verify_music_bypass_draft(app,model,*working,revision);failure)return failure;
    music_gui_diagnostics::event("BYPASS_RESTORE_BEGIN");
    CHECK(resampler->parameter_model()->edit("mode",original));
    music_gui_diagnostics::event("BYPASS_RESTORE_END");
    application::editor_graph::NumericProcessingGraph restored;QString error;CHECK(model->export_numeric_graph(restored,&error));
    return 0;
}


static void music_fft_literal(application::editor_graph::ConfiguredProcessingNode& node,const char* key,NumericLiteral value) {
    auto& parameters=std::get<application::editor_graph::TransformProcessingParameters>(node.parameters).values;
    const auto found=std::find_if(parameters.begin(),parameters.end(),[key](const auto& field){return field.key==key;});
    if(found==parameters.end())parameters.push_back({key,value});else found->value=value;
}
static void music_fft_parameters(application::editor_graph::ConfiguredProcessingNode& node,std::uint64_t size,double sample_rate) {
    if(node.id==2)music_fft_literal(node,"size",size);
    if(node.id==4 || node.id==5 || node.id==30 || node.id==6)music_fft_literal(node,"fft_size",size);
    if(node.id==31 || node.id==32)music_fft_literal(node,"bin_hz",sample_rate/double(size));
    if(node.id==32){
        music_fft_literal(node,"coherent_gain",dsp_kernels::window_sum(size,dsp_kernels::WindowFunction::Hann));
        music_fft_literal(node,"power_bandwidth_hz",1.5*sample_rate/double(size));
    }
}
static int commit_music_geometry(CoreApplication& app,NumericEditorGraphModel* model,const auto& query,const application::editor_graph::NumericProcessingGraph& requested,int changed_node,int observed_node) {
    music_gui_diagnostics::Scope trace("commit_music_geometry");
    const auto revision=app.presenter().client().snapshot().graph_revision;
    application::editor_graph::NumericProcessingGraph evaluated,executable;
    CHECK(application::editor_graph::resolve_numeric_parameter_bindings(requested,numeric_editor::limits(),evaluated,executable,changed_node));
    CHECK(model->edit_nodes(evaluated.nodes));
    CHECK(wait_until([&]{pipeline::DeliveredNumericFrame terminal,changed;
        return !app.presenter().graph_request_pending()&&app.presenter().client().snapshot().graph_revision>revision&&query(7,terminal)&&query(observed_node,changed);}));
    return 0;
}
static void music_text_parameter(application::editor_graph::ConfiguredProcessingNode& node,const char* key,std::string value) {
    auto& fields=std::get<application::editor_graph::TransformProcessingParameters>(node.parameters).values;
    const auto found=std::find_if(fields.begin(),fields.end(),[key](const auto& field){return field.key==key;});
    if(found==fields.end())fields.push_back({key,std::move(value)});else found->value=std::move(value);
}
static int edit_music_rate(CoreApplication& app,NumericEditorGraphModel* model,const auto& query,std::uint64_t rate) {
    music_gui_diagnostics::Scope trace("edit_music_rate");
    music_gui_diagnostics::edit(201,"output_rate",static_cast<long long>(rate));
    auto requested=model->numeric_graph();
    const auto* fft=model->delegateModel<AudioNodeModel>(4)->numeric_node();
    const auto size=std::get<NumericContract>(fft->inputs[0].contract.view()).shape.extents[0].maximum;
    for(auto& node:requested.nodes){
        music_fft_parameters(node,size,double(rate));
        if(node.id==201)music_fft_literal(node,"output_rate",rate);
        if(node.id==5||node.id==6||node.id==30)music_fft_literal(node,"sample_rate",rate);
    }
    return commit_music_geometry(app,model,query,requested,201,201);
}
static int resampler_modes_and_rate(CoreApplication& app,NumericEditorGraphModel* model,const auto& query,const auto& edit) {
    music_gui_diagnostics::Scope trace("resampler_modes_and_rate");
    pipeline::DeliveredNumericFrame pcm;
    if(const int failure=music_resampler_bypass_draft(app,model);failure)return failure;
    // This route carries Float32; Q15 has separate PCM16 pipeline coverage.
    for(const std::string_view mode:{"existing_fir","compact_fir","speex","iir","linear","existing_fir"}) {
        const auto choices=application::editor_numeric::resampler_policies();
        const auto found=std::find_if(choices.begin(),choices.end(),[mode](const auto& choice){return choice.id==mode;});
        CHECK(found!=choices.end());
        if(const int failure=music_resampler_mode(query,edit,int(std::distance(choices.begin(),found)));failure)return failure;
    }
    if(const int failure=edit_music_rate(app,model,query,32000);failure)return failure;
    CHECK(query(201,pcm));CHECK(std::get<NumericView>(pipeline::frame_view(pcm.frame).payload).contract->clock.sample_rate==32000);
    return edit_music_rate(app,model,query,32768);
}
static void music_window_calibration(application::editor_graph::ConfiguredProcessingNode& node,signal_contracts::WindowFunction function,std::uint64_t size,double rate) {
    const auto name=std::string(signal_contracts::window_function_name(function));
    if(node.id==3)music_text_parameter(node,"function",name);
    if(node.id==5||node.id==6||node.id==30)music_text_parameter(node,"window_function",name);
    if(node.id==32){
        const auto sum=dsp_kernels::window_sum(size,function);
        music_fft_literal(node,"coherent_gain",sum);
        music_fft_literal(node,"power_bandwidth_hz",rate*dsp_kernels::window_square_sum(size,function)/(sum*sum));
    }
}
static int music_window_function_choices(CoreApplication& app,NumericEditorGraphModel* model,const auto& query) {
    music_gui_diagnostics::Scope trace("music_window_function_choices");
    using enum signal_contracts::WindowFunction;
    for(const auto function:{Hamming,Blackman,Rectangular,Bartlett,BlackmanHarris,FlatTop,Hann}){
        music_gui_diagnostics::edit(3,"function",int(function));
        auto requested=model->numeric_graph();
        const auto* fft=model->delegateModel<AudioNodeModel>(4)->numeric_node();
        const auto input=std::get<NumericContract>(fft->inputs[0].contract.view());
        for(auto& node:requested.nodes)music_window_calibration(node,function,input.shape.extents[0].maximum,double(input.clock.sample_rate));
        if(const int failure=commit_music_geometry(app,model,query,requested,3,3);failure)return failure;
    }
    return 0;
}
static int edit_music_fft_geometry(CoreApplication& app,NumericEditorGraphModel* model,const auto& query,std::uint64_t size) {
    music_gui_diagnostics::Scope trace("edit_music_fft_geometry");
    music_gui_diagnostics::edit(2,"size",static_cast<long long>(size));
    auto requested=model->numeric_graph();
    const auto* fft=model->delegateModel<AudioNodeModel>(4)->numeric_node();
    const auto sample_rate=std::get<NumericContract>(fft->inputs[0].contract.view()).clock.sample_rate;
    for(auto& node:requested.nodes)music_fft_parameters(node,size,double(sample_rate));
    return commit_music_geometry(app,model,query,requested,2,4);
}
static int resamplers_and_fft(CoreApplication& app,NumericEditorGraphModel* model,const auto& query,const auto& edit) {
    music_gui_diagnostics::Scope trace("resamplers_and_fft");
pipeline::DeliveredNumericFrame fft;
    if(const auto result=resampler_modes_and_rate(app,model,query,edit))return result;
    if(const auto result=music_window_function_choices(app,model,query))return result;
    if(const auto result=edit_music_fft_geometry(app,model,query,512))return result;
    CHECK(query(4,fft));CHECK(std::get<NumericView>(pipeline::frame_view(fft.frame).payload).actual[0]==257);
    if(const auto result=edit_music_fft_geometry(app,model,query,4096))return result;
    CHECK(query(4,fft));CHECK(std::get<NumericView>(pipeline::frame_view(fft.frame).payload).actual[0]==2049);
    CHECK(edit(4,"radix",1));CHECK(edit(4,"radix",0));
return 0;
}

static bool edit_music_parameter(CoreApplication& app,NumericEditorGraphModel* model,MainWindow* window,QString& edit_rejection,const auto& query,int id,const char* field,const NodeParameterModel::Value& value) {
    music_gui_diagnostics::Scope trace("edit_music_parameter");
    music_gui_diagnostics::edit(id,field);trace_music_application();

        const auto revision=app.presenter().client().snapshot().graph_revision;
        edit_rejection.clear();auto* node=model->delegateModel<AudioNodeModel>(id);
        const auto* descriptor=node?node->parameter_model()->field(field):nullptr;
        const bool unchanged=descriptor&&descriptor->read&&descriptor->read()==value;
        const bool committed=node&&node->parameter_model()->edit(field,value);
        music_gui_diagnostics::event("EDIT_COMMITTED",committed);
        const bool ready=committed&&wait_until([&]{pipeline::DeliveredNumericFrame result,changed;const auto current=app.presenter().client().snapshot().graph_revision;return !app.presenter().graph_request_pending()&&(unchanged?current==revision:current>revision)&&query(7,result)&&query(id,changed);});
        if(!ready) {
            pipeline::DeliveredNumericFrame changed;const bool delivered=query(id,changed);
            std::fprintf(stderr,"Edit failure node=%d field=%s committed=%d before_rev=%llu after_rev=%llu pending=%d current_tap=%d rejection=%s statusbar=%s\n",id,field,committed,
                static_cast<unsigned long long>(revision),static_cast<unsigned long long>(app.presenter().client().snapshot().graph_revision),
                app.presenter().graph_request_pending(),delivered,edit_rejection.toUtf8().constData(),window->statusBar()->currentMessage().toUtf8().constData());
            std::fprintf(stderr,"Edit diagnostics=%s\n",QJsonDocument(app.pipeline().snapshot().diagnostics).toJson(QJsonDocument::Compact).constData());
        }
        music_gui_diagnostics::event("EDIT_RESULT",ready);return ready;
}

static int export_project(CoreApplication& app,MainWindow* window,const QString& export_path) {
    music_gui_diagnostics::Scope trace("export_project");
    if(!export_path.isEmpty()) {
        CHECK(!QFile::exists(export_path));app.save_configuration_as(export_path);
        if(!QFile::exists(export_path))std::fprintf(stderr,"Save As failed: %s\n",window->statusBar()->currentMessage().toUtf8().constData());
        CHECK(QFile::exists(export_path));
    }
return 0;
}

static int render_history_image(const pipeline::DeliveredNumericFrame& history,presentation::NumericViewAdapter& adapter,const auto& endpoint,const QString& image_dir) {
    music_gui_diagnostics::Scope trace("render_history_image");
    NumericImageView image;image.resize(640,360);
    presentation::NumericImagePort port;port.set_matrix=[&](const auto& rows){image.set_matrix(rows);};
    port.set_axis_metadata=[&](const auto& axes){return image.set_axis_metadata(axes);};
    port.set_snapshot=[&](auto snapshot,bool age){image.set_snapshot(std::move(snapshot),age);};
    presentation::NumericRenderTarget target;target.image=&port;target.visible=true;
    target.axes={true,true};
    const auto view=std::get<NumericView>(pipeline::frame_view(history.frame).payload);
    const auto limits=pipeline::core_editor_limits(numeric_editor::limits());
    domain::OwnedProcessingContract raw;
    CHECK(domain::own_processing_contract(*view.contract,limits.frame,limits.max_owned_metadata_bytes,raw)==signal_contracts::Status::ok);
    const auto contract=pipeline::editor_owned_contract(std::move(raw));
    target.presentation=presentation::audio_plot_presentation(std::get<NumericContract>(contract.view()));
    target.presentation.value_title="Quantized code (Y)";
    CHECK(adapter.render(endpoint(7),0,target)==pipeline::SessionStatus::ok);
    CHECK(image.value_count()==512*64 && image.peak_value()>0);
    CHECK(!image.numeric_raster().isNull());
    if(!image_dir.isEmpty()){
        CHECK(QDir().mkpath(image_dir));
        CHECK(image.numeric_raster().save(QDir(image_dir).filePath("combined-music.png")));
    }
    return 0;
}
static int render_histories(CoreApplication& app,const auto& endpoint,const QString& image_dir) {
    music_gui_diagnostics::Scope trace("render_histories");
    // The single research History contains 512 x (16 broadband + 48 note) UInt8 codes.
    std::uint64_t ordinal=0,filled=0;pipeline::DeliveredNumericFrame history;
    CHECK(desktop_frame_fixture::query_until_ready(app.pipeline(),endpoint(7),history,&ordinal,&filled)==signal_contracts::Status::ok);
    presentation::NumericViewAdapter adapter({1,{512,96,1024*1024,{false,512*96}},{false,512*96}});
    CHECK(adapter.bind(endpoint(7))==pipeline::SessionStatus::ok);
    CHECK(adapter.accept_history_snapshot(history,ordinal,filled)==pipeline::SessionStatus::ok);
    return render_history_image(history,adapter,endpoint,image_dir);
}

static int filled_histories(CoreApplication& app,const auto& endpoint) {
    music_gui_diagnostics::Scope trace("filled_histories");
    pipeline::DeliveredNumericFrame history;
    std::uint64_t ordinal=0,filled=0;
    CHECK(wait_until([&]{music_gui_diagnostics::event("HISTORY_QUERY_BEGIN");
        const auto status=desktop_frame_fixture::query(app.pipeline(),endpoint(7),history,&ordinal,&filled);
        trace_music_frame(7,status,history,filled);music_gui_diagnostics::event("HISTORY_QUERY_END");return status==signal_contracts::Status::ok&&filled==512;},16000));
    const auto view=std::get<NumericView>(pipeline::frame_view(history.frame).payload);
    CHECK(view.actual[0]==512 && view.actual[1]==64 && view.contract->dtype==signal_contracts::DType::UInt8);
    CHECK(view.contract->shape.rank==signal_contracts::Rank::Matrix && 512*view.actual[1]==32768);
    CHECK(view.storage.size()==32768);
    std::printf("Research History PASS: 512x64 UInt8, payload=%zu bytes, all 512 rows delivered\n",view.storage.size());
    return 0;
}

static int initial_music_delivery(CoreApplication& app,const auto& graph_id,const auto& endpoint,const auto& query) {
    music_gui_diagnostics::Scope trace("initial_music_delivery");
    pipeline::DeliveredNumericFrame broad,pcm,fft,phase,power;
    const bool initial_ready=wait_until([&]{return query(7,broad)&&query(201,pcm)&&query(4,fft)&&query(5,power)&&query(30,phase);});
    if(!initial_ready) {
        std::fprintf(stderr,"Initial music query failure graph=%s revision=%llu diagnostics=%s\n",graph_id.c_str(),
            static_cast<unsigned long long>(app.presenter().client().snapshot().graph_revision),
            QJsonDocument(app.pipeline().snapshot().diagnostics).toJson(QJsonDocument::Compact).constData());
        for(int id:{200,201,2,3,4,5,6,30,31,32,35,33,7}) {
            pipeline::DeliveredNumericFrame frame;const auto status=desktop_frame_fixture::query(app.pipeline(),endpoint(id),frame);
            const bool present=bool(frame.frame),available=present&&pipeline::frame_view(frame.frame).stamp.available;
            std::fprintf(stderr,"Node %d query=%u owner=%d available=%d finite=%d\n",id,unsigned(status),present,available,
                status==signal_contracts::Status::ok&&present&&available?finite_values(frame):false);
            pipeline::DeliveredNumericFrame tapped;std::fprintf(stderr,"Node %d current owning tap valid=%d\n",id,query(id,tapped));
        }
    }
    CHECK(initial_ready);
    CHECK(std::get<NumericView>(pipeline::frame_view(pcm.frame).payload).contract->clock.sample_rate==32768);
    CHECK(std::get<NumericView>(pipeline::frame_view(fft.frame).payload).actual[0]==2049);
    CHECK(std::get<NumericView>(pipeline::frame_view(phase.frame).payload).contract->unit==signal_contracts::NumericUnit::Radians);
    CHECK(std::get<NumericView>(pipeline::frame_view(power.frame).payload).contract->unit==signal_contracts::NumericUnit::SquaredAmplitude);
return 0;
}

static int view_parameter_port(const application::editor_graph::ConfiguredProcessingNode& configured,const application::editor_graph::ProcessingPort& port) {
    const bool piano=configured.kind=="PianoView";
    CHECK(port.id==(piano?application::editor_graph::note_first_input:application::editor_graph::frequency_step_input));
    const auto value=std::get<NumericContract>(port.contract.view());
    CHECK(value.dtype==(piano?DType::UInt32:DType::Float64));
    CHECK(value.shape.rank==Rank::Scalar);
    CHECK(value.unit==(piano?NumericUnit::Values:NumericUnit::Hertz));
    return 0;
}
static int view_frequency_ports(const application::editor_graph::ConfiguredProcessingNode& configured) {
    for(const auto& port:configured.inputs){
        if(port.id==0)continue;
        if(const auto result=view_parameter_port(configured,port))return result;
    }
    return 0;
}
static int view_configuration_case(NumericEditorGraphModel* model,int id) {

        CHECK(!application::editor_graph::has_configuration_binding(model->numeric_graph(),id,application::editor_graph::ConfigurationRole::SampleClock));
        CHECK(!application::editor_graph::has_configuration_binding(model->numeric_graph(),id,application::editor_graph::ConfigurationRole::FrequencyGrid));
        const auto* view=model->delegateModel<AudioNodeModel>(id);CHECK(view);
        const auto* configured=view->numeric_node();CHECK(configured);
        CHECK(std::any_of(configured->inputs.begin(),configured->inputs.end(),[](const auto& p){return p.id==0;}));
        if(const auto result=view_frequency_ports(*configured))return result;return 0;
}

static int view_configuration_inputs(NumericEditorGraphModel* model) {
    for(int id:{8,9,10,11,12,19,20}){
        if(const auto result=view_configuration_case(model,id))return result;
    }
return 0;
}

static int coefficient_wires(const application::editor_graph::NumericProcessingGraph& research_graph) {
    CHECK(std::any_of(research_graph.edges.begin(),research_graph.edges.end(),[](const auto& e){return e.from==1000 && e.to==3 && e.input_port==0;}));
    CHECK(std::any_of(research_graph.edges.begin(),research_graph.edges.end(),[](const auto& e){return e.from==2 && e.to==1001 && e.input_port==0;}));
    CHECK(std::any_of(research_graph.edges.begin(),research_graph.edges.end(),[](const auto& e){return e.from==3 && e.to==1001 && e.input_port==1;}));
    CHECK(std::any_of(research_graph.edges.begin(),research_graph.edges.end(),[](const auto& e){return e.from==1001 && e.to==4 && e.input_port==0;}));
return 0;
}
static int research_history_topology(const application::editor_graph::NumericProcessingGraph& research_graph) {
    const auto history=std::find_if(research_graph.nodes.begin(),research_graph.nodes.end(),[](const auto& n){return n.id==7;});
    CHECK(history!=research_graph.nodes.end() && history->kind=="Spectrogram");
    const auto contract=std::get<NumericContract>(history->outputs.front().contract.view());
    CHECK((contract.dtype==DType::UInt8 && contract.shape.extents[0].maximum==512 && contract.shape.extents[1]==ExtentBounds{64,64}));
    CHECK(std::any_of(research_graph.edges.begin(),research_graph.edges.end(),[](const auto& e){return e.from==31 && e.to==35;}));
    CHECK(std::any_of(research_graph.edges.begin(),research_graph.edges.end(),[](const auto& e){return e.from==32 && e.to==35;}));
    CHECK(std::none_of(research_graph.nodes.begin(),research_graph.nodes.end(),[](const auto& n){return n.id==17;}));
    return 0;
}
static int research_topology(NumericEditorGraphModel* model,const auto& initial_graph) {
    CHECK(model->numeric_graph().execution_interval==(application::editor_numeric::Ratio{1,60}));
    CHECK(model->numeric_graph().graph_id==initial_graph.graph_id);
    const auto research_graph=model->numeric_graph();
    const auto coefficient_generator=std::find_if(research_graph.nodes.begin(),research_graph.nodes.end(),[](const auto& n){return n.id==3;});
    CHECK(coefficient_generator!=research_graph.nodes.end() && coefficient_generator->kind=="WindowFunction");
    const auto n_input=std::get<NumericContract>(coefficient_generator->inputs[0].contract.view());
    CHECK(n_input.dtype==DType::UInt32 && n_input.shape.rank==Rank::Scalar);
    if(const auto result=coefficient_wires(research_graph))return result;
    return research_history_topology(research_graph);
}

static int fresh_rfft_parameter_edits(AudioNodeModel& node) {
    music_gui_diagnostics::Scope trace("fresh_rfft_parameter_edits");
    const auto before=node.save();
    CHECK(!node.parameter_model()->edit("fft_size",NumericLiteral{std::uint64_t{512}}));
    CHECK(node.save()==before);
    CHECK(node.parameter_model()->edit("radix",1));
    return 0;
}
static int fresh_catalog_kind(NumericEditorGraphModel* model,const char* kind) {
    music_gui_diagnostics::Scope trace("fresh_catalog_kind");
        NumericEditorGraphModel fresh(model->dataModelRegistry());
        application::editor_graph::NumericProcessingGraph draft;draft.graph_id="fresh-catalog-node";
        auto node=numeric_editor::default_node(kind);node.id=900;draft.nodes={node};CHECK(fresh.set_numeric_graph(draft));
        auto* delegate=fresh.delegateModel<AudioNodeModel>(900);CHECK(delegate);
        if(kind==std::string_view("RFFT"))return fresh_rfft_parameter_edits(*delegate);
        const bool projection=kind==std::string_view("SpectrumProjection");
        CHECK(delegate->parameter_model()->edit(projection?"representation":"bits",projection?2:1));
return 0;
}
static int fresh_catalog_edits(NumericEditorGraphModel* model) {
    music_gui_diagnostics::Scope trace("fresh_catalog_edits");
    for(const auto* kind:{"SpectrumProjection","RFFT","SpectralQuantize"}) {
        if(const auto result=fresh_catalog_kind(model,kind))return result;
    }
return 0;
}

static int catalog_contracts() {
    music_gui_diagnostics::Scope trace("catalog_contracts");
    for(const auto* kind:{"RFFT","SpectrumProjection","FrequencyNormalizer","BroadbandFeatures","NoteSalience","SpectralQuantize"}) {
        const auto node=numeric_editor::default_node(kind);application::editor_graph::ResolvedProcessingNode resolved;
        CHECK(application::editor_graph::resolve_processing_node(node,numeric_editor::limits(),resolved));
    }
return 0;
}

static int parse_options(int argc,char** argv,unsigned& native_rate,QString& export_path,QString& image_dir,bool& scanner_only) {
    for(int i=1;i<argc;++i) {
        if(QByteArray(argv[i])=="--native32000")native_rate=32000;
        else if(QByteArray(argv[i])=="--scanner-only")scanner_only=true;
        else if(QByteArray(argv[i])=="--export" && i+1<argc)export_path=QString::fromLocal8Bit(argv[++i]);
        else if(QByteArray(argv[i])=="--image-dir" && i+1<argc)image_dir=QString::fromLocal8Bit(argv[++i]);
        else {std::fprintf(stderr,"Unknown test option %s\n",argv[i]);return 1;}
    }
return 0;
}

struct MusicFrameCache {
    std::map<int,pipeline::DeliveredNumericFrame> latest;
    std::mutex mutex;
    void accept(pipeline::DeliveredNumericFrame frame) {
        if(!frame.context)return;
        std::lock_guard lock(mutex);
        latest[frame.context->endpoint.node]=std::move(frame);
    }
    bool query(CoreApplication& app,const auto& endpoint,int id,pipeline::DeliveredNumericFrame& frame) {
        music_gui_diagnostics::Scope trace("endpoint_query");music_gui_diagnostics::event("ENDPOINT_QUERY_BEGIN",id);
        if(id==7){const auto status=desktop_frame_fixture::query_until_ready(app.pipeline(),endpoint(id),frame);trace_music_frame(id,status,frame);return status==signal_contracts::Status::ok&&finite_values(frame);}
        {std::lock_guard lock(mutex);const auto found=latest.find(id);
            if(found==latest.end()){music_gui_diagnostics::endpoint(id,-1,false,0,0,-1);return false;}frame=found->second;}
        trace_music_frame(id,pipeline::core_status(frame.status),frame);
        return frame.status==pipeline::SessionStatus::ok&&frame.delivery.graph_revision==app.presenter().client().snapshot().graph_revision&&finite_values(frame);
    }
};

static int music_control_workflow(CoreApplication& app,MainWindow* window,NumericEditorGraphModel* model,QMenu* menu,const QTemporaryDir& directory,const QString& input_path,const QString& saved_path,const QByteArray& original,const QString& image_dir,const auto& query,const auto& edit) {
    music_gui_diagnostics::Scope trace("music_control_workflow");
    if(const auto result=resamplers_and_fft(app,model,query,edit))return result;
    if(const auto result=projection_and_cells(model,query,edit))return result;
    QByteArray profile_json;
    if(const auto result=profile_and_source_selection(app,model,directory,query,edit,profile_json))return result;
    if(const auto result=save_reload_workflow(app,window,model,input_path,saved_path,original,profile_json,query))return result;
    return benchmark_dialog_lifecycle(window,menu);
}

static bool mono_pcm_at_rate(const pipeline::DeliveredNumericFrame& frame,pipeline::DeliveryStamp delivery,unsigned rate) {
    const auto delivered=pipeline::frame_view(frame.frame);
    const auto* view=std::get_if<NumericView>(&delivered.payload);
    return frame.delivery==delivery && delivered.stamp.available && view && view->contract &&
        view->actual[0]>0 && view->contract->clock.sample_rate==rate && view->contract->channel_order.size()==1;
}

static void report_native_pcm(int node,const pipeline::DeliveredNumericFrame& frame) {
    const auto delivered=pipeline::frame_view(frame.frame);
    const auto* view=std::get_if<NumericView>(&delivered.payload);
    const auto* contract=view?view->contract:nullptr;
    std::fprintf(stderr,"Native PCM node %d: status=%u available=%d rate=%u channels=%zu samples=%zu revision=%llu epoch=%llu\n",
        node,unsigned(frame.status),int(bool(frame.frame)&&delivered.stamp.available),contract?unsigned(contract->clock.sample_rate):0,
        contract?contract->channel_order.size():0,view?view->actual[0]:0,
        static_cast<unsigned long long>(frame.delivery.graph_revision),static_cast<unsigned long long>(frame.delivery.epoch));
}

static int music_native_capture_workflow(CoreApplication& app,NumericEditorGraphModel* model,const auto& query) {
    music_gui_diagnostics::Scope trace("music_native_capture_workflow");
    if(const auto result=select_music_stream(app,model,query,1))return result;
    const auto snapshot=app.presenter().client().snapshot();
    const pipeline::DeliveryStamp delivery{snapshot.graph_revision,snapshot.epoch};
    pipeline::DeliveredNumericFrame capture,resampled;
    const auto ready=wait_until([&]{
        const auto capture_ready=query(200,capture);
        const auto resampled_ready=query(201,resampled);
        return app.presenter().accepted_delivery()==delivery && capture_ready && resampled_ready &&
            mono_pcm_at_rate(capture,delivery,32000) && mono_pcm_at_rate(resampled,delivery,32768);
    });
    if(!ready){
        const auto accepted=app.presenter().accepted_delivery().value_or(pipeline::DeliveryStamp{});
        std::fprintf(stderr,"Native PCM expected revision=%llu epoch=%llu, accepted revision=%llu epoch=%llu\n",
            static_cast<unsigned long long>(delivery.graph_revision),static_cast<unsigned long long>(delivery.epoch),
            static_cast<unsigned long long>(accepted.graph_revision),static_cast<unsigned long long>(accepted.epoch));
        report_native_pcm(200,capture);
        report_native_pcm(201,resampled);
        const auto sources=app.pipeline().snapshot().diagnostics.value("sources").toArray();
        std::fprintf(stderr,"Native PCM source diagnostics: %s\n",QJsonDocument(sources).toJson(QJsonDocument::Compact).constData());
    }
    CHECK(ready);
    if(const auto result=select_music_stream(app,model,query,0))return result;
    std::printf("Music Qt preset: mono 32000 Hz capture resampled to 32768 Hz, History available after both source switches PASS (offscreen only)\n");
    return 0;
}

static int music_processing_workflow(CoreApplication& app,MainWindow* window,NumericEditorGraphModel* model,QMenu* menu,const QTemporaryDir& directory,const QString& input_path,const QString& saved_path,const QByteArray& original,const QString& export_path,const QString& image_dir,QString& edit_rejection,unsigned native_rate) {
    music_gui_diagnostics::Scope trace("music_processing_workflow");
    const auto graph_id=model->numeric_graph().graph_id;
    auto endpoint=[&](int id,domain::PortId port=0){return pipeline::EndpointIdentity{graph_id,id,pipeline::PortDirection::Output,port};};
    const auto cache=std::make_shared<MusicFrameCache>();
    auto query=[&](int id,pipeline::DeliveredNumericFrame& frame){return cache->query(app,endpoint,id,frame);};
    std::vector<pipeline::EndpointIdentity> endpoints;
    for(int id:{200,201,2,3,4,5,6,30,31,32,35,33,7})endpoints.push_back(endpoint(id));
    music_gui_diagnostics::event("SUBSCRIBE_BEGIN");
    const auto tap=app.pipeline().subscribe_numeric_tap(endpoints,[cache](pipeline::DeliveredNumericFrame frame){
        cache->accept(std::move(frame));
    },{});music_gui_diagnostics::event("SUBSCRIBE_END",static_cast<long long>(tap));CHECK(tap);
    struct Guard{pipeline::NumericEngine& engine;std::uint64_t tap;~Guard(){music_gui_diagnostics::event("UNSUBSCRIBE_BEGIN");engine.unsubscribe_numeric_tap(tap);music_gui_diagnostics::event("UNSUBSCRIBE_END");}} guard{app.pipeline(),tap};
    if(native_rate==32000 && export_path.isEmpty() && image_dir.isEmpty())return music_native_capture_workflow(app,model,query);
    if(const auto result=initial_music_delivery(app,graph_id,endpoint,query))return result;
    if(const auto result=filled_histories(app,endpoint))return result;
    if(const auto result=render_histories(app,endpoint,image_dir))return result;
    if(const auto result=export_project(app,window,export_path))return result;
    // Each control commits through the public editor model and waits for Apply.
    auto edit=[&](int id,const char* field,const NodeParameterModel::Value& value) {return edit_music_parameter(app,model,window,edit_rejection,query,id,field,value);
    };
    if(const auto result=music_control_workflow(app,window,model,menu,directory,input_path,saved_path,original,image_dir,query,edit))return result;
    std::printf("Music Qt preset: native %u; menu/layout, full 512x64 UInt8 History 32768-byte payload, renderer rasters, six resamplers, 32000/32768 Fs, four windows, 512/4096 RFFT, radix2/4, UInt16, 8 broad/24 note cells, manual/canonical profile, synthetic source switching, 60/64 Hz, save/reload, benchmark lifecycle PASS (offscreen only)\n",native_rate);
    return 0;
}

static int open_research_preset(CoreApplication& app,MainWindow* window,NumericEditorGraphModel* model,QMenu* menu,const auto& initial_graph) {
    music_gui_diagnostics::Scope trace("open_research_preset");
    CHECK(!menu->findChild<QAction*>("example-music-research"));
    auto fixture=pipeline::editor_graph(numeric_music_graph());fixture.graph_id=initial_graph.graph_id;
    auto* editor=window->findChild<SchemeEditorWidget*>();CHECK(editor);QString error;
    const auto old_revision=app.presenter().client().snapshot().graph_revision;
    CHECK(editor->load_numeric_draft(fixture,&error));editor->initialize_default_layout();
    CHECK(app.presenter().apply_pipeline_graph({}));
    CHECK(wait_until([&]{return app.presenter().client().snapshot().graph_revision>old_revision&&!app.presenter().graph_request_pending()&&separated_layout(window,model);}));
    if(const auto result=research_topology(model,initial_graph))return result;
    if(const auto result=view_configuration_inputs(model))return result;
return 0;
}

static int initial_project(const QString& input_path,application::editor_graph::NumericProcessingGraph& initial_graph,QByteArray& original) {
    desktop::NumericDraftPresentation display;
    display.application_settings={{"ui",QJsonObject{{"autosave_enabled",false},{"show_data_flow",true}}}};
    initial_graph=pipeline::editor_graph(numeric_generator_graph());initial_graph.graph_id="music-test-custom-stable";
    desktop::NumericProjectDocument project;CHECK(desktop::create_numeric_project(initial_graph,display,project));
    CHECK(desktop::save_numeric_project(project,input_path));original=read(input_path);
return 0;
}

static int prepare_music_window(CoreApplication& app,NumericEditorGraphModel* model,unsigned native_rate,MainWindow*& window,QMenu*& menu) {
    music_gui_diagnostics::Scope trace("prepare_music_window");
    window=nullptr;
    const auto candidates=QApplication::topLevelWidgets();for(auto* candidate:candidates)if(auto* found=qobject_cast<MainWindow*>(candidate))window=found;
    CHECK(window);music_gui_diagnostics::event("WINDOW_SHOW_BEGIN");window->show();music_gui_diagnostics::event("WINDOW_SHOW_END");
    CHECK(wait_until([&]{
        const auto snapshot=app.presenter().client().snapshot();
        const pipeline::DeliveryStamp delivery{snapshot.graph_revision,snapshot.epoch};
        return snapshot.graph_revision>0 && !app.presenter().graph_request_pending() && app.presenter().accepted_delivery()==delivery;
    }));
    // The first accepted engine epoch rebinds the application's device lookup.
    model->set_capture_device_provider([native_rate](int,QString*) {
        return QJsonArray{QJsonObject{{"id","synthetic-capture"},{"name","Synthetic capture"},{"is_default",true},
            {"native_sample_rate",int(native_rate)},{"native_channels",1}}};
    });
    menu=window->findChild<QMenu*>("pipelinePresetsMenu");CHECK(menu);
return 0;
}

static int scanner_gui_workflow(CoreApplication& app,const QTemporaryDir& directory,unsigned native_rate) {
    auto* model=dynamic_cast<NumericEditorGraphModel*>(app._ctx.data_flow_graph.get());CHECK(model);
    MainWindow* window=nullptr;QMenu* menu=nullptr;
    if(const auto result=prepare_music_window(app,model,native_rate,window,menu))return result;
    const auto result=analysis_dialog_workflow(window,window->findChild<QMenu*>("analysisToolsMenu"),directory);
    if(!result)std::printf("Music scanner application menu workflow PASS (isolated offscreen)\n");
    return result;
}
static int music_window_workflow(CoreApplication& app,const QTemporaryDir& directory,const QString& input_path,const QString& saved_path,const QByteArray& original,const application::editor_graph::NumericProcessingGraph& initial_graph,unsigned native_rate,const QString& export_path,const QString& image_dir) {
    music_gui_diagnostics::Scope trace("music_window_workflow");
    if(const auto result=catalog_contracts())return result;
    app._ctx.file_configs.ui.autosave_enabled=false;
    auto* model=dynamic_cast<NumericEditorGraphModel*>(app._ctx.data_flow_graph.get());CHECK(model);
    QString edit_rejection;QObject witness;QObject::connect(model,&NumericEditorGraphModel::edit_rejected,&witness,[&](const QString& error){edit_rejection=error;});
    if(const auto result=fresh_catalog_edits(model))return result;
    MainWindow* window=nullptr;QMenu* menu=nullptr;
    if(const auto result=prepare_music_window(app,model,native_rate,window,menu))return result;
    if(const auto result=open_research_preset(app,window,model,menu,initial_graph))return result;
    return music_processing_workflow(app,window,model,menu,directory,input_path,saved_path,original,export_path,image_dir,edit_rejection,native_rate);
}
int main(int argc,char** argv) {
    music_gui_diagnostics::Scope trace("main");
    CHECK(test_fixture::isolated_gui_platform());
    QCoreApplication::setAttribute(Qt::AA_UseSoftwareOpenGL);
    QString export_path,image_dir;unsigned native_rate=48000;bool scanner_only=false;
    if(const auto result=parse_options(argc,argv,native_rate,export_path,image_dir,scanner_only))return result;
    QTemporaryDir directory;CHECK(directory.isValid());
    // Preserve existing evidence exports; each repeated test still exercises Save As.
    if(!export_path.isEmpty() && QFile::exists(export_path))export_path=directory.filePath("fresh-export.json");
    const auto input_path=directory.filePath("original.json"),saved_path=directory.filePath("saved.json");
    application::editor_graph::NumericProcessingGraph initial_graph;QByteArray original;
    if(const auto result=initial_project(input_path,initial_graph,original))return result;
    auto encoded=input_path.toLocal8Bit();char executable[]="music_gui_tests",option[]="--config";
    char* args[]{executable,option,encoded.data(),nullptr};int count=3;
    music_gui_diagnostics::event("CORE_APPLICATION_CONSTRUCT_BEGIN",native_rate);
    CoreApplication app(count,args,[](pipeline::AudioSourceKind kind)->std::unique_ptr<pipeline::IAudioSource>{return std::make_unique<MusicCapture>(kind);});
    music_gui_diagnostics::event("CORE_APPLICATION_CONSTRUCT_END");trace_music_application();
    if(scanner_only)return scanner_gui_workflow(app,directory,native_rate);
    if(const auto result=music_window_workflow(app,directory,input_path,saved_path,original,initial_graph,native_rate,export_path,image_dir))return result;
    music_gui_diagnostics::event("CORE_APPLICATION_DESTRUCT_NEXT");return 0;
}
