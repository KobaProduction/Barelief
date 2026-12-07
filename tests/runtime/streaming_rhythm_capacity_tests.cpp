#include "../support/streaming_rhythm_capacity_fixture.h"
#include "../support/test_aligned_allocation.h"
#include <apps/rhythm_replay/src/streaming_capacity.h>
#include <libs/dataflow_runtime/src/runtime_internal.h>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <new>
#include <semaphore>
#include <thread>
#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>

namespace {std::atomic_bool count_allocations=false;std::atomic_size_t allocations=0;}
void* operator new(std::size_t size) {
    if(count_allocations.load(std::memory_order_relaxed))allocations.fetch_add(1,std::memory_order_relaxed);
    if(auto* value=std::malloc(size?size:1))return value;std::abort();
}
void* operator new[](std::size_t size){return ::operator new(size);}
void operator delete(void* value) noexcept {std::free(value);}
void operator delete(void* value,std::size_t) noexcept {std::free(value);}
void operator delete[](void* value) noexcept {std::free(value);}
void operator delete[](void* value,std::size_t) noexcept {std::free(value);}
void* operator new(std::size_t size,std::align_val_t alignment) {
    if(count_allocations.load(std::memory_order_relaxed))allocations.fetch_add(1,std::memory_order_relaxed);
    if(auto* value=test_allocation::allocate_aligned(size,std::size_t(alignment)))return value;std::abort();
}
void* operator new[](std::size_t size,std::align_val_t alignment){return ::operator new(size,alignment);}
void operator delete(void* value,std::align_val_t) noexcept {test_allocation::deallocate_aligned(value);}
void operator delete(void* value,std::size_t,std::align_val_t) noexcept {test_allocation::deallocate_aligned(value);}
void operator delete[](void* value,std::align_val_t) noexcept {test_allocation::deallocate_aligned(value);}
void operator delete[](void* value,std::size_t,std::align_val_t) noexcept {test_allocation::deallocate_aligned(value);}

