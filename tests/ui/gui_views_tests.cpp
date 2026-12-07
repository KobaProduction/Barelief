#include <pipeline/graph_editor_access.h>
#include "numeric_gui_fixture.h"
#include <core/performance.h>
#include <core_app/numeric_view_adapter.h>
#include <core_app/graph_panel.h>
#include <barelief/charts/line.h>
#include <barelief/numeric_metrics_view.h>
#include <signal_contracts/data_contract.h>
#include <QDebug>
#include <QJsonArray>
#include <QPointer>
#include <QTimer>
#include <cstdio>
#include <source_location>
static QJsonObject current_node_positions(gui_fixture::App& app) {
    auto& model=*app.application->_ctx.data_flow_graph;
    QJsonObject positions;
    for(const auto ids=model.allNodeIds();const auto id:ids){
        const auto point=model.nodeData(id,QtNodes::NodeRole::Position).toPointF();
        positions[QString::number(id)]=QJsonObject{{"x",point.x()},{"y",point.y()}};
    }
    return positions;
}
static void load_view_draft(gui_fixture::App& app,const domain::NumericProcessingGraph& graph,const char* message) {
    const auto positions=current_node_positions(app);
    gui_fixture::check(app.editor->load_numeric_draft(pipeline::editor_graph(graph)),message);
    app.editor->restore_node_positions(positions);
}
static void diagnose_chart(WorkspaceDock* dock, GraphPanel* panel, const std::source_location& where) {
    qWarning().noquote()<<"Chart renderer diagnostic"<<where.file_name()<<where.line()<<where.function_name();
    qWarning()<<"dock"<<dock->objectName()<<"kind"<<dock->property("graphKind")
        <<"endpoint"<<dock->property("numericEndpoint")<<"exposed"<<dock->property("renderExposed")
        <<"closed"<<dock->isClosed()<<"visible"<<dock->isVisible()<<"floating"<<dock->isFloating()
        <<"widgetClass"<<(dock->widget()?dock->widget()->metaObject()->className():"none")<<"panel"<<bool(panel);
    if(panel)qWarning()<<"panelMode"<<panel->display_mode()<<"allowedModes"<<panel->modes()
        <<"preferences"<<panel->preferences()<<"panelVisible"<<panel->isVisible();
}
static AbstractChartView* chart(WorkspaceDock* dock,
                              const std::source_location& where=std::source_location::current()) {
    using namespace gui_fixture;
    auto* panel=qobject_cast<GraphPanel*>(dock->widget());
    auto* result=panel?panel->active_chart():nullptr;
    if(!result)diagnose_chart(dock,panel,where);
    gui_fixture::check(result,"explicit active chart renderer");return result;
}
static auto explicit_frequency_step(const std::shared_ptr<pipeline::NumericDeliveryContext>& context,
    pipeline::DeliveryStamp delivery,double value) {
    using namespace signal_contracts;
    const auto contract=std::get<NumericContract>(pipeline::contract_view(context->contract));
    const std::array<PlaneLayout,1> planes{{{0,{8,8}}}};
    const NumericView view{&contract,std::as_bytes(std::span(&value,1)),planes,{1,1}};
    return gui_fixture::retain_fixture_vector(context,delivery,{gui_fixture::fixture_stamp(1),view},false);
}
static double view_frequency_step(WorkspaceDock* dock) {
    auto* panel=qobject_cast<GraphPanel*>(dock->widget());
    gui_fixture::check(panel,"frequency grid panel missing");
    return panel->all_render_targets().frequency_grid.step;
}
static WorkspaceDock* duplicate_frequency_view(gui_fixture::App& app,WorkspaceDock* original) {
    using namespace gui_fixture;
    auto& presenter=app.presenter();
    const auto state=presenter.client().snapshot();
    check(wait([&]{return presenter.accepted_delivery()==pipeline::DeliveryStamp{state.graph_revision,state.epoch};}),
        "frequency grid test requires announced revision");
    constexpr double step=42.25;
    const auto axis=context(app.graph,10,domain::PortDirection::Input,domain::frequency_step_input);
    emit presenter.numeric_frame_ready(explicit_frequency_step(axis,*presenter.accepted_delivery(),step));
    check(view_frequency_step(original)==step,"wired frequency step was not received");
    auto* duplicate=app.open(10,0);
    check(duplicate!=original && duplicate->isFloating(),"frequency grid requires an additional floating graph");
    check(view_frequency_step(original)==step && view_frequency_step(duplicate)==step,
        "opening a second frequency view reset the actual axis input without new ingress");
    app.apply();
    check(wait([&]{return view_frequency_step(original)!=step && view_frequency_step(duplicate)!=step;}),
        "a new graph revision retained old explicit axis state");
    return duplicate;
}
static void select_live_editor_preview(gui_fixture::App& app) {
    auto* scene=app.editor->findChild<QtNodes::DataFlowGraphicsScene*>();
    gui_fixture::check(scene && scene->nodeGraphicsObject(9),"live editor preview node");
    gui_fixture::check(app.editor->isVisible(),"editor preview demand requires visible editor");
    emit scene->nodeSelected(QtNodes::NodeId(9));
}
static void live_demand_lifecycle(gui_fixture::App& app) {
    using namespace gui_fixture;
        auto* rawDock=app.open(9,1);
        std::uint64_t liveFrames=0,totalFrames=0;QString liveError;QObject witness;
        const auto liveConnection=QObject::connect(&app.presenter(),&GuiPresenter::numeric_frame_ready,&witness,[&](const auto& frame){++totalFrames;if(frame.context && frame.context->endpoint.node==9 && frame.frame && frame.status==signal_contracts::Status::ok)++liveFrames;});
        const auto rejectedConnection=QObject::connect(&app.presenter(),&GuiPresenter::command_rejected,&witness,[&](quint64,const QString& error){liveError=error;});
        app.live_delivery->store(true,std::memory_order_release);const bool started=wait([&]{return liveFrames>=3;});
        if(!started)qWarning()<<"Run diagnostic"<<"live"<<liveFrames<<"total"<<totalFrames<<"error"<<liveError<<"state"<<int(app.presenter().client().snapshot().statuses.value("analyzer").state)<<"raw binding"<<rawDock->property("numericEndpoint");
        check(started,"silent actual Run delivery");
        select_live_editor_preview(app);
        const auto workspaceDocks=app.window->workspaceDocks();for(auto* dock:workspaceDocks)if(dock!=app.dock("dataFlowDock"))dock->toggleView(false);
        check(app.editor->isVisible(),"graph closure hid the editor preview demand");
        const auto hiddenFrames=liveFrames;check(wait([&]{return liveFrames>=hiddenFrames+3;}),"zero graph views stopped working processing/delivery");
        // Editor demand is independent. With both it and all graphs hidden,
        // presentation deliveries stop while the executor keeps its state.
        app.dock("dataFlowDock")->hide();
        wait([]{return false;},200);
        const auto noDemandFrames=totalFrames;
        wait([]{return false;},200);
        check(totalFrames==noDemandFrames,"hidden graphs retained transport preview demand");
        app.live_delivery->store(false,std::memory_order_release);
        auto* returning=rawDock;returning->toggleView(true);returning->raise();
        check(wait([&]{return chart(returning)->value_count()>0;}),"returning graph missed cold snapshot without new capture ingress");
        QObject::disconnect(liveConnection);QObject::disconnect(rejectedConnection);
}

