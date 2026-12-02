// SPDX-License-Identifier: MIT
#pragma once
#include <pipeline/numeric_delivery.h>
#include <QWidget>
#include <QElapsedTimer>
#include <QString>
#include <array>
#include <map>
#include <vector>
#include <optional>
#include <functional>
#include <set>

class QTreeWidget;
class QTreeWidgetItem;
class QPlainTextEdit;
class QLabel;
class QCheckBox;
class QVBoxLayout;
class QTimer;
class GuiPresenter;

namespace core_app {
struct RhythmComparisonOutput {
    QString key,semantic,policy,time_basis,unit;
    pipeline::EndpointIdentity endpoint;
    int scalar_index=-1;
    pipeline::EndpointIdentity snapshot;
    pipeline::EndpointIdentity gate;
    double event_offset_seconds=0;
};
struct RhythmComparisonMethod {
    QString family,variant,label,confidence_meaning,configuration;
    std::vector<RhythmComparisonOutput> outputs;
    bool tempo_supported=false;
};
struct RhythmComparisonWindow {
    pipeline::SessionFrameStamp stamp;
    pipeline::DeliveryStamp delivery;
    double origin_seconds=0,frame_grid_end_seconds=0,processed_until_seconds=0;
    std::size_t frames=0;
};
struct RhythmComparisonCatalog {
    QString configuration;
    std::vector<RhythmComparisonMethod> methods;
    pipeline::EndpointIdentity observer;
    std::function<std::optional<RhythmComparisonWindow>(const pipeline::DeliveredNumericFrame&)> snapshot_window;
};
struct RhythmComparisonValue {
    QString status="Waiting for output",text,details;
    std::vector<double> preview;
    pipeline::SessionFrameStamp stamp;
    pipeline::DeliveryStamp delivery;
    qint64 received_ms=-1;
    std::optional<RhythmComparisonWindow> window;
};
bool same_rhythm_publication(const pipeline::SessionFrameStamp&,const pipeline::SessionFrameStamp&) noexcept;
class RhythmComparisonSourceFence {
public:
    enum class Event {Accept,Reset,Stale};
    Event observe(const pipeline::SessionFrameStamp&);
    void clear() noexcept;
private:
    std::optional<std::array<std::uint64_t,3>> source_;
};
// Coalesced preview may miss a pair; unmatched updates never replace a valid window.
class RhythmComparisonSnapshotPairing {
public:
    using Location=std::pair<std::size_t,std::size_t>;
    void add(Location,pipeline::EndpointIdentity anchor);
    void observe(const pipeline::EndpointIdentity&,RhythmComparisonWindow);
    void stage(Location,RhythmComparisonValue);
    std::optional<RhythmComparisonValue> take(Location);
    std::uint64_t unmatched(Location) const;
    void clear();
    const std::map<pipeline::EndpointIdentity,std::vector<Location>>& routes() const{return routes_;}
private:
    struct Pending {pipeline::EndpointIdentity anchor;std::optional<RhythmComparisonValue> value;std::uint64_t unmatched=0;};
    std::map<pipeline::EndpointIdentity,std::vector<Location>> routes_;
    std::map<pipeline::EndpointIdentity,RhythmComparisonWindow> windows_;
    std::map<Location,Pending> pending_;
};
class RhythmComparisonPlot;
// Presentation owns bounded preview values, never processing frames or DSP state.
class RhythmComparisonView final : public QWidget {
public:
    RhythmComparisonView(RhythmComparisonCatalog,GuiPresenter&,QWidget* parent=nullptr);
    void accept_frame(const pipeline::DeliveredNumericFrame&);
    void accept_history(const pipeline::DeliveredNumericHistoryRow&);
    void clear_values();
    std::size_t method_count() const noexcept {return catalog_.methods.size();}
    QString output_status(std::size_t method,std::size_t output) const;
    bool method_received(std::size_t method) const {return method_receipts_.at(method);}
    bool observer_received() const noexcept;
    std::size_t demanded_endpoint_count() const {return observation_endpoints().size();}
protected:
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;
private:
    using Location=std::pair<std::size_t,std::size_t>;
    RhythmComparisonCatalog catalog_;
    GuiPresenter& presenter_;
    QTreeWidget* table_=nullptr;
    QPlainTextEdit* details_=nullptr;
    QLabel* configuration_=nullptr;
    RhythmComparisonPlot* plot_=nullptr;
    QCheckBox* overlays_=nullptr;
    QTimer* refresh_timer_=nullptr;
    QElapsedTimer clock_;
    std::vector<std::vector<RhythmComparisonValue>> values_;
    std::vector<std::vector<bool>> dirty_outputs_;
    std::vector<bool> dirty_methods_;
    bool details_dirty_=false;
    std::vector<bool> method_receipts_;
    RhythmComparisonSnapshotPairing snapshots_;
    std::set<pipeline::EndpointIdentity> primary_fields_,primary_demand_;
    std::map<pipeline::EndpointIdentity,std::vector<Location>> routes_;
    std::map<pipeline::EndpointIdentity,std::vector<Location>> gate_routes_;
    std::map<pipeline::EndpointIdentity,RhythmComparisonValue> gates_;
    std::vector<std::vector<QTreeWidgetItem*>> output_items_;
    std::optional<pipeline::DeliveryStamp> binding_;
    bool awaiting_apply_=true;
    RhythmComparisonSourceFence source_fence_;
    void create_controls();
    void create_table(QVBoxLayout*);
    void create_details(QVBoxLayout*);
    void create_rows();
    void configure_refresh_timer();
    void prepare_primary_demand();
    void add_output_demand(std::set<pipeline::EndpointIdentity>&,const RhythmComparisonOutput&) const;
    void reset_output_value(Location);
    void create_method_row(std::size_t);
    void create_output_row(std::size_t,std::size_t,QTreeWidgetItem*);
    void bind_presenter();
    void bind_numeric_delivery();
    void graph_applied(bool,const QString&);
    void graph_changed();
    void translate();
    void subscribe(bool);
    std::vector<pipeline::EndpointIdentity> observation_endpoints() const;
    void refresh_method(std::size_t);
    void summarize_method_output(Location,std::array<QString,4>& cells,QString& status) const;
    void accept_output(Location,const pipeline::DeliveredNumericFrame&);
    void commit_output(Location,RhythmComparisonValue);
    void commit_snapshot(Location);
    void stage_snapshot(Location,RhythmComparisonValue);
    void accept_snapshot_anchor(const pipeline::DeliveredNumericFrame&);
    bool observe_source(const pipeline::DeliveredNumericFrame&);
    bool source_endpoint(const pipeline::EndpointIdentity&) const;
    void show_output_details(Location,QString&);
    void mark_details_dirty(Location);
    void queue_output_refresh(Location);
    void schedule_refresh();
    void flush_updates();
    void refresh_dirty_method(std::size_t);
    void discard_pending_refresh();
    void refresh_output(Location);
    void show_details();
    void refresh_age();
    bool accept_gate(const pipeline::DeliveredNumericFrame&);
    int decision_status(Location) const;
    QString display_status(Location) const;
    QString display_text(Location) const;
};
RhythmComparisonValue rhythm_comparison_value(const pipeline::DeliveredNumericFrame&,
    const RhythmComparisonOutput&,qint64 received_ms);
}