namespace dataflow_runtime::detail {
// Cold test-only capacity fault. It cannot change the functional ledger/provider.
struct StreamingRhythmTestAccess {
    static void exhaust_last_public_version(RuntimeContext& context,domain::NodeId node) {
        const auto at=index(context.impl_->plan->impl_->nodes,node);assert(at!=absent);
        context.impl_->states[at].history_versions[17]=UINT64_MAX;
    }
};
}
namespace {
using namespace streaming_capacity_test;
void prepare_failure_receiver(rr::detail::StreamingCapacity& sink,rr::detail::StreamingIngressLedger& ledger,
                              const PreparedGraph& plan,domain::NodeId analyzer) {
    assert(ledger.prepare(1,1)==rr::detail::StreamingIngressStatus::Ok);
    assert(sink.prepare(plan,analyzer,0,1));
}
QJsonObject finish_failure_receiver(rr::detail::StreamingCapacity& sink,const rr::detail::StreamingIngressLedger& ledger,
                                   const SchedulerDiagnostics& scheduler) {
    sink.finish(ledger,0,scheduler);
    return sink.report({}, {},ledger,scheduler,0,4096,1).value("run").toObject();
}
bool receiver_has_no_outputs(const rr::detail::StreamingCapacity& sink) {
    if(sink.cohorts())return false;
    return std::all_of(sink.counters().begin(),sink.counters().end(),[](const auto& row){
        return !row.total && !row.available && !row.unavailable && !row.error;
    });
}
StreamingPublicationReceipt typed_no_delivery(domain::NodeId analyzer) {
    StreamingPublicationReceipt value;auto& header=value.header;
    header.prepared_context_generation=1;header.producer_invocation=1;header.analysis_version=1;header.kernel_profile=2;
    header.key_presence_mask=15;header.disposition=StreamingOutcomeDisposition::NoDeliveryMiss;
    header.streaming_reason=r::StreamingReason::VersionOverflow;header.status_code=std::uint32_t(Status::exhausted);
    header.flags=std::uint32_t(StreamingOutcomeFlag::AnalysisAccepted)|std::uint32_t(StreamingOutcomeFlag::NumericRoutingSuppressed)|
        std::uint32_t(StreamingOutcomeFlag::NoPublicationRollback)|std::uint32_t(StreamingOutcomeFlag::ObserverRegistered)|
        std::uint32_t(StreamingOutcomeFlag::ClosureSnapshotSealed)|std::uint32_t(StreamingOutcomeFlag::LivePublicInvalidated);
    value.outer.analyzer_node_id=analyzer;value.outer.identity_mask=31;return value;
}
void unfailed_receiver_completes(const PreparedGraph& plan,domain::NodeId analyzer) {
    rr::detail::StreamingCapacity sink;rr::detail::StreamingIngressLedger ledger;
    prepare_failure_receiver(sink,ledger,plan,analyzer);
    const auto run=finish_failure_receiver(sink,ledger,{});
    assert(sink.complete() && !sink.errors() && receiver_has_no_outputs(sink));
    assert(run.value("complete").toBool() && run.value("outcome_coverage").toBool());
    assert(run.value("streaming_no_delivery_misses").toString()=="0" && run.value("streaming_refused_before_update").toString()=="0");
}
void typed_miss_is_recorded(const PreparedGraph& plan,domain::NodeId analyzer,bool duplicate) {
    rr::detail::StreamingCapacity sink;rr::detail::StreamingIngressLedger ledger;
    prepare_failure_receiver(sink,ledger,plan,analyzer);const auto receipt=typed_no_delivery(analyzer);
    sink.observe_failure(receipt);if(duplicate)sink.observe_failure(receipt);
    SchedulerDiagnostics scheduler;scheduler.streaming_no_delivery=1;
    const auto run=finish_failure_receiver(sink,ledger,scheduler);
    const auto expected=std::uint32_t(rr::detail::CapacityProcessing)|(duplicate?std::uint32_t(rr::detail::CapacityDuplicate):0U);
    assert(!sink.complete() && sink.errors()==expected && receiver_has_no_outputs(sink));
    assert(!run.value("complete").toBool() && run.value("outcome_coverage").toBool());
    assert(run.value("streaming_no_delivery_misses").toString()=="1" && run.value("streaming_refused_before_update").toString()=="0");
}
void invalid_failure_is_rejected(const PreparedGraph& plan,domain::NodeId analyzer,
                                const std::optional<StreamingPublicationReceipt>& receipt) {
    rr::detail::StreamingCapacity sink;rr::detail::StreamingIngressLedger ledger;
    prepare_failure_receiver(sink,ledger,plan,analyzer);sink.observe_failure(receipt);
    const auto run=finish_failure_receiver(sink,ledger,{});
    assert(sink.errors()==(rr::detail::CapacityProcessing|rr::detail::CapacityOutcome) && receiver_has_no_outputs(sink));
    assert(!run.value("complete").toBool() && !run.value("outcome_coverage").toBool());
    assert(run.value("streaming_no_delivery_misses").toString()=="0" && run.value("streaming_refused_before_update").toString()=="0");
}
void typed_refusal_is_distinct(const PreparedGraph& plan,domain::NodeId analyzer) {
    rr::detail::StreamingCapacity sink;rr::detail::StreamingIngressLedger ledger;
    prepare_failure_receiver(sink,ledger,plan,analyzer);auto receipt=typed_no_delivery(analyzer);
    receipt.header.disposition=StreamingOutcomeDisposition::RefusedBeforeUpdate;receipt.header.key_presence_mask=11;receipt.header.analysis_version=0;
    receipt.header.flags=std::uint32_t(StreamingOutcomeFlag::RefusedBeforeUpdate)|std::uint32_t(StreamingOutcomeFlag::NumericRoutingSuppressed)|
        std::uint32_t(StreamingOutcomeFlag::NoPublicationRollback)|std::uint32_t(StreamingOutcomeFlag::ObserverRegistered);
    sink.observe_failure(receipt);SchedulerDiagnostics scheduler;scheduler.streaming_refused=1;
    const auto run=finish_failure_receiver(sink,ledger,scheduler);
    assert(sink.errors()==rr::detail::CapacityProcessing && receiver_has_no_outputs(sink));
    assert(!run.value("complete").toBool() && run.value("outcome_coverage").toBool());
    assert(run.value("streaming_no_delivery_misses").toString()=="0" && run.value("streaming_refused_before_update").toString()=="1");
}
void typed_failure_receiver_unit(const PreparedGraph& plan,domain::NodeId analyzer) {
    // Synthetic public receiver unit; actual accepted NoDelivery is covered by
    // rhythm_runtime_tests::corrected_last_credit_failure_discards_all40_and_preserves_future_raw.
    // Each input uses a fresh prepared sink before finish, never a post-finish observation.
    unfailed_receiver_completes(plan,analyzer);typed_miss_is_recorded(plan,analyzer,false);
    typed_miss_is_recorded(plan,analyzer,true);typed_refusal_is_distinct(plan,analyzer);
    invalid_failure_is_rejected(plan,analyzer,std::nullopt);
    auto invalid=typed_no_delivery(analyzer);invalid.header.prepared_context_generation=2;
    invalid_failure_is_rejected(plan,analyzer,invalid);
    invalid=typed_no_delivery(analyzer);invalid.header.key_presence_mask=11;
    invalid_failure_is_rejected(plan,analyzer,invalid);
}
struct Probe {
    Capture capture;bool fault=false,fail_prepared=false,test_failure_receiver=false;
    std::size_t hot_allocations=0;
    static void prepared(void* raw,const PreparedGraph& plan,RuntimeContext& context) {
        auto& self=*static_cast<Probe*>(raw);self.capture.prepare(plan,context);
        if(self.test_failure_receiver)typed_failure_receiver_unit(plan,self.capture.analyzer);
        if(self.fault)dataflow_runtime::detail::StreamingRhythmTestAccess::exhaust_last_public_version(context,self.capture.analyzer);
        if(self.fail_prepared)throw std::runtime_error("controlled cold preparation failure");
    }
    static void output(void* raw,const NumericPortFrameView& event) {static_cast<Probe*>(raw)->capture.output(event);}
    static void begin(void*) noexcept {allocations=0;count_allocations=true;}
    static void end(void* raw) noexcept {
        count_allocations=false;static_cast<Probe*>(raw)->hot_allocations=allocations.load();
    }
    rr::detail::StreamingRunHooks hooks(const rr::detail::StreamingClockFixture& clock) {
        return {&clock,prepared,output,begin,end,this};
    }
};
void allocation_observer_positive_control() {
    Probe probe;Probe::begin(&probe);
    auto* scalar=::operator new(1);auto* array=::operator new[](2);
    auto* aligned=::operator new(32,std::align_val_t{32});
    auto* aligned_array=::operator new[](64,std::align_val_t{32});
    Probe::end(&probe);assert(probe.hot_allocations==4);
    ::operator delete(scalar);::operator delete[](array);
    ::operator delete(aligned,std::align_val_t{32});::operator delete[](aligned_array,std::align_val_t{32});
}
rr::Options options(const QString& wav,const QString& out,bool capacity=true) {
    rr::Options value;value.input=wav;value.output_directory=out;value.beat_graph=rr::BeatGraph::StreamingRhythm;
    value.streaming_timing=rr::StreamingTimingMode::CorrectedPaced;value.streaming_capacity=capacity;value.packet_samples=4096;
    value.compute_workers=1;return value;
}
rr::Result controlled(const rr::Options& value,Probe& probe,bool unknown=false) {
    auto owner=std::make_shared<ControlledClock>();owner->unknown=unknown;
    const auto fixture=owner->fixture(owner);const auto hooks=probe.hooks(fixture);
    return rr::detail::run_streaming_for_test(value,hooks);
}
struct HeldReleaseClock {
    std::atomic_uint64_t now_ns=0;
    std::atomic_bool first_complete=false;
    std::binary_semaphore began{0}, finished{0};
    static r::ClockReading sample(const void* raw) noexcept {
        return {static_cast<const HeldReleaseClock*>(raw)->now_ns.load(),1,7,0};
    }
    static void begin(void* raw) noexcept {
        auto& self=*static_cast<HeldReleaseClock*>(raw);
        // Two 4096-sample packet ends are due, while the third is held.
        self.now_ns.store(170666667);self.began.release();
    }
    static void output(void* raw,const NumericPortFrameView& event) noexcept {
        auto& self=*static_cast<HeldReleaseClock*>(raw);
        if(event.identity.port!=19 || self.first_complete.exchange(true))return;
        self.now_ns.store(1000000000);self.finished.release();
    }
    void release_if_stalled() noexcept {
        // This escape uses private test wall time, never an offer timestamp.
        if(began.try_acquire_for(std::chrono::seconds(3)) && !finished.try_acquire_for(std::chrono::seconds(3)))
            now_ns.store(1000000000);
    }
};
QJsonObject paced_with_held_next_release(const rr::Options& value) {
    const auto clock=std::make_shared<HeldReleaseClock>();
    const rr::detail::StreamingClockFixture fixture{{HeldReleaseClock::sample,clock.get(),clock},
        {1,1,1,1,1,0,0,UINT64_MAX,0,0,1,0,0,0,8191}};
    const rr::detail::StreamingRunHooks hooks{&fixture,nullptr,HeldReleaseClock::output,HeldReleaseClock::begin,nullptr,clock.get()};
    std::jthread escape([&]{clock->release_if_stalled();});
    assert(rr::detail::run_streaming_for_test(value,hooks).success);
    return read(value.output_directory+"/streaming-pcm-evidence.json");
}
void assert_same_ingress_windows(const QJsonArray& paced,const QJsonArray& unpaced) {
    assert(paced.size()==unpaced.size());
    for(qsizetype i=0;i<paced.size();++i){
        const auto a=paced[i].toObject(),b=unpaced[i].toObject();
        assert(a["window"]==b["window"] && a["content"]==b["content"]);
        assert(a["feature_dependency"].toObject()["accepted_source_end"]==b["feature_dependency"].toObject()["accepted_source_end"]);
    }
}
void paced_streaming_settles_a_cohort_while_next_packet_remains_held() {
    QTemporaryDir directory;assert(directory.isValid());
    const auto wav=silence(directory.filePath("held-release.wav"),16000);
    const auto paced=paced_with_held_next_release(options(wav,directory.filePath("paced"),false));
    const auto frames=paced["frames"].toArray();
    assert(paced["run"].toObject()["complete"].toBool() && !frames.isEmpty());
    const auto first=frames.first().toObject();const auto publication=first["publication"].toObject();
    assert(first["feature_dependency"].toObject()["accepted_source_end"]=="8192");
    assert(publication["first_accepted_source_frontier_end"]=="8192");
    assert(publication["last_accepted_source_frontier_end"]=="8192");
    auto unpaced=options(wav,directory.filePath("unpaced"),false);unpaced.streaming_timing=rr::StreamingTimingMode::DiagnosticUnpaced;
    assert(rr::run(unpaced).success);
    const auto comparison=read(unpaced.output_directory+"/streaming-pcm-evidence.json");
    assert(comparison["run"].toObject()["complete"].toBool());
    assert_same_ingress_windows(frames,comparison["frames"].toArray());
}
std::uint64_t unused_invocation(const Capture& capture) {
    for(std::uint64_t candidate=1;candidate<=Capture::maximum_cohorts+1;++candidate) {
        bool used=false;
        for(std::size_t first=0;first<capture.used;first+=20)
            used|=capture.rows[first].outcome->header.producer_invocation==candidate;
        if(!used)return candidate;
    }
    assert(false);return 0;
}
void different_cohort_identity_is_equivalent(const Capture& expected,Capture& actual) {
    const auto saved=actual.rows[0].outcome->header.producer_invocation;
    const auto fresh=unused_invocation(actual);assert(fresh && fresh!=saved);
    const auto& row=actual.rows[18];assert(row.port==18 && row.stamp.available && row.count>Capture::invocation_column());
    auto& diagnostic=actual.bits[row.first+Capture::invocation_column()];assert(diagnostic==saved);
    for(std::size_t index=0;index<20;++index)actual.rows[index].outcome->header.producer_invocation=fresh;
    diagnostic=fresh;assert(expected.equals(actual));
    for(std::size_t index=0;index<20;++index)actual.rows[index].outcome->header.producer_invocation=saved;
    diagnostic=saved;assert(expected.equals(actual));
}
void corrupted_receipt_is_not_equivalent(const Capture& expected,Capture& actual) {
    auto& invocation=actual.rows[0].outcome->header.producer_invocation;
    const auto saved=invocation;invocation^=1;
    assert(!expected.equals(actual));invocation=saved;
}
void corrupted_diagnostic_is_not_equivalent(const Capture& expected,Capture& actual) {
    const auto& row=actual.rows[18];assert(row.port==18 && row.stamp.available && row.count>Capture::invocation_column());
    auto& invocation=actual.bits[row.first+Capture::invocation_column()];
    const auto saved=invocation;invocation^=1;
    assert(!expected.equals(actual));invocation=saved;
}
void duplicate_cohort_identity_is_not_equivalent(const Capture& expected,Capture& actual) {
    assert(actual.used>=40);
    const auto saved=actual.rows[20].outcome->header.producer_invocation;
    const auto duplicate=actual.rows[0].outcome->header.producer_invocation;
    const auto& row=actual.rows[38];assert(row.port==18 && row.stamp.available && row.count>Capture::invocation_column());
    auto& diagnostic=actual.bits[row.first+Capture::invocation_column()];
    assert(diagnostic==saved);
    for(std::size_t index=20;index<40;++index)actual.rows[index].outcome->header.producer_invocation=duplicate;
    diagnostic=duplicate;assert(!expected.equals(actual));
    for(std::size_t index=20;index<40;++index)actual.rows[index].outcome->header.producer_invocation=saved;
    diagnostic=saved;
}
void controlled_all20_parity_and_storage() {
    QTemporaryDir directory;assert(directory.isValid());
    const auto wav=silence(directory.filePath("one.wav"),16000);
    Probe on,off;const auto first=options(wav,directory.filePath("on"),false),second=options(wav,directory.filePath("off"));
    assert(controlled(first,on).success);assert(controlled(second,off).success);
    assert(on.capture.equals(off.capture));assert(off.capture.used%20==0);
    different_cohort_identity_is_equivalent(on.capture,off.capture);
    corrupted_receipt_is_not_equivalent(on.capture,off.capture);
    corrupted_diagnostic_is_not_equivalent(on.capture,off.capture);
    duplicate_cohort_identity_is_not_equivalent(on.capture,off.capture);
    assert(on.capture.equals(off.capture));
    assert(on.capture.preserves_wide_identity() && off.capture.preserves_wide_identity());
    const auto receipt=read(second.output_directory+"/streaming-pcm-capacity.json");
    assert(receipt["run"].toObject().value("complete").toBool());
    assert(!QFile::exists(second.output_directory+"/streaming-pcm-evidence.json"));
    assert(QFile::exists(first.output_directory+"/streaming-pcm-evidence.json"));
    const auto storage=receipt["storage"].toObject();
    assert(!storage["heavy_observer_constructed"].toBool() && storage["heavy_observer_heap_bytes"]=="0");
    assert(storage["functional_ledger_reserved_bytes"].toString().toULongLong()>0);
    // Whole interval interception includes ordinary/array/aligned operator new
    // and workers/decoder as actually executed. It is not malloc/OS/stack proof.
    assert(off.hot_allocations==0);
}
void short_eof_and_unknown_clock() {
    QTemporaryDir directory;assert(directory.isValid());
    const auto short_wav=silence(directory.filePath("short.wav"),1);Probe short_probe;
    const auto short_options=options(short_wav,directory.filePath("short"));
    assert(controlled(short_options,short_probe).success);
    const auto short_run=read(short_options.output_directory+"/streaming-pcm-capacity.json").value("run").toObject();
    assert(short_run["complete_analyzer_cohorts"]=="0" && short_probe.capture.used==0);
    const auto wav=silence(directory.filePath("unknown.wav"),16000);Probe unknown;
    const auto value=options(wav,directory.filePath("unknown"));
    assert(controlled(value,unknown,true).success);
    assert(unknown.capture.used>0);
    for(std::size_t index=0;index<unknown.capture.used;++index) {
        const auto& row=unknown.capture.rows[index];assert(row.status==Status::unavailable && !row.stamp.available);
    }
}
void no_delivery_and_partial_are_not_empty_success() {
    QTemporaryDir directory;assert(directory.isValid());
    const auto wav=silence(directory.filePath("fault.wav"),16000);Probe fault;fault.fault=true;fault.test_failure_receiver=true;
    const auto value=options(wav,directory.filePath("fault"));
    assert(!controlled(value,fault).success);
    const auto run=read(value.output_directory+"/streaming-pcm-capacity.json").value("run").toObject();
    // This actual Session fault is cold: ownership preflight refuses before analysis.
    assert(!run["complete"].toBool() && run["streaming_refused_before_update"].toString().toULongLong()>0);
    assert(run["streaming_no_delivery_misses"].toString()=="0" && run["outcome_coverage"].toBool());
    assert(fault.capture.used==0);
    Probe partial;partial.fail_prepared=true;const auto second=options(wav,directory.filePath("partial"));
    assert(!controlled(second,partial).success);
    assert(!read(second.output_directory+"/streaming-pcm-capacity.json").value("run").toObject().value("complete").toBool());
}
void capacity_refuses_wrong_composition_before_processing() {
    QTemporaryDir directory;assert(directory.isValid());const auto wav=silence(directory.filePath("input.wav"),1);
    auto value=options(wav,directory.filePath("wrong"));value.streaming_timing=rr::StreamingTimingMode::DiagnosticUnpaced;
    assert(!rr::run(value).success);assert(!QFile::exists(value.output_directory+"/graph.json"));
    value.streaming_timing=rr::StreamingTimingMode::CorrectedPaced;value.runtime_stats=true;
    assert(!rr::run(value).success);value.runtime_stats=false;value.beat_graph=rr::BeatGraph::Replay;
    assert(!rr::run(value).success);
}
void overflow_is_latched_before_count_wrap() {
    rr::detail::StreamingCapacity sink;sink.emitted_target_samples(UINT64_MAX);sink.emitted_target_samples(1);
    assert(sink.errors()&rr::detail::CapacityOverflow);
}
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    allocation_observer_positive_control();
    paced_streaming_settles_a_cohort_while_next_packet_remains_held();
    controlled_all20_parity_and_storage();short_eof_and_unknown_clock();
    no_delivery_and_partial_are_not_empty_success();capacity_refuses_wrong_composition_before_processing();
    overflow_is_latched_before_count_wrap();
}