static pipeline::DeliveryStamp cached_delivery(gui_fixture::App& app) {
    // The worker cache is already NEW when App::apply returns; the presenter
    // can still announce the previous delivery until its queued callback runs.
    const auto snapshot=app.presenter().client().snapshot();
    return {snapshot.graph_revision,snapshot.epoch};
}
struct ViewRevisionState {
    pipeline::DeliveryStamp cached{};
    std::optional<pipeline::DeliveryStamp> accepted;
    bool pending=false,applied=false;
};
static bool current_view_revision(gui_fixture::App& app,pipeline::DeliveryStamp expected,
                                  ViewRevisionState* observed=nullptr) {
    const auto& presenter=app.presenter();
    const ViewRevisionState state{cached_delivery(app),presenter.accepted_delivery(),
        presenter.graph_request_pending(),presenter.applied_numeric_graph().has_value()};
    if(observed)*observed=state;
    return !state.pending && state.accepted==expected && state.applied && state.cached==expected;
}
static bool actual_view_binding(const WorkspaceDock* dock,const QString& kind,const QString& mode) {
    const auto* panel=qobject_cast<const GraphPanel*>(dock->widget());
    const auto endpoint=dock->property("numericEndpoint").toMap();
    bool portValid=false;
    const auto port=endpoint.value("port").toUInt(&portValid);
    return dock->property("graphKind").toString()==kind && endpoint.value("node").toInt()==10 &&
        endpoint.value("direction")=="input" && endpoint.contains("port") && portValid && port==0 &&
        panel && panel->modes().contains(mode);
}
static bool applied_view_contract(gui_fixture::App& app,const QString& kind,
                                  const signal_contracts::DataContract& expected) {
    const auto current=pipeline::core_editor_graph(*app.presenter().applied_numeric_graph());
    const auto node=std::find_if(current.nodes.begin(),current.nodes.end(),[](const auto& value){return value.id==10;});
    if(node==current.nodes.end() || QString::fromStdString(node->kind)!=kind)return false;
    const auto port=std::find_if(node->inputs.begin(),node->inputs.end(),[](const auto& value){return value.id==0;});
    return port!=node->inputs.end() && signal_contracts::same_contract(port->contract.view(),expected);
}
struct VectorBindingState {
    ViewRevisionState revision;
    bool revision_matches=false,contract_matches=false,internal_matches=false,external_matches=false;
};
static bool observe_vector_binding(gui_fixture::App& app,WorkspaceDock* internal,WorkspaceDock* external,
                                   pipeline::DeliveryStamp expected,const QString& kind,
                                   const signal_contracts::DataContract& contract,VectorBindingState& state) {
    state.revision_matches=current_view_revision(app,expected,&state.revision);
    state.contract_matches=state.revision.applied && applied_view_contract(app,kind,contract);
    state.internal_matches=actual_view_binding(internal,kind,"line");
    state.external_matches=actual_view_binding(external,kind,"line");
    return state.revision_matches && state.contract_matches && state.internal_matches && state.external_matches;
}
static QJsonObject view_input_evidence(const domain::NumericProcessingGraph& graph) {
    QByteArray bytes;
    if(!desktop::encode_numeric_graph(graph,bytes))return {{"encodingFailed",true}};
    const auto document=QJsonDocument::fromJson(bytes).object();
    for(const auto entries=document.value("nodes").toArray();const auto& entry:entries){
        const auto node=entry.toObject();
        if(node.value("id").toInt()==10)return {{"kind",node.value("kind")},{"inputs",node.value("inputs")}};
    }
    return {{"nodeMissing",true}};
}
static void diagnose_vector_binding(gui_fixture::App& app,WorkspaceDock* internal,WorkspaceDock* external,
                                    const domain::NumericProcessingGraph& requested,pipeline::DeliveryStamp expected,
                                    const VectorBindingState& state) {
    qWarning()<<"vector binding"<<"expectedRevision"<<expected.graph_revision<<"expectedEpoch"<<expected.epoch
        <<"cachedRevision"<<state.revision.cached.graph_revision<<"cachedEpoch"<<state.revision.cached.epoch
        <<"acceptedKnown"<<state.revision.accepted.has_value()<<"pending"<<state.revision.pending
        <<"hasApplied"<<state.revision.applied<<"revisionMatches"<<state.revision_matches
        <<"contractMatches"<<state.contract_matches<<"internalBindingMatches"<<state.internal_matches
        <<"externalBindingMatches"<<state.external_matches<<"declaredMode"<<"line";
    if(state.revision.accepted)qWarning()<<"acceptedRevision"<<state.revision.accepted->graph_revision
        <<"acceptedEpoch"<<state.revision.accepted->epoch;
    // These owning metadata copies are post-predicate observations, not an
    // atomic snapshot with the last predicate's captured worker-cache stamps.
    qWarning()<<"postPredicateRequestedViewInput"<<view_input_evidence(requested);
    if(state.revision.applied)qWarning()<<"postPredicateAppliedViewInput"
        <<view_input_evidence(pipeline::core_editor_graph(*app.presenter().applied_numeric_graph()));
    for(auto* dock:{internal,external}){
        const auto* panel=qobject_cast<const GraphPanel*>(dock->widget());
        qWarning()<<"dock"<<dock->objectName()<<"kind"<<dock->property("graphKind")
            <<"endpoint"<<dock->property("numericEndpoint")<<"panel"<<bool(panel);
        if(panel)qWarning()<<"actualMode"<<panel->display_mode()<<"allowedModes"<<panel->modes();
    }
}
static bool await_vector_bindings(gui_fixture::App& app,WorkspaceDock* internal,WorkspaceDock* external,
                                  const domain::NumericProcessingGraph& requested,pipeline::DeliveryStamp expected) {
    const auto node=std::find_if(requested.nodes.begin(),requested.nodes.end(),[](const auto& value){return value.id==10;});
    gui_fixture::check(node!=requested.nodes.end(),"restored vector request has no node10");
    const auto port=std::find_if(node->inputs.begin(),node->inputs.end(),[](const auto& value){return value.id==0;});
    gui_fixture::check(port!=node->inputs.end(),"restored vector request has no input0");
    // The caller-owned requested graph stays immutable/alive throughout this
    // synchronous wait. Only primitive readiness state survives each predicate.
    const auto contract=port->contract.view();
    const auto* numeric=std::get_if<signal_contracts::NumericContract>(&contract);
    gui_fixture::check(numeric && numeric->dtype==signal_contracts::DType::Float32 &&
        numeric->shape.rank==signal_contracts::Rank::Vector,"restoration requests the actual Float32 vector contract");
    const auto kind=QString::fromStdString(node->kind);
    VectorBindingState observed;
    const bool ready=gui_fixture::wait([&]{return observe_vector_binding(app,internal,external,expected,kind,contract,observed);});
    if(!ready)diagnose_vector_binding(app,internal,external,requested,expected,observed);
    return ready;
}
static bool await_deleted_bindings(gui_fixture::App& app,WorkspaceDock* internal,WorkspaceDock* external,
                                   pipeline::DeliveryStamp expected) {
    return gui_fixture::wait([&]{
        if(!current_view_revision(app,expected))return false;
        const auto& current=*app.presenter().applied_numeric_graph();
        return std::none_of(current.nodes.begin(),current.nodes.end(),[](const auto& node){return node.id==10;}) &&
            internal->property("numericEndpoint").toMap().isEmpty() && external->property("numericEndpoint").toMap().isEmpty();
    });
}

