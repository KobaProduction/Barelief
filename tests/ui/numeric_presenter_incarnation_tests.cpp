#include <application/editor_session.h>
#include "../support/numeric_delivery_access.h"
#include <pipeline/graph_editor_access.h>
#include <QApplication>
#include <QLabel>
#include <QTimer>
#include <QJsonDocument>
#include <core_app/gui_presenter.h>
#include <core_app/numeric_default_graph.h>
#include <core_app/numeric_view_adapter.h>
#include "numeric_render_fixture.h"
#include "editor_ui_test_fixture.h"
#include <core_app/scheme_editor/audio_node_model.h>
#include <core_app/scheme_editor/numeric_editor_model.h>
#include <core_app/scheme_editor/node_parameter_model.h>
#include <desktop/editor_project_access.h>
#include <algorithm>
#include <cstdio>
#include <stdexcept>
using namespace pipeline;
using namespace signal_contracts;
struct FakePort final:EnginePort {
 EngineSnapshot state;std::function<void(EngineSnapshot)> snapshots;std::function<void(DeliveredNumericFrame)> frames;std::function<void(DeliveredNumericHistoryRow)> histories;
 std::vector<EngineCommand> commands;
 std::function<void(EngineReply)> replies;
 quint64 submit(EngineCommand command)override{commands.push_back(std::move(command));return commands.size();}
 void set_snapshot_handler(std::function<void(EngineSnapshot)> f)override{snapshots=std::move(f);}
 void set_reply_handler(std::function<void(EngineReply)> f)override{replies=std::move(f);}
 EngineSnapshot snapshot()const override{return state;}
 bool configure_network(QJsonObject,QString*)override{return true;}
 QString network_warning()const override{return {};}
 void connect_remote()override{}void disconnect_remote()override{}
 PortDeliveryMode port_delivery_mode()const noexcept override{return PortDeliveryMode::CanonicalNumericPortsV2;}
 bool subscribe_numeric_frames(std::vector<EndpointIdentity>,QString*)override{return true;}
 void set_numeric_frame_handler(std::function<void(DeliveredNumericFrame)> f)override{frames=std::move(f);}
 void set_numeric_history_handler(std::function<void(DeliveredNumericHistoryRow)> f)override{histories=std::move(f);}
 void publish(EngineSnapshot value){state=value;QTimer::singleShot(0,QCoreApplication::instance(),[this,value]{if(snapshots)snapshots(value);});QCoreApplication::processEvents();}
 void publish(DeliveredNumericFrame value){QTimer::singleShot(0,QCoreApplication::instance(),[this,value]{if(frames)frames(value);});QCoreApplication::processEvents();}
 void publish(DeliveredNumericHistoryRow value){QTimer::singleShot(0,QCoreApplication::instance(),[this,value]{if(histories)histories(value);});QCoreApplication::processEvents();}
 void acknowledge(quint64 id){
    state.processing=commands.at(id-1).processing.definition;
    ++state.graph_revision;
    snapshots(state);
    replies({id,true,{},state});
 }
};
struct Provider final:EngineProvider{FakePort* port=nullptr;std::unique_ptr<EnginePort> create(const QString&,quint16)override{auto result=std::make_unique<FakePort>();port=result.get();return result;}};

static void require(bool passed,const char* message) {
    if(!passed)throw std::runtime_error(message);
}

static domain::NumericProcessingGraph temporal_editor_fragment() {
    auto graph=numeric_temporal_fft_graph();
    const auto retained=[](domain::NodeId id){return id==17 || id==19 || id==22;};
    std::erase_if(graph.nodes,[&](const auto& node){return !retained(node.id);});
    std::erase_if(graph.edges,[&](const auto& edge){return !retained(edge.from) || !retained(edge.to);});
    graph.configuration_bindings.clear();
    return graph;
}

static std::shared_ptr<NumericEditorGraphModel> editor_model(GuiState& state) {
    state.delegate_model_registry=std::make_shared<QtNodes::NodeDelegateModelRegistry>();
    for(const auto* kind:{"MatrixFFT","MatrixRow","MatrixWindowFunction"})
        state.delegate_model_registry->registerModel([kind]{return std::make_unique<AudioNodeModel>(kind);});
    auto model=std::make_shared<NumericEditorGraphModel>(state.delegate_model_registry);
    model->set_admission_limits(numeric_editor::limits());
    state.data_flow_graph=model;
    require(model->set_numeric_graph(pipeline::editor_graph(temporal_editor_fragment())),"Temporal editor fragment rejected");
    state.file_configs.scene_graph=model->save();
    return model;
}

