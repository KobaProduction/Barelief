#include "graph_history_query_fixture.h"
#include <graph_core/detail/frame_bridge.h>
#include <atomic>

namespace {
using namespace graph_history_query_fixture;
namespace cf=graph_core::frames;
void multiple_source_ports_keep_geometry_values_counters_and_coordinates() {
    for(const auto workers:{0u,1u,2u,4u}){
        Running run(workers,16,8,3,multiport_graph());run.workers.start(workers);
        auto first=packet(contract(),2,10,1),second=packet(contract(3,3),3,50,7);
        publish(run,1,0,first,2,101);publish(run,1,1,second,3,707);
        auto a=query_ready(run,1,0);identity(a,1,2,101);values(a,std::array<float,4>{10,11,12,13});
        auto saved=own_snapshot(a);run.executor.release_read_barriers();
        auto b=query_ready(run,1,1);identity(b,7,3,707);values(b,std::array<float,9>{50,51,52,53,54,55,56,57,58});
        const auto& bv=std::get<NumericView>(b.frame.payload);
        require(bv.ring.capacity==3 && bv.coordinates.axes[0].size()==24 && bv.coordinates.axes[1].size()==24,"port1 retains independent ring and coordinate geometry");
        const auto expected_times=std::array<double,3>{700,701,702};
        require(std::equal(bv.coordinates.axes[0].begin(),bv.coordinates.axes[0].end(),std::as_bytes(std::span(expected_times)).begin()),"port1 coordinates belong to its own publication");
        run.executor.release_read_barriers();
        auto sink=query_ready(run,4);identity(sink,1,2,101);values(sink,std::array<float,4>{10,11,12,13});
        run.executor.release_read_barriers();
        auto sink_b=query_ready(run,5);identity(sink_b,7,3,707);values(sink_b,std::array<float,9>{50,51,52,53,54,55,56,57,58});
        run.executor.release_read_barriers();
        auto newer=packet(contract(),3,90,2);publish(run,1,0,newer,3,102);
        values(retained(saved,2,101),std::array<float,4>{10,11,12,13});
        auto untouched=query_ready(run,1,1);identity(untouched,7,3,707);
        run.executor.release_read_barriers();run.drain();
        require(run.executor.shutdown()==Status::ok,"multiport History shuts down after read acknowledgements");
        values(retained(saved,2,101),std::array<float,4>{10,11,12,13});dispose(saved);
    }
}
void selector_query_uses_actual_selected_origin_while_other_writer_runs() {
    Running run(2,16,8,3,selector_graph());run.workers.start(2);
    auto inactive=packet(contract(),2,10,1),selected=packet(contract(),3,70,20);
    publish(run,1,0,inactive,2,11);publish(run,2,0,selected,3,220);
    {std::lock_guard lock(run.workers.mutex);run.workers.paused_node=1;run.workers.paused_sequence=2;}
    auto next=packet(contract(),4,300,2);publish(run,1,0,next,4,13,false);pump_until_paused(run);
    auto result=query(run,3);
    identity(result,20,3,220);values(result,std::array<float,6>{70,71,72,73,74,75});
    auto saved=own_snapshot(result);run.executor.release_read_barriers();
    resume(run.workers);run.drain();
    auto after=query_ready(run,3);identity(after,20,3,220);values(after,std::array<float,6>{70,71,72,73,74,75});
    run.executor.release_read_barriers();
    values(retained(saved,3,220),std::array<float,6>{70,71,72,73,74,75});dispose(saved);
    reclaimed(run.executor.scheduler_diagnostics());
}
void cadence_alias_never_relabels_latest_origin_as_old_endpoint() {
    for(const auto materialize:{false,true}){
        Running run(2,16,8,3,cadence_graph(materialize));run.workers.start(2);
        auto old=packet(contract(),2,10,1);publish(run,1,0,old,2,101);
        auto before=query_ready(run,3);identity(before,1,2,101);values(before,std::array<float,4>{10,11,12,13});
        auto saved=own_snapshot(before);run.executor.release_read_barriers();
        auto newer=packet(contract(),3,90,2);publish(run,1,0,newer,3,102);
        const auto calls=run.executor.node_stats(3);require(calls && calls->calls==2 && calls->produced==1,"actual cadence skips the second endpoint publication");
        auto stale=query_ready(run,3);identity(stale,1,2,101);
        if(materialize){
            values(stale,std::array<float,4>{10,11,12,13});
            const auto& value=std::get<NumericView>(stale.frame.payload);
            const std::array<double,2> times{100,101};
            require(!value.ring.capacity && std::ranges::equal(value.coordinates.axes[0],std::as_bytes(std::span(times))),
                "materialized History owns the original logical rows and coordinates in dense storage");
        }
        else {
            require(stale.status==Status::unavailable && !stale.frame.stamp.available,"overwritten alias explicitly unavailable at its original stamp");
            const auto& value=std::get<NumericView>(stale.frame.payload);
            require(value.storage.empty() && value.coordinates.axes[0].empty() && value.coordinates.axes[1].empty() && value.ring.silence_mask.empty(),"stale provenance exposes no latest payload/coordinate/mask spans");
        }
        run.executor.release_read_barriers();
        auto origin=query_ready(run,1);identity(origin,2,3,102);values(origin,std::array<float,6>{90,91,92,93,94,95});
        run.executor.release_read_barriers();
        values(retained(saved,2,101),std::array<float,4>{10,11,12,13});dispose(saved);
        reclaimed(run.executor.scheduler_diagnostics());
    }
}
void endpoint_fence_drains_accepted_promises_before_pinning_writers() {
    Running run(2,16,8,3,local_history_graph());run.workers.start(2);
    const std::array<float,8> one{1,1,1,1,1,1,1,1},two{2,2,2,2,2,2,2,2},three{3,3,3,3,3,3,3,3};
    feed(run,1,1,one,0);
    {std::lock_guard lock(run.workers.mutex);run.workers.paused_node=2;run.workers.paused_sequence=2;}
    require(run.submit(2,two).admission==NumericAdmission::Accepted,"accept first relevant promise before read fence");pump_until_paused(run);
    require(run.submit(3,three).admission==NumericAdmission::Accepted,"accept second relevant promise before read fence");
    require(query(run,6).status==Status::would_block,"read fence waits for previously accepted writer promises");
    require(query(run,7).status==Status::would_block,"overlapping different endpoint cannot replace the bounded active query");
    resume(run.workers);
    auto latest=query_ready(run,6);require(latest.status==Status::ok && latest.ordinal==3 && latest.filled==3,"accepted promise3 drains before History writer pin is acquired");
    const auto& value=std::get<NumericView>(latest.frame.payload);
    for(std::size_t row=0;row<3;++row)for(std::size_t col=0;col<8;++col){
        float actual=0;require(load_element(value,{0,value.actual[0]-3+row,col},actual)==Status::ok && actual==float(row+1),"fence snapshot includes all accepted rows in order without latest relabeling");
    }
    auto saved=own_snapshot(latest);run.executor.release_read_barriers();
    auto forwarded=query_ready(run,7);require(forwarded.status==Status::ok && forwarded.ordinal==3 && forwarded.filled==3,"second endpoint acquires its own fence after first acknowledgement");
    run.executor.release_read_barriers();run.drain();
    require(run.capture.terminals.size()==3,"overlapping queries do not strand accepted root terminals");
    reclaimed(run.executor.scheduler_diagnostics());dispose(saved);
}
void verify_latest_committed_row(const cf::View& view) {
    std::array<PlaneLayout,128> layouts;
    cf::detail::WireView mapped;
    require(mapped.assign(view,layouts)==Status::ok,"latest History has coherent published payload and plane metadata");
    values({Status::ok,mapped.frame},std::array<float,8>{1,1,1,1,1,1,1,1});
}
void latest_history_does_not_wait_for_pending_ancestors() {
    Running run(2,16,8,3,local_history_graph());run.workers.start(2);
    const std::array<float,8> one{1,1,1,1,1,1,1,1},two{2,2,2,2,2,2,2,2},three{3,3,3,3,3,3,3,3};
    feed(run,1,1,one,0);
    {std::lock_guard lock(run.workers.mutex);run.workers.paused_node=2;run.workers.paused_sequence=2;}
    require(run.submit(2,two).admission==NumericAdmission::Accepted,"accept predecessor before the History writer");
    pump_until_paused(run);
    require(query(run,6).status==Status::would_block,"ordered read installs its pending frontier");
    cf::View latest;
    require(run.executor.latest_history_frame(6,0,latest)==cf::Status::would_block,"latest read cannot replace the ordered frontier");
    require(run.submit(3,three).admission==NumericAdmission::NotAccepted,"ordered frontier still fences subsequent PCM");
    run.executor.release_read_barriers();
    std::uint64_t filled=0,ordinal=0;
    require(run.executor.latest_history_frame(6,0,latest,&filled,&ordinal)==cf::Status::ok && filled==1 && ordinal==1 &&
        latest.stamp.source_sequence==1,"latest reads the committed row while a newer ancestor is held");
    require(query(run,6).status==Status::would_block,"same-endpoint ordered read cannot reuse the latest committed lease");
    require(run.executor.detach_history_read().has_value(),"latest committed History can transfer its lease to a copying participant");
    require(run.submit(3,three).admission==NumericAdmission::Accepted,"ingress admits the same refused packet while the copy lease remains held");
    verify_latest_committed_row(latest);
    run.executor.release_detached_history_read();
    require(query(run,6).status==Status::would_block,"ordered read takes its own frontier once the latest copy releases");
    resume(run.workers);
    const auto ordered=query_ready(run,6);
    require(ordered.status==Status::ok && ordered.ordinal==3 && ordered.filled==3,"ordered read waits for all three accepted rows");
    run.executor.release_read_barriers();run.drain();
    require(run.capture.terminals.size()==3 && !run.workers.barrier_timeout,"every admitted packet settles once after the controlled gate");
    reclaimed(run.executor.scheduler_diagnostics());
}
void latest_history_busy_writer_leaves_no_fence() {
    Running run(2,16,8,3,local_history_graph());run.workers.start(2);
    const std::array<float,8> one{1,1,1,1,1,1,1,1},two{2,2,2,2,2,2,2,2},three{3,3,3,3,3,3,3,3};
    feed(run,1,1,one,0);
    {std::lock_guard lock(run.workers.mutex);run.workers.paused_node=6;run.workers.paused_sequence=2;}
    require(run.submit(2,two).admission==NumericAdmission::Accepted,"accept an actual history writer");
    pump_until_paused(run);
    cf::View latest;
    const auto pinned=run.executor.scheduler_diagnostics().pinned_history;
    require(run.executor.latest_history_frame(6,0,latest)==cf::Status::would_block,"running writer cannot lend committed History storage");
    require(run.executor.scheduler_diagnostics().pinned_history==pinned,"refused read retains no additional writer pins");
    require(run.submit(3,three).admission==NumericAdmission::Accepted,"refused latest read installs no inlet fence");
    resume(run.workers);run.drain();
    require(run.capture.terminals.size()==3 && !run.workers.barrier_timeout,"writer conflict leaves all three packets schedulable");
    reclaimed(run.executor.scheduler_diagnostics());
}
void external_history_owners_reclaim_only_after_runtime_acknowledgement() {
    Running run(2,16,8,3,multiport_graph());run.workers.start(2);
    auto first=packet(contract(),2,10,1),second=packet(contract(3,3),1,50,9);
    std::weak_ptr<history_fixture::Arena> first_owner=first.arena,second_owner=second.arena;
    publish(run,1,0,first,2,41);publish(run,1,1,second,1,91);
    auto result=query_ready(run,1);auto saved=own_snapshot(result);run.executor.release_read_barriers();
    dispose(first);dispose(second);
    require(!first_owner.expired() && !second_owner.expired(),"perport owning source snapshots retain external arenas after caller release");
    require(run.executor.shutdown()==Status::ok,"release final source snapshots only after completed work and query acknowledgement");
    require(first_owner.expired() && second_owner.expired(),"all perport external ownership releases at runtime teardown acknowledgement");
    values(retained(saved,2,41),std::array<float,4>{10,11,12,13});dispose(saved);
}
void accepted_history_outlives_the_callers_frame_descriptor() {
    Running run(2,16,8,3,multiport_graph());
    std::optional<Packet> wrapper{packet(contract(),2,10,1)};
    std::weak_ptr<history_fixture::Arena> owner=wrapper->arena;
    const auto borrowed=run.executor.submit_numeric_ports(1,0,wrapper->frame.view(),{1,1},run.capture.callbacks());
    require(borrowed.admission==NumericAdmission::Rejected && borrowed.status==Status::invalid_argument &&
        !borrowed.ticket && !run.executor.has_pending_tasks(),"borrowed ring ingress is rejected without consuming an acceptance credit");
    publish(run,1,0,*wrapper,2,101,false);
    require(run.executor.has_pending_tasks() && run.capture.terminals.empty(),"owning ring ingress is accepted before any worker starts");
    wrapper.emplace(packet(contract(3,3),1,900,91));
    require(!owner.expired(),"the accepted task retains the original arena after replacing the caller's descriptor");
    run.workers.start(2);run.drain();
    require(run.capture.terminals.size()==1 && run.capture.terminals.front().terminal==NumericTerminal::Succeeded,
        "the accepted packet completes once after the caller replaces its descriptor");
    auto source=query_ready(run,1);identity(source,1,2,101);values(source,std::array<float,4>{10,11,12,13});
    const auto& view=std::get<NumericView>(source.frame.payload);
    const std::array<double,2> times{100,101},features{10,11};
    require(view.ring.capacity==4 && view.ring.oldest==0 &&
        std::ranges::equal(view.coordinates.axes[0],std::as_bytes(std::span(times))) &&
        std::ranges::equal(view.coordinates.axes[1],std::as_bytes(std::span(features))),
        "the accepted ring publishes its original geometry and coordinates");
    run.executor.release_read_barriers();
    auto sink=query_ready(run,4);identity(sink,1,2,101);values(sink,std::array<float,4>{10,11,12,13});
    run.executor.release_read_barriers();
    require(run.executor.shutdown()==Status::ok && owner.expired(),"the final runtime acknowledgement reclaims the original arena");
}
void external_missing_marker_keeps_its_own_port_counters_and_other_port_value() {
    Running run(2,16,8,3,multiport_graph());run.workers.start(2);
    auto first=packet(contract(),2,10,1),second=packet(contract(3,3),3,50,7);
    publish(run,1,0,first,2,101);publish(run,1,1,second,3,707);
    auto missing=packet(contract(3,3),0,0,8,false);publish(run,1,1,missing,3,707);
    auto absent=query_ready(run,1,1);identity(absent,8,3,707);
    require(absent.status==Status::unavailable && !absent.frame.stamp.available,"explicit-axis external History marker remains unavailable instead of invented known-clock zero");
    require(std::get<NumericView>(absent.frame.payload).storage.empty(),"missing History marker exposes no stale payload");
    run.executor.release_read_barriers();
    auto unchanged=query_ready(run,1,0);identity(unchanged,1,2,101);values(unchanged,std::array<float,4>{10,11,12,13});
    run.executor.release_read_barriers();
    auto restarted=packet(contract(3,3),1,80,1,true,2);publish(run,1,1,restarted,1,1);
    auto current=query_ready(run,1,1);identity(current,1,1,1);values(current,std::array<float,3>{80,81,82});
    require(current.frame.stamp.generation==2 && current.frame.stamp.discontinuity,
        "source port restart publishes its new generation, rebased ordinal and discontinuity");
    run.executor.release_read_barriers();
    auto other=query_ready(run,1,0);identity(other,1,2,101);values(other,std::array<float,4>{10,11,12,13});
    require(other.frame.stamp.generation==1,"other source output retains its independent generation");
    run.executor.release_read_barriers();
    auto other_sink=query_ready(run,4);identity(other_sink,1,2,101);values(other_sink,std::array<float,4>{10,11,12,13});
    run.executor.release_read_barriers();
    auto restarted_sink=query_ready(run,5);identity(restarted_sink,1,1,1);values(restarted_sink,std::array<float,3>{80,81,82});
    require(restarted_sink.frame.stamp.generation==2,"only the restarted branch publishes the new generation");
    run.executor.release_read_barriers();
    require(run.executor.process_numeric_owned_ports(1,0,first.frame,{1,1},{},101,first.arena,2)==Status::invalid_argument,
        "restarting one lane preserves the sibling's accepted watermark");
    auto subsequent=packet(contract(),3,120,2);publish(run,1,0,subsequent,3,102);
    auto continuing_sink=query_ready(run,4);identity(continuing_sink,2,3,102);values(continuing_sink,std::array<float,6>{120,121,122,123,124,125});
    run.executor.release_read_barriers();reclaimed(run.executor.scheduler_diagnostics());
}
struct LocalHistoryMarker {
    bool filled_only;
    std::size_t outputs=0,history_events=0;
    void check(const DataFrameView& frame,Status status) const {
        require(status==Status::unavailable && !frame.stamp.available && frame.stamp.source_sequence==2 &&
            frame.stamp.producer_epoch==7 && frame.stamp.generation==1,"local unavailable marker carries its own source stamp and status");
        const auto& value=std::get<NumericView>(frame.payload);
        require(value.contract && value.actual==std::array<std::size_t,2>{filled_only?1u:4u,8u} &&
            value.ring.capacity==4 && value.ring.oldest==(filled_only?0u:1u),"local marker uses the same selected or padded History geometry as its last row");
        require(value.storage.empty() && value.planes.empty() && value.coordinates.axes[0].empty() &&
            value.coordinates.axes[1].empty() && value.ring.silence_mask.empty(),"local unavailable marker exposes no borrowed payload or metadata");
    }
    static void output(void* user,const NumericPortFrameView& event) {
        if(event.identity!=PortIdentity{6,0})return;
        auto& self=*static_cast<LocalHistoryMarker*>(user);
        self.check(event.frame,event.status);++self.outputs;
    }
    static void history(void* user,const NumericHistoryRowView& event) {
        if(event.endpoint.identity!=PortIdentity{6,0})return;
        auto& self=*static_cast<LocalHistoryMarker*>(user);
        require(event.event==NumericHistoryEventKind::Unavailable && event.filled_count==1 && event.capacity==4 &&
            event.accepted_row_ordinal==1,"unavailable History callback retains exact counters without appending a row");
        self.check(event.endpoint.frame,event.endpoint.status);++self.history_events;
    }
};
void local_unavailable_history_uses_selected_marker_geometry() {
    for(const auto filled_only:{false,true}) {
        Running run(0,16,8,3,local_history_graph(filled_only,4));
        const std::array<float,8> row{1,2,3,4,5,6,7,8};
        require(run.submit(1,row).admission==NumericAdmission::Accepted,"admit the one local History row");
        run.drain(true);
        const auto previous=query(run,6);
        require(previous.status==Status::ok && previous.filled==1 && previous.ordinal==1,"one local row is retained before the unavailable interval");
        const auto contract=std::get<NumericContract>(run.executor.plan()->port_contract(1,PortDirection::Output,0).value());
        auto stamp=clock_stamp(8,8,2);stamp.producer_epoch=7;stamp.available=false;
        LocalHistoryMarker marker{filled_only};
        require(run.executor.process_numeric_ports(1,{stamp,NumericView{&contract}},{1,1},
            {LocalHistoryMarker::output,nullptr,LocalHistoryMarker::history,&marker})==Status::ok,"process explicit unavailable marker on the same source lineage");
        require(marker.outputs==1 && marker.history_events==1,"output and History callback each deliver the exact local marker");
        const auto snapshot=query(run,6);
        require(snapshot.filled==1 && snapshot.ordinal==1,"query sees the marker's original retained row count and ordinal");
        marker.check(snapshot.frame,snapshot.status);
        reclaimed(run.executor.scheduler_diagnostics());
    }
}
void disabled_external_history_ports_publish_typed_zero_with_truthful_counts() {
    Running run(2,16,8,3,multiport_graph(false));run.workers.start(2);
    auto first=packet(contract(),2,10,1),second=packet(contract(3,3),3,50,7);
    publish(run,1,0,first,2,101);publish(run,1,1,second,3,707);
    auto a=query_ready(run,1,0);identity(a,1,2,101);values(a,std::array<float,4>{});
    run.executor.release_read_barriers();
    auto b=query_ready(run,1,1);identity(b,7,3,707);values(b,std::array<float,9>{});
    run.executor.release_read_barriers();
    auto sink=query_ready(run,5);identity(sink,7,3,707);values(sink,std::array<float,9>{});
    run.executor.release_read_barriers();reclaimed(run.executor.scheduler_diagnostics());
}
cf::HistoryStorageRevision read_history_storage(Running& run,NodeId node,std::uint64_t ordinal) {
    cf::HistoryReadProgress progress;
    cf::View view;
    require(run.executor.latest_history_frame(node,0,view,progress)==cf::Status::ok &&
        progress.ordinal==ordinal && progress.filled==ordinal,"read committed History and metadata under one lease");
    run.executor.release_read_barriers();
    require(progress.storage.owner_node==6 && progress.storage.owner_port==0 && progress.storage.reset_generation,
        "snapshot provenance is the actual History owner, including through an alias");
    return progress.storage;
}
void explicit_reset_updates_direct_and_actual_alias_without_reusing_old_mask() {
    Running run(2,16,8,3,local_history_graph());run.workers.start(2);
    const std::array<float,8> one{1,1,1,1,1,1,1,1};feed(run,1,1,one,0);
    const auto prior_storage=read_history_storage(run,7,1);
    auto before=query_ready(run,7);require(before.status==Status::ok && before.ordinal==1 && before.filled==1,"actual forwarding alias begins with one real row");
    auto saved=own_snapshot(before);run.executor.release_read_barriers();
    require(run.executor.plan()->reset_history(6,*run.executor.context())==Status::ok,"explicit reset of quiescent actual History owner");
    auto direct=query_ready(run,6);
    require(direct.status==Status::ok && direct.filled==0 && direct.ordinal==0 && direct.frame.stamp.available && direct.frame.stamp.discontinuity,"direct reset is known empty at current lineage");
    const auto reset_stamp=direct.frame.stamp;run.executor.release_read_barriers();
    auto alias=query_ready(run,7);
    require(alias.status==Status::ok && alias.filled==0 && alias.ordinal==0 && alias.frame.stamp.available && alias.frame.stamp.discontinuity,"alias of the actual reset storage is fresh empty instead of stale cadence data");
    require(alias.frame.stamp.producer_epoch==reset_stamp.producer_epoch && alias.frame.stamp.generation==reset_stamp.generation,"reset alias inherits current actual owner lineage");
    const auto& empty=std::get<NumericView>(alias.frame.payload);
    for(std::size_t row=0;row<empty.actual[0];++row)for(std::size_t col=0;col<empty.actual[1];++col){
        float actual=1;require(load_element(empty,{0,row,col},actual)==Status::ok && actual==0,"reset alias never uses old route mask or old rows");
    }
    run.executor.release_read_barriers();
    const auto direct_storage=read_history_storage(run,6,0);
    const auto aliased_storage=read_history_storage(run,7,0);
    require(direct_storage.reset_generation==aliased_storage.reset_generation &&
        direct_storage.reset_generation>prior_storage.reset_generation,"fresh empty storage advances the same actual owner generation");
    feed(run,1,2,one,8);
    feed(run,1,3,one,16);
    require(read_history_storage(run,7,2).reset_generation==aliased_storage.reset_generation,
        "later committed rows keep the reset generation after the first boundary");
    const auto old=retained(saved,1,1);const auto& owned=std::get<NumericView>(old.frame.payload);
    float value=0;require(load_element(owned,{0,owned.actual[0]-1,0},value)==Status::ok && value==1,"owning cold snapshot survives explicit owner reset");
    dispose(saved);reclaimed(run.executor.scheduler_diagnostics());
}
void public_frame_runtime_bridge_preserves_requested_port_publication() {
    Running run(2,16,8,3,multiport_graph());run.workers.start(2);
    auto first=packet(contract(),2,10,1),second=packet(contract(3,3),3,50,7);
    publish(run,1,0,first,2,101);publish(run,1,1,second,3,707);
    graph_core::frames::Runtime& endpoint=run.executor;
    graph_core::frames::View value;std::uint64_t filled=0,ordinal=0;
    require(endpoint.history_frame(1,1,value,&filled,&ordinal)==graph_core::frames::Status::ok,"public neutral History endpoint bridge is available");
    const auto& numeric=std::get<graph_core::frames::NumericView>(value.payload);
    require(filled==3 && ordinal==707 && value.stamp.sequence==7 && value.stamp.producer_epoch==71,"public bridge retains exact requested output port stamp/counters");
    require(numeric.actual==std::array<std::size_t,2>{3,3} && numeric.ring.capacity==3 && numeric.planes.size()==1,"public bridge retains requested port layout and geometry");
    const auto expected=std::array<float,9>{50,51,52,53,54,55,56,57,58};
    const auto bytes=std::as_bytes(std::span(expected));
    require(numeric.storage.size()>=bytes.size() && std::equal(bytes.begin(),bytes.end(),numeric.storage.begin()),"public bridge exposes port1 bytes instead of node-global last/port0 data");
    run.executor.release_read_barriers();reclaimed(run.executor.scheduler_diagnostics());
}
void next_serialized_mutator_releases_loan_and_preserves_cold_copy() {
    Running run(2,16,8,3,multiport_graph());run.workers.start(2);
    auto first=packet(contract(),2,10,1),second=packet(contract(3,3),3,50,7);
    publish(run,1,0,first,2,101);publish(run,1,1,second,3,707);
    auto borrowed=query_ready(run,1,0);identity(borrowed,1,2,101);
    auto saved=own_snapshot(borrowed);
    auto next=packet(contract(3,3),3,90,8,true,1,1);
    publish(run,1,1,next,3,708);
    values(retained(saved,2,101),std::array<float,4>{10,11,12,13});
    require(run.capture.terminals.size()==3,"next serialized mutator releases borrowed port0 loan and does not strand Accepted source port1 promise");
    run.executor.release_read_barriers();
    auto other=query_ready(run,1,1);identity(other,8,3,708);values(other,std::array<float,9>{90,91,92,93,94,95,96,97,98});
    run.executor.release_read_barriers();values(retained(saved,2,101),std::array<float,4>{10,11,12,13});
    dispose(saved);reclaimed(run.executor.scheduler_diagnostics());
}
void detached_refresh_preserves_both_source_port_owners_and_current_versions() {
    Running run(2,16,8,3,multiport_graph());run.workers.start(2);
    auto first=packet(contract(),2,10,1),second=packet(contract(3,3),3,50,7);
    publish(run,1,0,first,2,101);publish(run,1,1,second,3,707);
    graph_core::PreparedExecution candidate;prepare(run,candidate);
    auto updated=packet(contract(),3,90,2);publish(run,1,0,updated,3,102);
    const auto* working=run.executor.plan();
    require(run.executor.apply(std::move(candidate))==Status::would_block && run.executor.plan()==working && candidate,"stale candidate refuses to rewind port0 publication");
    refresh(run,candidate);require(run.executor.apply(std::move(candidate))==Status::ok,"cold detached refresh atomically applies current perport metadata");
    dispose(first);dispose(second);dispose(updated);
    auto a=query_ready(run,1,0);identity(a,2,3,102);values(a,std::array<float,6>{90,91,92,93,94,95});
    run.executor.release_read_barriers();
    auto b=query_ready(run,1,1);identity(b,7,3,707);values(b,std::array<float,9>{50,51,52,53,54,55,56,57,58});
    const auto& view=std::get<NumericView>(b.frame.payload);
    const auto times=std::array<double,3>{700,701,702};
    require(std::equal(view.coordinates.axes[0].begin(),view.coordinates.axes[0].end(),std::as_bytes(std::span(times)).begin()),"refresh deep metadata coordinates name unchanged port1 owner");
    run.executor.release_read_barriers();reclaimed(run.executor.scheduler_diagnostics());
}
void resized_history_record_describes_new_buffer_and_retains_exact_newest_rows() {
    Running run(2,16,8,3,local_history_graph());run.workers.start(2);
    for(std::uint64_t sequence=1;sequence<=6;++sequence){
        std::array<float,8> input{};input.fill(float(sequence));feed(run,1,sequence,input,std::int64_t((sequence-1)*8));
    }
    auto old=query_ready(run,6);require(old.status==Status::ok && old.filled==6 && old.ordinal==6,"resize fixture starts with six committed rows");
    auto saved=own_snapshot(old);run.executor.release_read_barriers();
    auto& history=run.definition.nodes[2];history.parameters=HistoryProcessingParameters{4,true};
    require(bool(derive_processing_node_contracts(history,run.settings.admission)),"derive resized History capacity");
    run.definition.nodes[3].inputs[0].contract=history.outputs[0].contract;
    require(bool(derive_processing_node_contracts(run.definition.nodes[3],run.settings.admission)),"derive explicit resized alias contract");
    graph_core::PreparedExecution candidate;prepare(run,candidate);
    require(run.executor.apply(std::move(candidate))==Status::ok,"compatible resize applies regenerated own History publication");
    auto current=query_ready(run,6);
    require(current.status==Status::ok && current.filled==4 && current.ordinal==6 && current.frame.stamp.sequence==old.frame.stamp.sequence,"new buffer record retains original committed stamp/ordinal with new filled count");
    const auto& view=std::get<NumericView>(current.frame.payload);
    require(view.actual==std::array<std::size_t,2>{4,8} && view.ring.capacity==4,"publication layout describes new resized storage, not prior geometry");
    for(std::size_t row=0;row<4;++row)for(std::size_t column=0;column<8;++column){
        float value=0;require(load_element(view,{0,row,column},value)==Status::ok && value==float(row+3),"resize keeps exact newest rows3/4/5/6");
    }
    run.executor.release_read_barriers();
    const auto before=retained(saved,6,6);const auto& original=std::get<NumericView>(before.frame.payload);
    require(original.actual==std::array<std::size_t,2>{6,8},"owning old snapshot keeps its original geometry after resize");
    for(std::size_t row=0;row<6;++row){
        float value=0;require(load_element(original,{0,row,0},value)==Status::ok && value==float(row+1),"owning old snapshot survives new buffer publication and retirement");
    }
    dispose(saved);reclaimed(run.executor.scheduler_diagnostics());
}
void compatible_apply_does_not_revalidate_a_stale_cadence_alias() {
    Running run(2,16,8,3,cadence_graph(false));run.workers.start(2);
    auto first=packet(contract(),2,10,1),second=packet(contract(),3,90,2);
    publish(run,1,0,first,2,101);publish(run,1,0,second,3,102);
    auto before=query_ready(run,3);identity(before,1,2,101);require(before.status==Status::unavailable,"alias is stale before compatible Apply");
    run.executor.release_read_barriers();
    graph_core::PreparedExecution candidate;prepare(run,candidate);
    require(run.executor.apply(std::move(candidate))==Status::ok,"compatible Apply copies exact version records");
    auto after=query_ready(run,3);identity(after,1,2,101);
    require(after.status==Status::unavailable && std::get<NumericView>(after.frame.payload).storage.empty(),"copied generation/version cannot relabel latest provider payload as stale endpoint");
    run.executor.release_read_barriers();
    auto third=packet(contract(),4,150,3);publish(run,1,0,third,4,103);
    auto recovered=query_ready(run,3);identity(recovered,3,4,103);
    values(recovered,std::array<float,8>{150,151,152,153,154,155,156,157});
    run.executor.release_read_barriers();reclaimed(run.executor.scheduler_diagnostics());
}
void nonprimary_history_source_port_is_admitted_and_charged_independently() {
    Running baseline(2,16,8,3,mixed_source_graph(false));
    Running run(2,16,8,3,mixed_source_graph(true));run.workers.start(2);
    Running both(2,16,8,3,mixed_source_graph(true,true));
    const auto ordinary=baseline.executor.plan()->numeric_admission(),history=run.executor.plan()->numeric_admission();
    const auto two=both.executor.plan()->numeric_admission();
    const auto retained_bound=run.settings.admission.frame.max_payload_bytes+run.settings.admission.frame.max_metadata_bytes;
    require(ordinary && history && history->resources.payload_bytes>=ordinary->resources.payload_bytes+retained_bound,"History source retention is charged when port0 is ordinary PCM and only port1 is History");
    require(two && two->resources.payload_bytes>=history->resources.payload_bytes+retained_bound,"second History source output owns a separate full retention bound instead of reusing port0 geometry/storage charge");
    auto input=packet(contract(3,3),3,50,7);publish(run,1,1,input,3,707);
    auto snapshot=query_ready(run,1,1);identity(snapshot,7,3,707);
    values(snapshot,std::array<float,9>{50,51,52,53,54,55,56,57,58});
    run.executor.release_read_barriers();reclaimed(run.executor.scheduler_diagnostics());
}
void prepared_history_envelope_checks_the_retained_blocks() {
    auto settings=profile();
    settings.owned_history_ingress_budget=OwnedHistoryIngressBudget{8192,64};
    const auto definition=mixed_source_graph(true);
    Running bounded(0,16,8,3,definition,2,settings);
    auto input=packet(contract(3,3),3,50,7);
    const auto rejected=bounded.executor.process_numeric_owned_ports(1,1,input.frame,{1,1},
        bounded.capture.callbacks(),707,input.arena,3);
    require(rejected==Status::exhausted && bounded.capture.terminals.empty(),
        "tiny metadata views do not conceal an oversized retained slot");
    settings.owned_history_ingress_budget=OwnedHistoryIngressBudget{8192,8192};
    Running sufficient(0,16,8,3,definition,2,settings);
    publish(sufficient,1,1,input,3,707);
    auto snapshot=query_ready(sufficient,1,1);
    identity(snapshot,7,3,707);
    values(snapshot,std::array<float,9>{50,51,52,53,54,55,56,57,58});
    sufficient.executor.release_read_barriers();
    reclaimed(sufficient.executor.scheduler_diagnostics());
}
NumericProcessingGraph aligned_history_graph(const NumericRuntimeProfile& settings,NumericContract value) {
    OwnedProcessingContract owned;
    require(own_processing_contract(value,settings.admission.frame,65536,owned)==Status::ok,"own wide external History contract");
    ConfiguredProcessingNode source{1,"NetworkInput",EndpointProcessingParameters{}, {},{{0,PortDirection::Output,std::move(owned)}}};
    return {"aligned-history-ingress",{},{std::move(source)},{}};
}
void aligned_allocator_history_can_resume_after_refused_oversize_lease() {
    constexpr std::size_t extent=1025;
    auto settings=profile();
    settings.admission.frame.max_elements=extent*extent;
    settings.admission.frame.max_string_bytes=7;
    settings.owned_history_ingress_budget=OwnedHistoryIngressBudget{4*1024*1024,0};
    auto value=contract(extent,extent);value.coordinates={};value.clock.domain="live";
    Running run(0,16,8,3,aligned_history_graph(settings,value),2,settings);
    std::vector<float> samples(extent*extent,42.f);
    std::vector<std::byte> mask(extent);
    const PlaneLayout plane{0,{extent*sizeof(float),sizeof(float)}};
    auto packet=stamp(1);packet.stream_id="sample7";packet.has_sample_interval=false;
    const NumericView history{&value,std::as_bytes(std::span(samples)),std::span(&plane,1),
        {extent,extent},{extent,0,mask},{}};
    auto view=graph_core::frames::detail::own_view({packet,history});
    const auto limits=graph_core::frames::frame_limits(settings.admission);
    graph_core::frames::RetentionRequirements requested;
    require(graph_core::frames::retention_requirements(view,limits,requested)==graph_core::frames::Status::ok,
        "measure unrounded backing and metadata from actual retained frame");
    using graph_core::frames::Pool;
    auto exact=std::make_shared<Pool>(2,limits,requested.payload_bytes,requested.metadata_bytes);
    const auto send=[&](const std::shared_ptr<Pool>& pool,std::uint64_t ordinal) {
        graph_core::frames::OwnedFrame owned;
        require(pool->retain(view,owned)==graph_core::frames::Status::ok,"use real owning allocator for History ingress");
        return run.executor.process_owned_port_frame(1,0,owned,{1,1},{},ordinal,pool,extent);
    };
    using graph_core::frames::Status;
    require(send(exact,extent)==Status::ok,"odd-size 1025×1025 frame admits aligned payload and metadata");
    view.stamp.sequence=2;std::get<graph_core::frames::NumericView>(view.payload).ring.oldest=1;
    auto oversize=std::make_shared<Pool>(1,limits,requested.payload_bytes+alignof(std::max_align_t),requested.metadata_bytes);
    require(send(oversize,extent+1)==Status::exhausted,"refuse a reserved slot larger than the prepared alignment allowance");
    require(send(exact,extent+1)==Status::ok,"the same sequence/ordinal resumes with a conforming lease");
    graph_core::frames::View snapshot;std::uint64_t filled=0,ordinal=0;
    require(run.executor.history_frame(1,0,snapshot,&filled,&ordinal)==Status::ok &&
        filled==extent && ordinal==extent+1,"accepted provider progress remains exact after refused allocation");
    const auto& ring=std::get<graph_core::frames::NumericView>(snapshot.payload).ring;
    require(ring.capacity==extent && ring.oldest==1,"snapshot retains true wrapped cursor");
    run.executor.release_read_barriers();
}
struct CompactProjectionProbe : std::enable_shared_from_this<CompactProjectionProbe> {
    GraphExecutor& executor;
    std::atomic_bool entered=false,proceed=false;
    std::size_t rows=0,completed=0;
    explicit CompactProjectionProbe(GraphExecutor& value):executor(value){}
    static cf::Status project(void* user,const cf::HistoryRow& row) noexcept {
        auto& probe=*static_cast<CompactProjectionProbe*>(user);
        probe.entered.store(true);
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
        while(!probe.proceed.load() && std::chrono::steady_clock::now()<deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if(!probe.proceed.load() || row.accepted_row_ordinal!=1 || row.endpoint.frame.stamp.stream_id!="probe")
            return cf::Status::invalid_argument;
        const auto& endpoint=std::get<cf::NumericView>(row.endpoint.frame.payload);
        if(!endpoint.storage.empty() || !endpoint.planes.empty() || endpoint.ring.capacity)return cf::Status::incompatible_contract;
        cf::detail::WireView compact;std::array<PlaneLayout,1> layouts;
        if(compact.assign(row.compact,layouts)!=Status::ok)return cf::Status::invalid_argument;
        float value=0;
        const auto& numeric=std::get<NumericView>(compact.frame.payload);
        return load_element(numeric,{0,0,0},value)==Status::ok && value==.25f?cf::Status::ok:cf::Status::malformed;
    }
    static void complete(void* user,cf::ProjectionResult result) noexcept {
        auto& probe=*static_cast<CompactProjectionProbe*>(user);
        require(result.status==cf::Status::ok && result.disposition==cf::ProjectionDisposition::Publish,
            "first compact payload and stamp survive the next History writer");
        ++probe.completed;
    }
    static void history(void* user,const cf::HistoryRow& row) {
        auto& probe=*static_cast<CompactProjectionProbe*>(user);
        if(row.endpoint.node!=6 || row.event!=cf::HistoryEvent::Row || ++probe.rows!=1)return;
        cf::ProjectionRequest request;
        request.source=row;request.user=user;request.lifetime=probe.shared_from_this();
        request.history=project;request.completed=complete;
        require(probe.executor.defer_projection(request)==cf::Status::ok,"lease committed compact row for worker projection");
    }
    cf::Callbacks callbacks() {return {nullptr,nullptr,history,this};}
};
void submit_projection_history_sample(Running& run,CompactProjectionProbe& probe,std::uint64_t sequence,float level) {
    const auto contract=std::get<NumericContract>(*run.executor.plan()->port_contract(1,PortDirection::Output,0));
    std::array<float,8> samples;samples.fill(level);
    const PlaneLayout plane{0,{sizeof(float),0}};
    auto stamp=clock_stamp(std::int64_t((sequence-1)*8),8,sequence);
    stamp.timestamp_ticks=stamp.sample_begin;stamp.stream_id="probe";
    const NumericView payload{&contract,std::as_bytes(std::span(samples)),std::span(&plane,1),{8,1}};
    const auto accepted=run.executor.submit_frame(1,0,cf::detail::own_view({stamp,payload}),{1,1},probe.callbacks());
    require(accepted.admission==cf::Admission::Accepted,"accept exact next History sample independently of compact projection");
}
template<class Ready> void pump_projection(CompactProjectionProbe& probe,Ready ready) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    while(!ready()){
        require(probe.executor.commit_frames({1,1},probe.callbacks())==cf::Status::ok,"commit History projection work");
        require(std::chrono::steady_clock::now()<deadline,"History writer and compact reader make independent progress");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
void compact_projection_does_not_pin_the_history_writer() {
    auto settings=profile();settings.projection_slots=2;
    Running run(2,16,8,3,local_history_graph(),2,settings);run.workers.start(2);
    auto probe=std::make_shared<CompactProjectionProbe>(run.executor);
    submit_projection_history_sample(run,*probe,1,.25f);
    pump_projection(*probe,[&]{return probe->entered.load();});
    submit_projection_history_sample(run,*probe,2,.5f);
    pump_projection(*probe,[&]{return probe->rows==2;});
    require(probe->completed==0,"second History row commits while the first compact projector is held");
    probe->proceed.store(true);
    pump_projection(*probe,[&]{return probe->completed==1 && !run.executor.has_pending_tasks();});
    reclaimed(run.executor.scheduler_diagnostics());
}
void public_missing_history_port_preserves_exact_counters_and_provider_watermark() {
    Running run(2,16,8,3,multiport_graph());run.workers.start(2);run.capture.minimum_node=1;
    auto first=packet(contract(),2,10,1),second=packet(contract(3,3),3,50,7);
    publish(run,1,0,first,2,101);publish(run,1,1,second,3,707);run.capture.records.clear();
    missing(run,1,missing_stamp());
    auto absent=query_ready(run,1,1);
    require(absent.status==Status::unavailable && !absent.frame.stamp.available && absent.ordinal==707 && absent.filled==3,"public missing port1 preserves its committed external History counters");
    const auto& view=std::get<NumericView>(absent.frame.payload);
    require(view.storage.empty() && view.coordinates.axes[0].empty() && view.coordinates.axes[1].empty() && view.ring.silence_mask.empty(),"explicit-axis missing History exposes no old or invented spans");
    run.executor.release_read_barriers();
    auto other=query_ready(run,1,0);identity(other,1,2,101);values(other,std::array<float,4>{10,11,12,13});
    run.executor.release_read_barriers();
    auto recovered=packet(contract(3,3),3,80,8,true,1,1);publish(run,1,1,recovered,3,708);
    auto next=query_ready(run,1,1);identity(next,8,3,708);values(next,std::array<float,9>{80,81,82,83,84,85,86,87,88});
    run.executor.release_read_barriers();reclaimed(run.executor.scheduler_diagnostics());
}
void axes_none_history_missing_target_uses_known_zero_or_unknown_unavailable() {
    for(const auto known:{false,true}){
        Running run(2,16,8,3,missing_graph(true,known));run.workers.start(2);run.capture.minimum_node=1;
        const auto target=std::get<NumericContract>(run.definition.nodes[0].outputs[1].contract.view());
        auto first=packet(target,3,50,7);publish(run,1,1,first,3,707);run.capture.records.clear();
        missing(run,1,missing_stamp());targeted_marker(run.capture,known,{3,3});
        auto current=query_ready(run,1,1);
        require(current.ordinal==707 && current.filled==3,"synthetic History zero/unavailable never increments accepted provider row counters");
        if(known)values(current,std::array<float,9>{});
        else require(current.status==Status::unavailable && !current.frame.stamp.available,"unknown-clock History remains unavailable");
        run.executor.release_read_barriers();
        auto next=packet(target,3,80,8,true,1,1);publish(run,1,1,next,3,708);
        auto recovered=query_ready(run,1,1);identity(recovered,8,3,708);
        values(recovered,std::array<float,9>{80,81,82,83,84,85,86,87,88});
        run.executor.release_read_barriers();reclaimed(run.executor.scheduler_diagnostics());
    }
}
void ordinary_numeric_missing_target_keeps_other_port_and_actual_sequence() {
    const std::array<float,8> first{1,2,3,4,5,6,7,8};
    const std::array<float,4> second{10,11,12,13},next{20,21,22,23};
    for(const auto known:{false,true}){
        Running run(2,16,8,3,missing_graph(false,known));run.workers.start(2);run.capture.minimum_node=1;
        require(run.submit_at(1,0,1,first,0).admission==NumericAdmission::Accepted,"prime independent ordinary source port0");run.drain();
        require(run.submit_at(1,1,7,second,24).admission==NumericAdmission::Accepted,"prime ordinary source port1 provider watermark");run.drain();run.capture.records.clear();
        missing(run,1,missing_stamp());targeted_marker(run.capture,known,{4,1});
        require(run.submit_at(1,1,8,next,28).admission==NumericAdmission::Accepted,"actual seq8 after local missing900 is accepted without replay or provider watermark advance");run.drain();
        const auto output=std::find_if(run.capture.records.rbegin(),run.capture.records.rend(),[](const Record& value){return value.node==1 && value.port==1 && value.available;});
        require(output!=run.capture.records.rend(),"provider recovery stays on requested ordinary source output");exact_values(*output,next);
        reclaimed(run.executor.scheduler_diagnostics());
    }
}
void public_missing_invalid_port_rejects_before_any_processing_state_change() {
    Running run(2,16,8,3,multiport_graph());run.workers.start(2);
    auto first=packet(contract(),2,10,1),second=packet(contract(3,3),3,50,7);
    publish(run,1,0,first,2,101);publish(run,1,1,second,3,707);
    const auto revision=run.executor.context()->mutation_revision();const auto stats=run.executor.node_stats(1);
    graph_core::frames::Runtime& endpoint=run.executor;
    require(endpoint.advance_missing_port_frame(1,9,missing_stamp(),{1,1})==graph_core::frames::Status::invalid_argument,"undeclared source port missing is rejected atomically");
    const auto after=run.executor.node_stats(1);
    require(stats && after && after->calls==stats->calls && after->produced==stats->produced && run.executor.context()->mutation_revision()==revision,"invalid missing port changes no kernel counters or working revision");
    require(!run.executor.has_pending_tasks(),"rejected missing port creates no Accepted promise");
    auto a=query_ready(run,1,0);identity(a,1,2,101);values(a,std::array<float,4>{10,11,12,13});run.executor.release_read_barriers();
    auto b=query_ready(run,1,1);identity(b,7,3,707);values(b,std::array<float,9>{50,51,52,53,54,55,56,57,58});run.executor.release_read_barriers();
    reclaimed(run.executor.scheduler_diagnostics());
}
void pinned_cold_facade_retains_exact_ports_without_live_readside_writes() {
    Running run(2,16,8,3,multiport_graph());run.workers.start(2);
    auto first=packet(contract(),2,10,1),second=packet(contract(3,3),3,50,7);
    publish(run,1,0,first,2,101);publish(run,1,1,second,3,707);
    graph_core::frames::View invalid;
    require(run.executor.pinned_history_frame({},1,1,invalid)==graph_core::frames::Status::invalid_argument,"empty preparation base cannot borrow a live context");
    auto base=run.executor.pin_preparation_base();require(bool(base),"quiescent owning base after all numeric and projection work drains");
    ColdQuery cold(run.settings);const auto reservation=cold.pool.reserved_bytes();
    const auto before=run.executor.scheduler_diagnostics();const auto revision=run.executor.context()->mutation_revision();
    std::thread worker([&]{cold.read(run.executor,base);});cold.wait_ready();
    for(std::size_t turn=0;turn<8;++turn)unchanged_readside(before,run.executor.scheduler_diagnostics());
    require(run.executor.context()->mutation_revision()==revision,"owner diagnostics and cold facade preserve the pinned state revision");
    cold.release();worker.join();
    require(!cold.timed_out && cold.status[0]==graph_core::frames::Status::ok && cold.status[1]==graph_core::frames::Status::ok,"cold facade and prepared owning pool retention acknowledge exact source ports");
    require(cold.filled==std::array<std::uint64_t,2>{2,3} && cold.ordinal==std::array<std::uint64_t,2>{101,707},"cold perport counters are independent and exact");
    require(cold.frames[0].view().stamp.sequence==1 && cold.frames[1].view().stamp.sequence==7,"cold frame stamps name each requested committed publication");
    neutral_values(cold.frames[0],std::array<float,4>{10,11,12,13},{2,2});
    neutral_values(cold.frames[1],std::array<float,9>{50,51,52,53,54,55,56,57,58},{3,3});
    const auto source_storage=std::get<NumericView>(second.frame.view().payload).storage.data();
    const auto snapshot_storage=std::get<graph_core::frames::NumericView>(cold.frames[1].view().payload).storage.data();
    require(!cold.pool.empty() && source_storage!=snapshot_storage,"cold result owns prepared pool payload instead of retaining the borrowed source view");
    unchanged_readside(before,run.executor.scheduler_diagnostics());base={};dispose(first);dispose(second);
    auto next=packet(contract(3,3),3,90,8,true,1,1);publish(run,1,1,next,3,708);
    graph_core::PreparedExecution candidate;prepare(run,candidate);require(run.executor.apply(std::move(candidate))==Status::ok,"later working context replacement follows cold retention acknowledgement");
    neutral_values(cold.frames[0],std::array<float,4>{10,11,12,13},{2,2});
    neutral_values(cold.frames[1],std::array<float,9>{50,51,52,53,54,55,56,57,58},{3,3});
    require(cold.pool.reserved_bytes()==reservation,"repeated access uses the same prepared cold pool reservation");
    cold.frames={};require(cold.pool.empty(),"owning cold pool credits reclaim after final result acknowledgement");
    reclaimed(run.executor.scheduler_diagnostics());
}
}
int main() {
    multiple_source_ports_keep_geometry_values_counters_and_coordinates();
    selector_query_uses_actual_selected_origin_while_other_writer_runs();
    cadence_alias_never_relabels_latest_origin_as_old_endpoint();
    endpoint_fence_drains_accepted_promises_before_pinning_writers();
    latest_history_does_not_wait_for_pending_ancestors();
    latest_history_busy_writer_leaves_no_fence();
    external_history_owners_reclaim_only_after_runtime_acknowledgement();
    accepted_history_outlives_the_callers_frame_descriptor();
    external_missing_marker_keeps_its_own_port_counters_and_other_port_value();
    local_unavailable_history_uses_selected_marker_geometry();
    disabled_external_history_ports_publish_typed_zero_with_truthful_counts();
    explicit_reset_updates_direct_and_actual_alias_without_reusing_old_mask();
    public_frame_runtime_bridge_preserves_requested_port_publication();
    next_serialized_mutator_releases_loan_and_preserves_cold_copy();
    detached_refresh_preserves_both_source_port_owners_and_current_versions();
    resized_history_record_describes_new_buffer_and_retains_exact_newest_rows();
    compatible_apply_does_not_revalidate_a_stale_cadence_alias();
    nonprimary_history_source_port_is_admitted_and_charged_independently();
    prepared_history_envelope_checks_the_retained_blocks();
    aligned_allocator_history_can_resume_after_refused_oversize_lease();
    compact_projection_does_not_pin_the_history_writer();
    public_missing_history_port_preserves_exact_counters_and_provider_watermark();
    axes_none_history_missing_target_uses_known_zero_or_unknown_unavailable();
    ordinary_numeric_missing_target_keeps_other_port_and_actual_sequence();
    public_missing_invalid_port_rejects_before_any_processing_state_change();
    pinned_cold_facade_retains_exact_ports_without_live_readside_writes();
    std::puts("graph History query provenance/fences source contracts PASS");
}