static void restore_and_delete_endpoint(gui_fixture::App& app, WorkspaceDock* internal, WorkspaceDock* external) {
    using namespace gui_fixture;
        internal->toggleView(false);auto changed=app.graph;
        load_view_draft(app,changed,"restore chart contract draft");app.apply();
        const auto restoredDelivery=cached_delivery(app);
        check(await_vector_bindings(app,internal,external,changed,restoredDelivery),
            "both actual vector bindings acknowledge this restored graph delivery before declared line selection");
        auto* internalPanel=qobject_cast<GraphPanel*>(internal->widget());auto* externalPanel=qobject_cast<GraphPanel*>(external->widget());
        check(internalPanel && externalPanel,"universal panel after vector contract restoration");
        // AudioLineView declares only line; an unsupported bars request would
        // silently fall back and would not test the requested renderer mode.
        internalPanel->set_display_mode("line");externalPanel->set_display_mode("line");
        check(internalPanel->display_mode()=="line" && externalPanel->display_mode()=="line" &&
            internalPanel->active_chart() && externalPanel->active_chart(),"restored AudioLineView selects its declared active line renderer");
        const auto timers=[&](WorkspaceDock* dock){return dock->widget()->findChildren<QTimer*>(QString{},Qt::FindDirectChildrenOnly);};
        check(!chart(internal)->updatesEnabled() && chart(external)->updatesEnabled(),"chart replacement exposure state");
        check(timers(internal).size()==1 && !timers(internal).constFirst()->isActive() && timers(external).size()==1 && timers(external).constFirst()->isActive(),"GraphPanel replacement information timer exposure");
        internal->toggleView(true);internal->raise();
        check(wait([&]{return chart(internal)->updatesEnabled() && timers(internal).constFirst()->isActive();}),"reopened chart timer did not resume");
        changed.nodes.erase(std::remove_if(changed.nodes.begin(),changed.nodes.end(),[](const auto& n){return n.id==10;}),changed.nodes.end());
        changed.edges.erase(std::remove_if(changed.edges.begin(),changed.edges.end(),[](const auto& e){return e.to==10 || e.from==10;}),changed.edges.end());
        changed.configuration_bindings.erase(std::remove_if(changed.configuration_bindings.begin(),changed.configuration_bindings.end(),[](const auto& binding){return binding.to==10 || binding.from==10;}),changed.configuration_bindings.end());
        load_view_draft(app,changed,"delete draft");app.apply();
        const auto deletedDelivery=cached_delivery(app);
        check(await_deleted_bindings(app,internal,external,deletedDelivery),
            "this applied graph deletion removes the actual node and both GUI endpoint bindings");
        check(internal->property("numericEndpoint").toMap().isEmpty() && external->property("numericEndpoint").toMap().isEmpty(),"deleted endpoint remains bound");
        check(chart(external)->value_count()==0,"secondary deleted view retained stale values");
}
static bool await_matrix_bindings(gui_fixture::App& app,WorkspaceDock* internal,WorkspaceDock* external,const QString& kind) {
    const bool ready=gui_fixture::wait([&]{return !app.presenter().graph_request_pending() &&
        actual_view_binding(internal,kind,"surface3d") && actual_view_binding(external,kind,"surface3d");});
    if(!ready)qWarning()<<"matrix binding"<<"pending"<<app.presenter().graph_request_pending()<<"internal"<<internal->property("graphKind")
        <<internal->property("numericEndpoint")<<"external"<<external->property("graphKind")<<external->property("numericEndpoint");
    return ready;
}