static void verify_invalid_row_draft(GuiPresenter& presenter,FakePort& port,SchemeEditorWidget& editor,
                                     NumericEditorGraphModel& model,AudioNodeModel& row) {
    application::editor_graph::NumericProcessingGraph executable;
    require(editor.numeric_draft(executable),"Initial row draft cannot execute");
    const auto active=port.state.processing;
    const auto revision=port.state.graph_revision;
    const auto commands=port.commands.size();
    require(row.parameter_model()->edit("row",NumericLiteral{std::uint64_t{50}}),"Invalid row cannot be kept in draft");
    auto* warning=editor.findChild<QLabel*>("pipelineValidation");
    require(warning && !warning->toolTip().isEmpty(),"Invalid row has no editor validation message");
    require(!model.node_error(*row.numeric_node()).isEmpty(),"Invalid row has no node diagnostic");
    QByteArray before,after;
    require(bool(desktop::encode_numeric_graph(executable,before)),"Encode valid draft");
    QString error;
    require(!editor.numeric_draft(executable,&error) && !error.isEmpty(),"Invalid row draft can execute");
    require(desktop::encode_numeric_graph(executable,after) && before==after,"Invalid export overwrote the last valid candidate");
    require(editor_ui_test_fixture::wait_until([&]{return port.commands.size()==commands+1;}),"Invalid draft did not reach the selected engine");
    port.replies({commands+1,false,QStringLiteral("Row out of range"),port.state,EngineDiagnostic{GraphError::InvalidParameters,19}});
    require(port.state.processing==active && port.state.graph_revision==revision && !presenter.graph_request_pending(),
        "Rejected draft altered the working graph");
    require(row.parameter_model()->edit("row",NumericLiteral{std::uint64_t{24}}),"Valid row correction rejected");
    require(editor_ui_test_fixture::wait_until([&]{return port.commands.size()>commands+1;}),"Corrected row was not submitted");
    require(port.commands.size()==commands+2 && port.commands.back().expected_revision==revision,
        "Corrected row was submitted more than once or against a stale revision");
    port.acknowledge(commands+2);
    require(warning->toolTip().isEmpty() && !presenter.graph_request_pending(),"Corrected row left an active warning or request");
}

static bool final_window(const SessionGraph& snapshot) {
    const auto* graph=CoreGraphAccess::definition(snapshot);
    if(!graph)return false;
    const auto node=std::ranges::find(graph->nodes,22,&domain::ConfiguredProcessingNode::id);
    if(node==graph->nodes.end())return false;
    const auto& fields=std::get<domain::TransformProcessingParameters>(node->parameters).values;
    const auto function=std::ranges::find_if(fields,[](const auto& field){return field.key=="function";});
    return function!=fields.end() && std::get_if<std::string>(&function->value) &&
        std::get<std::string>(function->value)=="rectangular";
}

static void verify_pending_window_edits(GuiPresenter& presenter,FakePort& port,AudioNodeModel& window) {
    const auto commands=port.commands.size();
    require(presenter.apply_pipeline_graph({}) && presenter.graph_request_pending(),"First window Apply is missing");
    using enum WindowFunction;
    for(const auto function:{Hamming,Blackman,Rectangular}) {
        require(window.parameter_model()->edit("function",int(function)),"Discrete window edit rejected");
        QCoreApplication::processEvents();
        require(port.commands.size()==commands+1,"Pending Apply dispatched an intermediate window edit");
    }
    port.acknowledge(commands+1);
    require(editor_ui_test_fixture::wait_until([&]{return port.commands.size()==commands+2;}),"Latest window edit was lost");
    require(port.commands.back().expected_revision==port.state.graph_revision && final_window(port.commands.back().processing.definition),
        "Latest window was replaced by an intermediate choice or carried a stale revision");
    port.acknowledge(commands+2);
    QCoreApplication::processEvents();
    require(!presenter.graph_request_pending() && final_window(port.state.processing) && port.commands.size()==commands+2,
        "Latest window did not become active exactly once");
}

