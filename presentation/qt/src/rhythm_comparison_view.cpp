// SPDX-License-Identifier: MIT
#include <core_app/rhythm_comparison_view.h>
#include <core_app/gui_presenter.h>
#include <barelief/ui_text.h>
#include "rhythm_comparison_plot.h"
#include <QTreeWidget>
#include <QHeaderView>
#include <QPlainTextEdit>
#include <QLabel>
#include <QCheckBox>
#include <QVBoxLayout>
#include <QSplitter>
#include <QTimer>
#include <algorithm>
#include <array>
#include <tuple>
#include <utility>

namespace core_app {
namespace {
int semantic_column(const QString& semantic) {
    if(semantic=="bpm")return 2;
    if(semantic=="onsets")return 3;
    if(semantic=="beats")return 4;
    if(semantic=="confidence")return 5;
    return 8;
}
QString translated(const QString& key){return ui::text(key.toUtf8().constData());}
auto lineage_key(const RhythmComparisonValue& value) {
    return std::tuple(value.stamp.producer_epoch,value.stamp.generation,value.stamp.sequence);
}
QString output_description(const RhythmComparisonOutput& output) {
    return QStringLiteral("key=%1 semantic=%2\nnode=%3 port=%4 scalar_index=%5\npolicy=%6 time_basis=%7 unit=%8")
        .arg(output.key,output.semantic).arg(output.endpoint.node).arg(output.endpoint.port).arg(output.scalar_index)
        .arg(output.policy,output.time_basis,output.unit)+QStringLiteral("\nsnapshot_node=%1 snapshot_port=%2\ngate_node=%3 gate_port=%4")
        .arg(output.snapshot.node).arg(output.snapshot.port).arg(output.gate.node).arg(output.gate.port)+
        QStringLiteral("\nevent_offset_seconds=%1").arg(output.event_offset_seconds);
}
}
RhythmComparisonView::RhythmComparisonView(RhythmComparisonCatalog catalog,GuiPresenter& presenter,QWidget* parent)
    :QWidget(parent),catalog_(std::move(catalog)),presenter_(presenter) {
    setObjectName("fullComparisonView");clock_.start();create_controls();create_rows();translate();
    configure_refresh_timer();
    bind_presenter();
    connect(&ui::Language::instance(),&ui::Language::changed,this,[this]{translate();});
    auto* timer=new QTimer(this);timer->setInterval(500);
    connect(timer,&QTimer::timeout,this,[this]{if(isVisible())refresh_age();});timer->start();
}
void RhythmComparisonView::configure_refresh_timer() {
    refresh_timer_=new QTimer(this);
    refresh_timer_->setSingleShot(true);
    refresh_timer_->setTimerType(Qt::PreciseTimer);
    connect(refresh_timer_,&QTimer::timeout,this,&RhythmComparisonView::flush_updates);
}
void RhythmComparisonView::bind_presenter() {
    bind_numeric_delivery();
    connect(&presenter_,&GuiPresenter::views_cleared,this,[this]{clear_values();});
    connect(&presenter_,&GuiPresenter::graph_apply_finished,this,[this](quint64,bool accepted,const QString& error){graph_applied(accepted,error);});
    connect(&presenter_,&GuiPresenter::active_graph_changed,this,[this]{graph_changed();});
    connect(&presenter_,&GuiPresenter::selected_device_changed,this,[this]{binding_.reset();awaiting_apply_=false;clear_values();subscribe(false);});
}
void RhythmComparisonView::bind_numeric_delivery() {
    connect(&presenter_,&GuiPresenter::numeric_frame_ready,this,[this](const auto& frame){if(isVisible())accept_frame(frame);});
    connect(&presenter_,&GuiPresenter::numeric_history_ready,this,[this](const auto& row){if(isVisible())accept_history(row);});
    connect(&presenter_,&GuiPresenter::numeric_history_snapshot_ready,this,[this](const auto& frame,quint64,quint64){if(isVisible())accept_frame(frame);});
}
void RhythmComparisonView::graph_applied(bool accepted,const QString& error) {
    if(!awaiting_apply_)return;
    awaiting_apply_=false;clear_values();
    if(!accepted){configuration_->setText(ui::text("Not applied: ")+error);subscribe(false);return;}
    const auto snapshot=presenter_.client().snapshot();binding_=pipeline::DeliveryStamp{snapshot.graph_revision,snapshot.epoch};
    if(isVisible())subscribe(true);
}
void RhythmComparisonView::graph_changed() {
    if(awaiting_apply_ || !binding_)return;
    const auto snapshot=presenter_.client().snapshot();
    if(*binding_==pipeline::DeliveryStamp{snapshot.graph_revision,snapshot.epoch})return;
    binding_.reset();clear_values();subscribe(false);
    configuration_->setText(ui::text("Graph configuration changed; reopen FullComparison"));
}
void RhythmComparisonView::create_controls() {
    auto* layout=new QVBoxLayout(this);
    configuration_=new QLabel(catalog_.configuration,this);configuration_->setWordWrap(true);layout->addWidget(configuration_);
    create_table(layout);create_details(layout);
}
void RhythmComparisonView::create_table(QVBoxLayout* layout) {
    table_=new QTreeWidget(this);table_->setObjectName("rhythmComparisonMethods");table_->setColumnCount(9);
    table_->setAlternatingRowColors(true);table_->setUniformRowHeights(true);table_->header()->setSectionResizeMode(QHeaderView::Interactive);
    const std::array widths{75,230,80,120,110,140,150,100,120};
    for(std::size_t i=0;i<widths.size();++i)table_->setColumnWidth(int(i),widths[i]);
    layout->addWidget(table_,3);
    connect(table_,&QTreeWidget::itemSelectionChanged,this,[this]{show_details();subscribe(isVisible());});
}
void RhythmComparisonView::create_details(QVBoxLayout* layout) {
    overlays_=ui::make<QCheckBox>("Show selected output overlay",this);overlays_->setChecked(true);layout->addWidget(overlays_);
    auto* split=new QSplitter(Qt::Horizontal,this);plot_=new RhythmComparisonPlot(split);
    details_=new QPlainTextEdit(split);details_->setObjectName("rhythmComparisonDetails");details_->setReadOnly(true);
    split->addWidget(plot_);split->addWidget(details_);layout->addWidget(split,2);
    connect(overlays_,&QCheckBox::toggled,plot_,&RhythmComparisonPlot::set_overlays);
}
void RhythmComparisonView::create_rows() {
    values_.resize(catalog_.methods.size());output_items_.resize(catalog_.methods.size());
    method_receipts_.resize(catalog_.methods.size());
    dirty_methods_.resize(catalog_.methods.size());dirty_outputs_.resize(catalog_.methods.size());
    prepare_primary_demand();
    for(std::size_t method=0;method<catalog_.methods.size();++method)create_method_row(method);
    if(table_->topLevelItemCount())table_->setCurrentItem(table_->topLevelItem(0));
}
void RhythmComparisonView::add_output_demand(std::set<pipeline::EndpointIdentity>& endpoints,const RhythmComparisonOutput& output) const {
    for(const auto& endpoint:{output.endpoint,output.snapshot,output.gate})if(endpoint.node>=0)endpoints.insert(endpoint);
}
void RhythmComparisonView::prepare_primary_demand() {
    for(const auto& method:catalog_.methods) {
        bool primary=false;
        for(const auto& output:method.outputs)if(output.semantic!="diagnostic") {
            primary_fields_.insert(output.endpoint);add_output_demand(primary_demand_,output);primary=true;
        }
        if(!primary && !method.outputs.empty()) {
            primary_fields_.insert(method.outputs.front().endpoint);add_output_demand(primary_demand_,method.outputs.front());
        }
    }
}
void RhythmComparisonView::create_method_row(std::size_t index) {
    const auto& method=catalog_.methods[index];
    auto* root=new QTreeWidgetItem(table_);root->setText(0,method.family);root->setText(1,method.label);
    root->setToolTip(5,method.confidence_meaning);
    root->setData(0,Qt::UserRole,qulonglong(index));root->setData(1,Qt::UserRole,-1);
    values_[index].resize(method.outputs.size());
    dirty_outputs_[index].resize(method.outputs.size());
    for(std::size_t output=0;output<method.outputs.size();++output)create_output_row(index,output,root);
    refresh_method(index);
}
void RhythmComparisonView::create_output_row(std::size_t index,std::size_t output,QTreeWidgetItem* root) {
    const auto& descriptor=catalog_.methods[index].outputs[output];auto* child=new QTreeWidgetItem(root);
    child->setText(1,descriptor.key);child->setData(0,Qt::UserRole,qulonglong(index));child->setData(1,Qt::UserRole,qulonglong(output));
    child->setToolTip(1,output_description(descriptor));
    output_items_[index].push_back(child);routes_[descriptor.endpoint].push_back({index,output});
    snapshots_.add({index,output},descriptor.snapshot);
    if(descriptor.gate.node>=0)gate_routes_[descriptor.gate].push_back({index,output});
    reset_output_value({index,output});
    refresh_output({index,output});
}
void RhythmComparisonView::reset_output_value(Location location) {
    const auto& endpoint=catalog_.methods[location.first].outputs[location.second].endpoint;
    auto& value=values_[location.first][location.second];value={};
    if(endpoint.node<0)value.status="Unsupported";
    else if(!primary_fields_.contains(endpoint))value.status="Select to inspect";
}
void RhythmComparisonView::translate() {
    table_->setHeaderLabels({ui::text("Family"),ui::text("Method / output"),"BPM",ui::text("Onsets"),ui::text("Beats"),ui::text("Raw confidence"),ui::text("Status"),ui::text("Preview age"),ui::text("Details")});
    for(std::size_t i=0;i<values_.size();++i){for(std::size_t j=0;j<values_[i].size();++j)refresh_output({i,j});refresh_method(i);}
    show_details();
}
std::vector<pipeline::EndpointIdentity> RhythmComparisonView::observation_endpoints() const {
    auto endpoints=primary_demand_;
    const auto* selected=table_->currentItem();
    if(selected && selected->data(1,Qt::UserRole).toLongLong()>=0)
        add_output_demand(endpoints,catalog_.methods[selected->data(0,Qt::UserRole).toULongLong()].outputs[std::size_t(selected->data(1,Qt::UserRole).toLongLong())]);
    if(catalog_.observer.node>=0)endpoints.insert(catalog_.observer);
    return {endpoints.begin(),endpoints.end()};
}
void RhythmComparisonView::subscribe(bool enabled) {
    presenter_.set_observer_numeric_endpoints(this,enabled && binding_?observation_endpoints():std::vector<pipeline::EndpointIdentity>{});
}
void RhythmComparisonView::showEvent(QShowEvent* event){QWidget::showEvent(event);subscribe(true);schedule_refresh();}
void RhythmComparisonView::hideEvent(QHideEvent* event){refresh_timer_->stop();subscribe(false);QWidget::hideEvent(event);}
void RhythmComparisonView::accept_output(Location location,const pipeline::DeliveredNumericFrame& frame) {
    const auto [method,output]=location;
    if(frame.frame && frame.frame.stamp().sequence>0)method_receipts_[method]=true;
    auto value=rhythm_comparison_value(frame,catalog_.methods[method].outputs[output],clock_.elapsed());
    if(catalog_.methods[method].outputs[output].snapshot.node>=0) {
        stage_snapshot(location,std::move(value));return;
    }
    commit_output(location,std::move(value));
}
void RhythmComparisonView::commit_output(Location location,RhythmComparisonValue value) {
    const auto [method,output]=location;
    const auto& previous=values_[method][output];
    if(previous.received_ms>=0 && lineage_key(value)<lineage_key(previous))return;
    if(previous.received_ms>=0 && value.status==previous.status && lineage_key(value)==lineage_key(previous))return;
    values_[method][output]=std::move(value);
    queue_output_refresh(location);
}
void RhythmComparisonView::commit_snapshot(Location location) {
    auto value=snapshots_.take(location);
    if(value)commit_output(location,std::move(*value));
    else mark_details_dirty(location);
}
void RhythmComparisonView::stage_snapshot(Location location,RhythmComparisonValue value) {
    if(value.status=="Unavailable") {
        if(values_[location.first][location.second].received_ms<0)commit_output(location,std::move(value));
        return;
    }
    if(value.status=="Output error"){commit_output(location,std::move(value));return;}
    snapshots_.stage(location,std::move(value));commit_snapshot(location);
}
void RhythmComparisonView::accept_snapshot_anchor(const pipeline::DeliveredNumericFrame& frame) {
    const auto found=snapshots_.routes().find(frame.context->endpoint);
    if(found==snapshots_.routes().end() || !catalog_.snapshot_window)return;
    const auto window=catalog_.snapshot_window(frame);if(!window)return;
    snapshots_.observe(frame.context->endpoint,*window);
    for(const auto& location:found->second)commit_snapshot(location);
}
bool RhythmComparisonView::source_endpoint(const pipeline::EndpointIdentity& endpoint) const {
    if(snapshots_.routes().contains(endpoint))return true;
    const auto found=routes_.find(endpoint);if(found==routes_.end())return false;
    return std::any_of(found->second.begin(),found->second.end(),[this](Location location){return catalog_.methods[location.first].outputs[location.second].semantic!="diagnostic";});
}
bool RhythmComparisonView::observe_source(const pipeline::DeliveredNumericFrame& frame) {
    if(!frame.frame || !source_endpoint(frame.context->endpoint))return true;
    const auto stamp=frame.frame.stamp();
    const auto event=source_fence_.observe(stamp);
    if(event==RhythmComparisonSourceFence::Event::Stale)return false;
    if(event==RhythmComparisonSourceFence::Event::Reset){clear_values();source_fence_.observe(stamp);}
    return true;
}
void RhythmComparisonView::accept_frame(const pipeline::DeliveredNumericFrame& frame) {
    if(!binding_ || frame.delivery!=*binding_ || !frame.context)return;
    if(!observe_source(frame))return;
    accept_snapshot_anchor(frame);
    accept_gate(frame);
    const auto found=routes_.find(frame.context->endpoint);if(found==routes_.end())return;
    for(const auto& location:found->second)accept_output(location,frame);
}
void RhythmComparisonView::accept_history(const pipeline::DeliveredNumericHistoryRow& row) {
    if(!binding_ || row.compact.delivery!=*binding_ || !row.compact.context)return;
    if(row.compact.context->endpoint==catalog_.observer){plot_->accept_history(row);return;}
    accept_frame(row.compact);
}
bool RhythmComparisonView::observer_received() const noexcept {
    return plot_->accepted_rows()>0 && plot_->history_capacity()==512 && plot_->history_columns()==96 && plot_->last_stamp().sequence>0;
}
void RhythmComparisonView::refresh_output(Location location) {
    const auto [method,output]=location;
    auto* item=output_items_[method][output];item->setText(6,translated(display_status(location)));
    item->setText(semantic_column(catalog_.methods[method].outputs[output].semantic),display_text(location));
}
void RhythmComparisonView::refresh_method(std::size_t index) {
    auto* root=table_->topLevelItem(int(index));const auto& method=catalog_.methods[index];
    std::array<QString,4> cells;
    cells.fill(ui::text("Unsupported"));
    QString status="Available";
    for(std::size_t i=0;i<method.outputs.size();++i)summarize_method_output({index,i},cells,status);
    for(std::size_t i=0;i<cells.size();++i)root->setText(int(i)+2,cells[i]);
    root->setText(6,translated(status));
}
void RhythmComparisonView::summarize_method_output(Location location,std::array<QString,4>& cells,QString& status) const {
    const auto [method,output]=location;
    const auto column=semantic_column(catalog_.methods[method].outputs[output].semantic);
    const auto shown=display_status(location);const auto text=display_text(location);
    if(shown=="Select to inspect")return;
    if(column<6)cells[std::size_t(column-2)]=text.isEmpty()?translated(shown):text;
    if(shown!="Available" && shown!="Available empty")status=shown;
}
void RhythmComparisonView::refresh_age() {
    for(std::size_t method=0;method<values_.size();++method) {
        qint64 latest=-1;
        for(std::size_t output=0;output<values_[method].size();++output) {
            const auto received=values_[method][output].received_ms;latest=std::max(latest,received);
            output_items_[method][output]->setText(7,received<0?QStringLiteral("—"):QString::number(clock_.elapsed()-received)+" ms");
        }
        table_->topLevelItem(int(method))->setText(7,latest<0?QStringLiteral("—"):QString::number(clock_.elapsed()-latest)+" ms");
    }
}
void RhythmComparisonView::show_details() {
    const auto* selected=table_->currentItem();if(!selected)return;
    const auto method=selected->data(0,Qt::UserRole).toULongLong();const auto output=selected->data(1,Qt::UserRole).toLongLong();
    const auto& descriptor=catalog_.methods[method];
    QString text=descriptor.family+" / "+descriptor.variant+"\n"+descriptor.configuration+"\n\n"+ui::text("Raw confidence meaning")+": "+descriptor.confidence_meaning;
    if(output>=0)show_output_details({method,std::size_t(output)},text);
    else plot_->set_preview({},ui::text("Select an output to inspect its values"),false);
    if(details_->toPlainText()!=text)details_->setPlainText(text);
}
void RhythmComparisonView::mark_details_dirty(Location location) {
    if(table_->currentItem()!=output_items_[location.first][location.second])return;
    details_dirty_=true;
    schedule_refresh();
}
void RhythmComparisonView::queue_output_refresh(Location location) {
    dirty_methods_[location.first]=true;
    dirty_outputs_[location.first][location.second]=true;
    details_dirty_|=table_->currentItem()==output_items_[location.first][location.second];
    schedule_refresh();
}
void RhythmComparisonView::schedule_refresh() {
    if(!isVisible() || refresh_timer_->isActive())return;
    refresh_timer_->start(1000/presenter_.numeric_preview_cadence_hz());
}
void RhythmComparisonView::refresh_dirty_method(std::size_t method) {
    dirty_methods_[method]=false;
    auto& outputs=dirty_outputs_[method];
    for(std::size_t output=0;output<outputs.size();++output)if(outputs[output]){
        outputs[output]=false;
        refresh_output({method,output});
    }
    refresh_method(method);
}
void RhythmComparisonView::flush_updates() {
    if(!isVisible())return;
    for(std::size_t i=0;i<dirty_methods_.size();++i)
        if(dirty_methods_[i])refresh_dirty_method(i);
    if(std::exchange(details_dirty_,false))show_details();
}
void RhythmComparisonView::discard_pending_refresh() {
    refresh_timer_->stop();
    for(auto& outputs:dirty_outputs_)std::fill(outputs.begin(),outputs.end(),false);
    std::fill(dirty_methods_.begin(),dirty_methods_.end(),false);
    details_dirty_=false;
}
void RhythmComparisonView::show_output_details(Location location,QString& text) {
    const auto& item=catalog_.methods[location.first].outputs[location.second];const auto& value=values_[location.first][location.second];
    text+="\n\n"+output_description(item)+"\n"+translated(display_status(location))+"\n"+value.text+"\n"+value.details;
    text+="\n"+ui::text("Unpaired preview updates")+": "+QString::number(snapshots_.unmatched(location));
    if(!primary_fields_.contains(item.endpoint))text+="\n"+ui::text("Diagnostic previews update while selected");
    if(value.window) {
        const auto& window=*value.window;
        text+=QStringLiteral("\npaired_window_origin_s=%1 grid_end_s=%2 processed_until_s=%3 frames=%4")
            .arg(window.origin_seconds).arg(window.frame_grid_end_seconds).arg(window.processed_until_seconds).arg(window.frames);
    }
    plot_->set_preview(decision_status(location)?std::vector<double>{}:value.preview,
        item.key+" ["+item.time_basis+"; "+item.unit+"]",item.semantic=="onsets" || item.semantic=="beats");
}
void RhythmComparisonView::clear_values() {
    discard_pending_refresh();
    gates_.clear();snapshots_.clear();source_fence_.clear();std::fill(method_receipts_.begin(),method_receipts_.end(),false);
    for(std::size_t i=0;i<values_.size();++i) {
        for(std::size_t j=0;j<values_[i].size();++j) {
            reset_output_value({i,j});
            refresh_output({i,j});
        }
        refresh_method(i);
    }
    plot_->clear();show_details();
}
QString RhythmComparisonView::output_status(std::size_t method,std::size_t output) const {
    return display_status({method,output});
}
bool RhythmComparisonView::accept_gate(const pipeline::DeliveredNumericFrame& frame) {
    const auto found=gate_routes_.find(frame.context->endpoint);if(found==gate_routes_.end())return false;
    RhythmComparisonOutput descriptor;descriptor.semantic="diagnostic";
    auto value=rhythm_comparison_value(frame,descriptor,clock_.elapsed());
    const auto prior=gates_.find(frame.context->endpoint);
    if(prior!=gates_.end() && lineage_key(value)<lineage_key(prior->second))return true;
    gates_[frame.context->endpoint]=std::move(value);
    for(const auto& location:found->second)queue_output_refresh(location);
    return true;
}
int RhythmComparisonView::decision_status(Location location) const {
    const auto [method,output]=location;const auto& descriptor=catalog_.methods[method].outputs[output];
    if(descriptor.gate.node<0)return 0;
    const auto found=gates_.find(descriptor.gate);
    if(found==gates_.end() || found->second.status!="Available" || found->second.preview.empty())return 2;
    if(found->second.delivery!=values_[method][output].delivery || !same_rhythm_publication(found->second.stamp,values_[method][output].stamp))return 2;
    return found->second.preview.front()==0?1:0;
}
QString RhythmComparisonView::display_status(Location location) const {
    const auto& value=values_[location.first][location.second];
    if(value.status!="Available")return value.status;
    const auto decision=decision_status(location);
    return decision==2?QStringLiteral("Waiting for decision"):decision==1?QStringLiteral("No result"):value.status;
}
QString RhythmComparisonView::display_text(Location location) const {
    if(decision_status(location))return {};
    return values_[location.first][location.second].text;
}
}