static void replace_live_contract(gui_fixture::App& app, WorkspaceDock* internal, WorkspaceDock* external) {
    using namespace gui_fixture;
        // A live contract change retains dock identities and layout, rebuilding
        // only the affected renderer and binding the new input contract.
        internal->toggleView(false);
        check(wait([&]{return !internal->property("renderExposed").toBool() && external->property("renderExposed").toBool();}),"hidden/exposed replacement precondition");
        QPointer<QWidget> priorInternal=internal->widget(),priorExternal=external->widget();
        auto changed=app.graph;auto node=std::find_if(changed.nodes.begin(),changed.nodes.end(),[](const auto& n){return n.id==10;});
        const auto historyNode=std::find_if(changed.nodes.begin(),changed.nodes.end(),[](const auto& n){return n.id==8;});
        *node=*historyNode;node->id=10;
        std::erase_if(changed.edges,[](const auto& edge){return edge.to==10;});
        changed.edges.push_back({7,10,0,0});
        std::erase_if(changed.configuration_bindings,[](const auto& binding){return binding.to==10;});
        load_view_draft(app,changed,"live typed contract draft");app.apply();
        check(await_matrix_bindings(app,internal,external,QString::fromStdString(node->kind)),"both actual view bindings acknowledge the applied matrix family");
        auto* internalPanel=qobject_cast<GraphPanel*>(internal->widget());auto* externalPanel=qobject_cast<GraphPanel*>(external->widget());
        check(internalPanel && externalPanel,"rank change must retain universal renderer choices");
        internalPanel->set_display_mode("surface3d");externalPanel->set_display_mode("surface3d");
        check(internalPanel->active_spectrogram() && externalPanel->active_spectrogram(),"matrix explicitly selects surface mode");
        check(priorInternal.isNull() && priorExternal.isNull(),"replacement retained incompatible renderer");
        check(!internalPanel->active_spectrogram()->updatesEnabled() && externalPanel->active_spectrogram()->updatesEnabled(),"replacement lost hidden/exposed renderer state");
        check(external->isFloating() && internal->property("numericEndpoint").toMap()["direction"]=="input","contract change lost host/binding");
        internal->toggleView(true);internal->raise();
        check(wait([&]{return internal->property("renderExposed").toBool() && internalPanel->active_spectrogram()->updatesEnabled();}),"reopen replacement does not resume");
}

