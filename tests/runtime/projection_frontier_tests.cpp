#include "projection_frontier_fixture.h"
#include "graph_history_query_fixture.h"

namespace {
using namespace projection_frontier_fixture;
using ProjectionRun=projection_frontier_fixture::Running;
void reverse_copy_completion_has_a_local_publication_frontier() {
    for(const auto first:{frames::Status::ok,frames::Status::exhausted,frames::Status::unavailable}){
        ProjectionRun run;run.observer->first_status=first;run.hold_first();run.feed(0,1,10);run.await_held();
        run.feed(0,2,20);run.await_finished(2);
        require(run.observer->completed==0,"actual second copy finishes/acks while first held, without early same-endpoint publication");
        run.feed(1,3,30);run.until([&]{return run.observer->publications(1)==1;});
        require(run.observer->publications(0)==0,"independent endpoint publishes without breaking first endpoint frontier");
        require(visible(*run.observer,1,3).retained.number(0)==frames::Number{30.f},"independent endpoint carries its exact owned value");
        run.release_first();run.drain();
        require(run.observer->completed==3 && run.observer->publications(0)==2,"success, failed, and unavailable/no-payload outcomes all close the local frontier exactly once");
        require(run.observer->completions[1].sequence==1 && run.observer->completions[2].sequence==2,"same endpoint commits1 then2 despite physical copy finish2 then1");
        require(run.observer->completions[1].result.status==first,"ordered first terminal preserves its own failure/no-payload outcome");
        if(first==frames::Status::ok)require(visible(*run.observer,0,1).retained.number(0)==frames::Number{10.f},"first owning result preserves its own copied payload");
        else require(!run.observer->completions[1].retained,"failed/unavailable frontier terminal contains no fabricated owning payload");
        require(visible(*run.observer,0,2).retained.number(0)==frames::Number{20.f},"second owning result survives producer record reuse while waiting at frontier");
        zero_credits(run);
    }
}
void new_source_lineage_publishes_while_older_copy_becomes_cleanup_only() {
    for(const bool restart:{false,true}){
        ProjectionRun run;run.hold_first();run.feed(0,1,10);run.await_held();
        run.feed(0,2,20,restart?1:2,restart?8:7);run.await_finished(2);
        run.until([&]{return run.observer->publications(0)==1;});
        require(run.observer->completed==1 && run.observer->completions[0].sequence==2,"new producer/generation bypasses older known-stale copy without a global or stale endpoint barrier");
        const auto stamp=visible(*run.observer,0,2).retained.view().stamp;
        require(stamp.producer_epoch==(restart?8u:7u) && stamp.generation==(restart?1u:2u),"owning current publication retains the actual newly accepted producer/generation");
        require(visible(*run.observer,0,2).retained.number(0)==frames::Number{20.f},"new lineage owns the latest value while old copy is still held");
        run.release_first();run.drain();
        require(run.observer->completed==2 && run.observer->publications(0)==1,"late stale copy acknowledges once and adds no payload or unavailable overlay");
        const auto& old=run.observer->completions[1];
        require(old.sequence==1 && old.result.disposition==frames::ProjectionDisposition::Discard && !old.retained,"actual old source provenance yields cleanup without old payload or unavailable publication");
        require(visible(*run.observer,0,2).retained.number(0)==frames::Number{20.f},"late old copy cannot regress the owning latest result");zero_credits(run);
    }
}
void cancellation_advances_ready_frontiers_and_reused_context_tokens_reject() {
    ProjectionRun run;run.hold_first();run.feed(0,1,10);run.await_held();run.feed(0,2,20);run.await_finished(2);
    run.executor.cancel_ready_tasks();run.until([&]{return run.observer->completed==1;});
    require(run.observer->publications(0)==0 && run.observer->completions[0].result.disposition==frames::ProjectionDisposition::Discard,"already acked reorder result cancels without publishing an unavailable marker");
    run.release_first();run.drain();
    require(run.observer->completed==2 && run.observer->publications(0)==0,"running cancellation produces one cleanup acknowledgement for each accepted projection");zero_credits(run);
    const auto old=run.observer->first_token;
    run.prepare();run.observer->obsolete_token=old;run.observer->probe_aba=true;
    run.feed(0,1,50,2);run.drain();
    require(run.observer->aba_rejected && run.observer->publications(0)==1,"prior-context token is rejected even when slot/index/invocation values are reused");
    require(visible(*run.observer,0,1).retained.number(0)==frames::Number{50.f},"reclaimed frontier and observer credits serve the new context");zero_credits(run);
}
void held_unavailable_history_projection_borrows_no_writer_buffers() {
    namespace history=graph_history_query_fixture;
    ProjectionRun run(history::multiport_graph());
    run.observer->observe_history_sink=true;run.observer->held_sequence=2;
    const auto contract=history::contract();
    const auto feed=[&](const history::Packet& packet,std::uint64_t filled,std::uint64_t ordinal){
        require(run.executor.process_numeric_owned_ports(1,0,packet.frame,{1,1},{},ordinal,packet.arena,filled)==Status::ok,
            "accept owning History on the same source port");
    };
    feed(history::packet(contract,2,10,1),2,101);run.drain();
    run.hold_first();feed(history::packet(contract,0,0,2,false),2,101);run.await_held();
    feed(history::packet(contract,3,90,3),3,102);run.await_finished(3);
    require(run.observer->accepted==3 && run.observer->completed==1 && run.observer->history_markers==1,
        "next same-lineage History writer and copy finish while the unavailable marker holds its endpoint frontier");
    run.release_first();run.drain();
    require(run.observer->completed==3 && run.observer->completions[1].sequence==2 && run.observer->completions[2].sequence==3,
        "each accepted projection completes exactly once in endpoint order");
    const auto marker=visible(*run.observer,0,2).retained.view();
    require(!marker.stamp.available && marker.stamp.sequence==2 && marker.stamp.source_sequence==2,
        "late completion still owns the original unavailable stamp");
    const auto& latest=visible(*run.observer,0,3).retained;
    require(latest.number(0,2,0)==frames::Number{94.f} && latest.view().stamp.producer_epoch==71,
        "same-lineage writer publishes its exact newest row");
    const auto& observer=*run.observer;
    require(observer.terminal_count==3,"one terminal callback per admitted root");
    auto terminals=std::span(observer.terminals).first(3);
    require(std::ranges::all_of(terminals,[](const auto& event){return event.status==frames::Status::ok;}),
        "each admitted root terminates successfully");
    std::array tickets{terminals[0].ticket,terminals[1].ticket,terminals[2].ticket};
    std::ranges::sort(tickets);
    require(tickets[0]!=0 && tickets[0]+1==tickets[1] && tickets[1]+1==tickets[2],"the three root tickets each terminate once");
    zero_credits(run);
}
}
int main() {
    reverse_copy_completion_has_a_local_publication_frontier();
    new_source_lineage_publishes_while_older_copy_becomes_cleanup_only();
    cancellation_advances_ready_frontiers_and_reused_context_tokens_reject();
    held_unavailable_history_projection_borrows_no_writer_buffers();
}