static void editor_apply_scenarios() {
    GuiState state;
    auto model=editor_model(state);
    auto provider=std::make_shared<Provider>();
    GuiPresenter presenter(state,provider);
    SchemeEditorWidget editor(presenter);
    auto& port=*provider->port;
    port.state.epoch=1;
    require(presenter.apply_pipeline_graph({}) && port.commands.size()==1,"Initial editor Apply is missing");
    port.acknowledge(1);
    auto* row=model->delegateModel<AudioNodeModel>(19);
    auto* window=model->delegateModel<AudioNodeModel>(22);
    require(row && window,"Temporal row or window editor model missing");
    verify_invalid_row_draft(presenter,port,editor,*model,*row);
    require(window->parameter_model()->setBypassed(false),"Window editor cannot turn off bypass");
    require(editor_ui_test_fixture::wait_until([&]{return port.commands.size()==4;}),"Window enable was not submitted");
    port.acknowledge(4);
    verify_pending_window_edits(presenter,port,*window);
}
static void frame_incarnation(GuiPresenter& presenter,auto& provider,auto& snapshot,int& clears,auto& label,const auto& frame,const auto& check) {
 snapshot.graph_revision=1;snapshot.epoch=90;provider->port->publish(snapshot);provider->port->publish(frame(90,90));check(label.text().contains("90"),"initial selected incarnation renders");
 const auto oldClears=clears;snapshot.epoch=10;provider->port->publish(snapshot);provider->port->publish(frame(10,10));
 check(clears>oldClears,"same selected graph lower service incarnation resets presentation");check(label.text().contains("10") && !label.text().contains("90"),"restarted service lower epoch frame renders current value");
 snapshot.epoch=100;provider->port->publish(snapshot);provider->port->publish(frame(100,100));
 const auto beforeRetire=clears;provider->port->publish(EngineSnapshot{});
 check(clears>beforeRetire && !presenter.applied_numeric_graph(),"observed empty retirement resets owners and applied graph");
 snapshot.epoch=5;provider->port->publish(snapshot);provider->port->publish(frame(5,5));check(label.text().contains("5") && !label.text().contains("100"),"observed retirement then lower incarnation renders");
 snapshot.epoch=100;provider->port->publish(snapshot);provider->port->publish(frame(100,100));
 const auto beforeCoalesced=clears;provider->port->state={};snapshot.epoch=1;provider->port->state=snapshot;
 provider->port->publish(frame(1,1));check(clears>beforeCoalesced && label.text().contains("1") && !label.text().contains("100"),"coalesced retirement first frame before snapshot notification resets fences");
}
static void history_incarnation(auto& app,auto& provider,auto& presenter,auto& snapshot,auto& context,int& clears,auto& label,const auto& frame,const auto& check) {
 snapshot.epoch=100;provider->port->publish(snapshot);const auto beforeHistory=clears;int histories=0;bool historyAfterClear=false;
 const auto connection=QObject::connect(&presenter,&GuiPresenter::numeric_history_ready,&app,[&](const auto&){++histories;historyAfterClear=clears>beforeHistory;});
 provider->port->state={};snapshot.epoch=2;provider->port->state=snapshot;DeliveredNumericHistoryRow row;row.compact.context=context;row.compact.delivery={1,2};provider->port->publish(row);
 check(histories==1 && historyAfterClear,"coalesced retirement first History callback synchronizes incarnation before delivery");
 provider->port->publish(frame(2,20));const auto beforeCompatible=clears;snapshot.graph_revision=2;provider->port->publish(snapshot);provider->port->publish(frame(2,30,2,2));
 check(clears==beforeCompatible && label.text().contains("30"),"same incarnation compatible revision does not clear presentation and accepts current frame");
 QObject::disconnect(connection);
}
int main(int argc,char**argv){
 QApplication app(argc,argv);int failures=0;auto check=[&](bool b,const char* s){std::printf("%s %s\n",b?"PASS":"FAIL",s);failures+=!b;};
 GuiState state;auto provider=std::make_shared<Provider>();GuiPresenter presenter(state,provider);
 application::editor_graph::NumericProcessingGraph graph;graph.graph_id="main";auto node=numeric_editor::default_node("ScalarView");node.id=12;
 check(numeric_editor::set_dtype(node,application::editor_graph::PortDirection::Input,0,application::editor_numeric::DType::UInt64),"contract fixture");graph.nodes.push_back(node);
 auto context=std::make_shared<NumericDeliveryContext>();context->endpoint={"main",12,pipeline::PortDirection::Input,0};context->contract=node.inputs[0].contract.session_contract();
 presentation::NumericViewAdapter adapter({8,{8,8,4096,{true,64}},{true,128}});adapter.bind(context->endpoint);QLabel label;render_fixture::Target target{nullptr,nullptr,&label,true};
 int clears=0;QObject::connect(&presenter,&GuiPresenter::views_cleared,&app,[&]{++clears;adapter.clear();});
 QObject::connect(&presenter,&GuiPresenter::numeric_frame_ready,&app,[&](const auto& frame){adapter.accept(frame);adapter.render(context->endpoint,0,target);});
 std::array<std::byte,8192> payload{},metadata{};std::array<BufferSlot,16> ps{},ms{};BufferPool p(payload,ps,512),m(metadata,ms,512);std::array<PlaneLayout,1> planes{{{0,{8,8}}}};
 auto frame=[&](std::uint64_t epoch,std::uint64_t value,std::uint64_t revision=1,std::uint64_t sequence=1){auto contract=std::get<NumericContract>(pipeline::contract_view(context->contract));NumericView v{&contract,std::as_bytes(std::span(&value,1)),planes,{1,1}};FrameStamp stamp;stamp.epoch=epoch;stamp.graph_revision=revision;stamp.producer_epoch=1;stamp.sequence=sequence;DeliveredNumericFrame out;check(retain_numeric_delivery(context,{revision,epoch},{stamp,v},signal_contracts::Status::ok,{2,4096,32768,8192,128,4096},p,m,out)==signal_contracts::Status::ok,"own frame fixture");return out;};
 EngineSnapshot snapshot;snapshot.processing=make_graph_submission(std::move(graph)).definition;
 frame_incarnation(presenter,provider,snapshot,clears,label,frame,check);
 history_incarnation(app,provider,presenter,snapshot,context,clears,label,frame,check);
 try {editor_apply_scenarios();}
 catch(const std::exception& error){check(false,error.what());}
 std::printf("failures=%d\n",failures);return failures?1:0;
}