static void scalar_rank_and_ports(gui_fixture::App& app, auto& snapshot) {
    using namespace gui_fixture;
        auto* historyPort=app.open(8,1,0);auto* countPort=app.open(12,1,0);
        auto* historyPanel=qobject_cast<GraphPanel*>(historyPort->widget());auto* countPanel=qobject_cast<GraphPanel*>(countPort->widget());
        check(historyPanel && countPanel,"all numeric ranks use universal GraphPanel");
        const auto documentBeforeModes=app.editor->document();const auto revisionBeforeModes=app.presenter().client().snapshot().graph_revision;
        historyPanel->set_display_mode("surface3d");countPanel->set_display_mode("image2d");
        check(historyPanel->active_spectrogram() && countPanel->metrics_view() && !countPanel->image_view(),"matrix and scalar graph families enforce rank");
        countPanel->set_display_mode("points");
        check(countPanel->metrics_view() && !countPanel->active_chart(),"scalar graph cannot select a vector renderer");
        check(app.editor->document()==documentBeforeModes && app.presenter().client().snapshot().graph_revision==revisionBeforeModes,"renderer mode edited DSP schema or applied graph");
        check(historyPort->property("numericEndpoint").toMap()["node"].toInt()==8 && countPort->property("numericEndpoint").toMap()["node"].toInt()==12,"independent sink endpoints collide");
        auto countContext=context(app.graph,12,domain::PortDirection::Input,0);auto& presenter=app.presenter();
        emit presenter.numeric_frame_ready(scalar(countContext,{snapshot.graph_revision,snapshot.epoch},1,9007199254740993ULL));
        check(wait([&]{return countPanel->metrics_view()->exact_value(0)=="9007199254740993";}),"count port exact UInt64 caption");
        auto* metricNode=app.application->_ctx.data_flow_graph->delegateModel<AudioNodeModel>(12);
        check(metricNode && metricNode->add_scalar_input(),"add independent scalar metric port");
        check(metricNode->edit_scalar_input_name(1,"Second metric"),"name scalar metric port");app.apply();
        check(wait([&]{return !presenter.graph_request_pending() && countPanel->metrics_view()->input_count()==2;}),
            "active GUI binding acknowledges both independent scalar input ports");
        snapshot=app.presenter().client().snapshot();application::editor_graph::NumericProcessingGraph metricGraph;
        check(presenter.applied_numeric_graph().has_value(),"read actual applied metrics topology");metricGraph=*presenter.applied_numeric_graph();
        auto secondContext=context(pipeline::core_editor_graph(metricGraph),12,domain::PortDirection::Input,1);
        auto firstContext=context(pipeline::core_editor_graph(metricGraph),12,domain::PortDirection::Input,0);
        emit presenter.numeric_frame_ready(scalar(firstContext,{snapshot.graph_revision,snapshot.epoch},2,9007199254740993ULL));
        emit presenter.numeric_frame_ready(scalar(secondContext,{snapshot.graph_revision,snapshot.epoch},2,18446744073709551615ULL));
        check(wait([&]{return countPanel->metrics_view()->exact_value(1)=="18446744073709551615" && countPanel->metrics_view()->exact_value(0)=="9007199254740993";}),"multiple exact scalar inputs are independently bound");
        check(!countPanel->scalar_inputs().isEmpty(),"graph sidebar metric input controls");
        const auto metricRevision=app.presenter().client().snapshot().graph_revision;
        metricNode=app.application->_ctx.data_flow_graph->delegateModel<AudioNodeModel>(12);
        check(metricNode && metricNode->set_scalar_input_enabled(1,false),"hide metric input");
        check(wait([&]{return countPanel->metrics_view()->input_count()==1;}),"hidden metric remains displayed");
        check(app.presenter().client().snapshot().graph_revision==metricRevision,"hiding metric reconfigures DSP");
        check(metricNode->set_scalar_input_enabled(1,true),"show metric input");
        check(wait([&]{return countPanel->metrics_view()->input_count()==2;}),"reenabled metric missing");
        metricNode=app.application->_ctx.data_flow_graph->delegateModel<AudioNodeModel>(12);
        check(metricNode && metricNode->remove_scalar_input(1),"remove metric port");app.apply();
}

static void terminal_and_latest_preview(gui_fixture::App& app,WorkspaceDock* internal,WorkspaceDock* external,WorkspaceDock* mel,const auto& snapshot,const auto& ctx,const auto& deliver) {
    using namespace gui_fixture;auto& presenter=app.presenter();
        pipeline::DeliveredNumericFrame marker;marker.context=ctx;marker.delivery={snapshot.graph_revision-1,snapshot.epoch};marker.status=pipeline::SessionStatus::unavailable;
        emit presenter.numeric_frame_ready(marker);QCoreApplication::processEvents();check(chart(external)->peak_value()==.75f,"stale marker cleared current view");
        // A live display must not replay a capture backlog at the GUI cadence.
        auto* pollingTimer=app.window->findChild<QTimer*>("numericRenderTimer");
        check(pollingTimer,"numeric polling fallback missing");pollingTimer->stop();
        for(std::uint64_t i=4;i<=100;++i)deliver(i,float(i)/100);
        check(wait([&]{return chart(external)->peak_value()==1.f;},150),"vector display replayed stale FIFO instead of latest preview");
        marker.delivery.graph_revision=snapshot.graph_revision;emit presenter.numeric_frame_ready(marker);
        check(wait([&]{return chart(internal)->value_count()==0 && chart(external)->value_count()==0;}),"unavailable clears all instances");
        pollingTimer->start();
        check(chart(mel)->peak_value()==3.5f,"unavailable leaked to another endpoint");
}
static void delivery_lifecycle(gui_fixture::App& app, WorkspaceDock* internal, WorkspaceDock* external, WorkspaceDock* mel, auto& snapshot, const auto& ctx, const auto& other, const auto& deliver) {
    using namespace gui_fixture;
        // Delivery to one endpoint must not reproject every visible graph.
        check(mel->property("renderExposed").toBool(),"isolation oracle requires exposed Mel");
        QElapsedTimer settled;settled.start();while(settled.elapsed()<80){QCoreApplication::processEvents();QThread::msleep(1);}
        auto& dataCounter=core::perf::counters[std::size_t(core::perf::Stage::ChartData)];
        const auto priorUpdates=dataCounter.count.load();core::perf::enabled=true;auto& presenter=app.presenter();
        emit presenter.numeric_frame_ready(floats(other,{snapshot.graph_revision,snapshot.epoch},2,3.5f));
        const bool changedEndpoint=wait([&]{return chart(mel)->peak_value()==3.5f;});core::perf::enabled=false;
        check(changedEndpoint,"isolated endpoint was not projected");
        if constexpr(BARELIEF_DEV_TELEMETRY)check(dataCounter.count.load()-priorUpdates==1,"unrelated endpoint triggered chart reprojection");
        auto* savedRenderer=internal->widget();internal->toggleView(false);QCoreApplication::processEvents();deliver(2,.5f);
        check(wait([&]{return chart(external)->peak_value()==.5f;}),"external delivery while internal hidden");
        check(chart(internal)->peak_value()==.25f,"hidden renderer performed projection");internal->toggleView(true);internal->raise();
        const bool reopened=wait([&]{return chart(internal)->peak_value()==.5f;});
        if(!reopened)std::fprintf(stderr,"reopen diagnostic: closed=%d visible=%d exposed=%d enabled=%d count=%zu peak=%g endpoint=%d\n",internal->isClosed(),internal->isVisible(),internal->property("renderExposed").toBool(),chart(internal)->updatesEnabled(),std::size_t(chart(internal)->value_count()),double(chart(internal)->peak_value()),!internal->property("numericEndpoint").toMap().isEmpty());
        check(reopened,"reopen gets latest delivery");check(internal->widget()==savedRenderer,"reopen recreated renderer");
        app.apply();snapshot=app.presenter().client().snapshot();deliver(3,.75f);
        check(wait([&]{return chart(internal)->peak_value()==.75f && chart(external)->peak_value()==.75f;}),"compatible Apply fanout");
        terminal_and_latest_preview(app,internal,external,mel,snapshot,ctx,deliver);
}

int main(){
    try {
        using namespace gui_fixture;App app(numeric_test_graph(),{},{},true);app.apply();auto& presenter=app.presenter();
        auto* internal=app.open(10,2);auto* external=duplicate_frequency_view(app,internal);auto* mel=app.open(11,2);
        check(internal!=external && external->isFloating(),"independent representations");
        auto snapshot=app.presenter().client().snapshot();auto ctx=context(app.graph,10,domain::PortDirection::Input);auto other=context(app.graph,11,domain::PortDirection::Input);
        const auto deliver=[&](std::uint64_t sequence,float value){emit presenter.numeric_frame_ready(floats(ctx,{snapshot.graph_revision,snapshot.epoch},sequence,value));};
        deliver(1,.25f);emit presenter.numeric_frame_ready(floats(other,{snapshot.graph_revision,snapshot.epoch},1,3.f));
        check(wait([&]{return chart(internal)->peak_value()==.25f && chart(external)->peak_value()==.25f && chart(mel)->peak_value()==3.f;}),"endpoint fanout and independent nodes");
delivery_lifecycle(app,internal,external,mel,snapshot,ctx,other,deliver);
        scalar_rank_and_ports(app,snapshot);
        replace_live_contract(app,internal,external);
        restore_and_delete_endpoint(app,internal,external);
        live_demand_lifecycle(app);
                std::puts("Canonical GUI endpoint fanout, hidden/reopen, compatible Apply, unavailable and live renderer lifecycle PASS");return 0;
    }catch(const std::exception& error){std::fprintf(stderr,"GUI views: %s\n",error.what());return 1;}
}
