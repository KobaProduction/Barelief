#include "../support/streaming_rhythm_evidence_fixture.h"
#include "../support/test_aligned_allocation.h"
#include "graph_scheduler_fixture.h"
#include <core_app/numeric_streaming_rhythm.h>
#include <core_app/numeric_default_graph.h>
#include <rhythm_replay/window_timing.h>
#include <apps/rhythm_replay/src/streaming_ingress_ledger.h>
#include <apps/rhythm_replay/src/streaming_pcm_cohort.h>
#include <apps/rhythm_replay/src/streaming_pcm_evidence.h>
#include <apps/rhythm_replay/src/streaming_pcm_evidence_state.h>
#include <apps/rhythm_replay/src/streaming_timing_adapter.h>
#include <apps/rhythm_replay/src/streaming_energy_policy.h>
#include <dsp_graph_adapters/profile.h>
#include <dataflow_runtime/pcm_packet_queue.h>
#include <libs/dataflow_runtime/src/streaming_pcm_energy.h>
#include <libs/dataflow_runtime/src/streaming_alternate_grid.h>
#include <libs/dataflow_runtime/src/streaming_selected_tempo.h>
#include <libs/dsp_kernels/src/rhythm/state.h>
#include <speex_backend.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <source_location>
#include <stdexcept>
#include <string>
#include <utility>
#include <QJsonArray>
#ifdef near
#undef near
#endif

namespace {std::atomic_size_t allocations=0;}
void* operator new(std::size_t size) {
    ++allocations;
    if(auto* pointer=std::malloc(size?size:1))return pointer;
    std::abort();
}
void operator delete(void* pointer) noexcept {std::free(pointer);}
void operator delete(void* pointer,std::size_t) noexcept {std::free(pointer);}
void* operator new(std::size_t size,std::align_val_t alignment) {
    ++allocations;
    if(auto* pointer=test_allocation::allocate_aligned(size,std::size_t(alignment)))return pointer;
    std::abort();
}
void operator delete(void* pointer,std::align_val_t) noexcept {
    test_allocation::deallocate_aligned(pointer);
}
void operator delete(void* pointer,std::size_t,std::align_val_t alignment) noexcept {
    ::operator delete(pointer,alignment);
}
namespace {
using namespace signal_contracts;
using namespace rhythm_replay;
using namespace rhythm_replay::detail;
namespace fixture=streaming_rhythm_test;
std::size_t allocation_count() noexcept {return allocations.load(std::memory_order_relaxed);}
void check(bool condition,const char* message,
           const std::source_location where=std::source_location::current()) {
    if(condition)return;
    std::fprintf(stderr,"native rhythm evidence line %u: %s\n",where.line(),message);
    std::exit(1);
}
void near(double actual,double expected) {
    const auto tolerance=8*std::numeric_limits<double>::epsilon()*std::max(1.,std::abs(expected));
    check(std::isfinite(actual) && std::abs(actual-expected)<=tolerance,"literal timing oracle within eight Float64 epsilons");
}
void timing_values(const WindowContentTiming& value,const std::array<double,3>& expected) {
    check(value.available() && value.status==WindowTimingStatus::Available,"valid explicit interval has content coordinates");
    near(value.start_s,expected[0]);near(value.center_s,expected[1]);near(value.end_s,expected[2]);
}
void literal_streaming_window_timing() {
    const auto before=allocation_count();
    timing_values(window_content_time(fixture::window(),36000),fixture::first_window);
    timing_values(window_content_time(fixture::window(600),36000),fixture::second_window);
    check(allocation_count()==before,"window mapping performs no C++ allocations");
}
void legacy_and_interval_conventions_stay_distinct() {
    const auto stamp=fixture::window(8,4,{1,8});
    timing_values(window_content_time(stamp,8),{.875,1.125,1.375});
    const WindowTimingConvention legacy{WindowCenter::FirstLastSamples,WindowEnd::LastSample,false};
    timing_values(window_content_time(stamp,8,legacy),{1.,1.1875,1.375});
    auto dependent=stamp;dependent.frequency_dependent_latency=true;
    check(window_content_time(dependent,8).status==WindowTimingStatus::FrequencyDependentLatency,
        "frequency-dependent latency cannot certify scalar-corrected coordinates");
    timing_values(window_content_time(dependent,8,legacy),{1.,1.1875,1.375});
}
void malformed_window_timing_is_unavailable() {
    auto stamp=fixture::window();stamp.has_sample_interval=false;
    check(window_content_time(stamp,36000).status==WindowTimingStatus::MissingInterval,"missing interval is explicit");
    stamp=fixture::window();stamp.sample_begin=-1;
    check(window_content_time(stamp,36000).status==WindowTimingStatus::InvalidInterval,"negative target sample begin refuses");
    stamp=fixture::window();stamp.sample_count=0;
    check(window_content_time(stamp,36000).status==WindowTimingStatus::InvalidInterval,"zero window count refuses");
    stamp=fixture::window(std::numeric_limits<std::int64_t>::max(),UINT64_MAX);
    check(window_content_time(stamp,36000).status==WindowTimingStatus::InvalidInterval,"sample end overflow refuses");
    stamp=fixture::window();stamp.latency_seconds.denominator=0;
    check(window_content_time(stamp,36000).status==WindowTimingStatus::InvalidInterval,"invalid nominal-delay rational refuses");
    check(window_content_time(fixture::window(),0).status==WindowTimingStatus::InvalidInterval,"explicit zero Fs refuses");
}
void ledger_exact_identity_gap_frontier_and_storage() {
    StreamingIngressLedger ledger;
    check(ledger.prepare(2,1)==StreamingIngressStatus::Ok,"prepare one bounded context ledger");
    check(ledger.capacity()==2 && ledger.reserved_bytes()>=2*sizeof(StreamingIngressRecord) &&
        sizeof(StreamingIngressRecord)<=32,"report real ledger reservation and fixed record bound");
    const auto before=allocation_count();
    check(ledger.accept(1,UINT64_C(9007199254740993),100,10,0)==StreamingIngressStatus::Ok,"exact large ticket and real zero offer clock");
    const auto first=ledger.find(1,UINT64_C(9007199254740993));
    check(first && first->ticket==UINT64_C(9007199254740993) &&
        first->accepted_source_end==110 && first->offer_monotonic_ns==0,"own exact receipt survives lookup");
    check(ledger.accept(1,UINT64_MAX,200,3,UINT64_MAX)==StreamingIngressStatus::Ok,"second accepted interval after an explicit source gap");
    check(ledger.accepted_samples()==13 && ledger.source_frontier_end()==203 && ledger.active()==2,
        "accepted count sum is distinct from exclusive source frontier");
    check(ledger.accept(1,9,203,1,1)==StreamingIngressStatus::Exhausted,"exhaustion refuses instead of truncating ledger");
    check(ledger.accepted_samples()==13 && ledger.source_frontier_end()==203 && ledger.active()==2,
        "refused offer changes neither accepted count nor source frontier");
    check(allocation_count()==before,"accept/find/refusal do not allocate after cold preparation");
}
void ledger_terminal_and_slot_reuse_are_context_bound() {
    StreamingIngressLedger ledger;
    check(ledger.prepare(2,1)==StreamingIngressStatus::Ok,"prepare ledger for terminal cases");
    check(ledger.accept(1,11,0,10,100)==StreamingIngressStatus::Ok,"accept first root");
    const auto before=allocation_count();
    check(ledger.accept(1,11,10,10,200)==StreamingIngressStatus::DuplicateTicket,"duplicate accepted ticket refuses");
    check(ledger.terminal(2,11)==StreamingIngressStatus::ContextMismatch,"old or foreign context cannot release current root");
    check(ledger.terminal(1,99)==StreamingIngressStatus::UnknownTicket,"unknown terminal cannot release current root");
    check(ledger.active()==1 && ledger.find(1,11).has_value(),"invalid terminals leave accepted receipt resident");
    check(ledger.terminal(1,11)==StreamingIngressStatus::Ok,"aggregated terminal releases its exact root");
    check(ledger.terminal(1,11)==StreamingIngressStatus::UnknownTicket,"duplicate terminal releases no slot");
    check(ledger.accept(1,12,100,7,300)==StreamingIngressStatus::Ok,"released slot is reusable for a new root");
    const auto replacement=ledger.find(1,12);
    check(replacement && replacement->ticket==12 && replacement->accepted_source_end==107 &&
        replacement->offer_monotonic_ns==300 && !ledger.find(1,11),"slot reuse replaces every old receipt field");
    check(allocation_count()==before,"terminal and slot reuse do not allocate");
    check(ledger.prepare(2,2)==StreamingIngressStatus::ActiveContext,"replacement refuses while accepted descendants remain");
    check(ledger.terminal(1,12)==StreamingIngressStatus::Ok && ledger.active()==0,"drain releases final accepted root");
    check(ledger.prepare(2,2)==StreamingIngressStatus::Ok,"next context begins only after complete drain");
    check(ledger.accept(2,11,0,4,0)==StreamingIngressStatus::Ok,"ticket may repeat in a new prepared context");
    check(ledger.terminal(1,11)==StreamingIngressStatus::ContextMismatch && ledger.active()==1,
        "late old-context terminal cannot release a reused ticket in the current context");
    check(ledger.terminal(2,11)==StreamingIngressStatus::Ok && ledger.active()==0,"current context drains completely");
}
void malformed_ingress_is_atomic() {
    StreamingIngressLedger ledger;
    check(ledger.prepare(2,1)==StreamingIngressStatus::Ok,"prepare interval refusal ledger");
    const auto before=allocation_count();
    check(ledger.accept(1,1,-1,1,0)==StreamingIngressStatus::InvalidInterval,"negative native source begin refuses");
    check(ledger.accept(1,1,std::numeric_limits<std::int64_t>::max(),UINT64_MAX,0)!=StreamingIngressStatus::Ok,
        "native source end overflow refuses before frontier advance");
    check(ledger.accept(1,0,0,1,0)!=StreamingIngressStatus::Ok,"reserved runtime ticket zero refuses");
    check(ledger.accept(2,1,0,1,0)==StreamingIngressStatus::ContextMismatch,"wrong context cannot accept a root");
    check(ledger.active()==0 && ledger.accepted_samples()==0 && ledger.source_frontier_end()==0,
        "malformed input preserves the empty ledger and counters");
    check(allocation_count()==before,"malformed ingress does not allocate");
}
void ledger_generation_cannot_wrap() {
    StreamingIngressLedger ledger;
    check(ledger.prepare(1,UINT64_MAX)==StreamingIngressStatus::Ok,"initial explicit maximum generation is representable");
    check(ledger.prepare(1,0)==StreamingIngressStatus::GenerationOverflow,"next prepared context cannot wrap to generation zero");
    check(ledger.context_generation()==UINT64_MAX && ledger.active()==0,"overflow refusal preserves prior empty generation");
}
void fixture_check(bool condition,const char* message) {check(condition,message);}
void observe_noalloc(StreamingPcmEvidence& evidence,const dataflow_runtime::NumericPortFrameView& event,
                     const StreamingPublicationReceipt& receipt) {
    const auto before=allocation_count();
    evidence.observe(event,receipt);
    check(allocation_count()==before,"callback copy/cohort/fingerprint uses only prepared C++ storage");
}
struct CohortFixture {
    fixture::Projection projection{fixture_check};
    StreamingPcmEvidence evidence;
    StreamingEvidenceSettings settings;
    static constexpr std::uint64_t ticket=UINT64_C(9007199254740993);
    explicit CohortFixture(std::size_t capacity=1456,std::uint64_t context=1,unsigned kind=1,
        std::optional<dsp_kernels::rhythm::TimingPolicy> policy={},dsp_kernels::rhythm::ClockSource receiver_clock={}) {
        settings.prepared_context_generation=context;settings.source_clock_epoch=1;
        settings.intended_source_samples=6400;settings.analyzer=42;
        settings.ingress_capacity=1;settings.frame_capacity=capacity;settings.source_clock_domain="fixture-source";
        settings.timing_kind=kind;settings.timing_policy=std::move(policy);
        settings.receiver_clock=std::move(receiver_clock);
        check(evidence.prepare(settings),"cold prepare fixed app observer storage");
        check(evidence.accepted(context,ticket,0,6400,0)==StreamingIngressStatus::Ok,"bind exact accepted trigger receipt before callbacks");
    }
    void observe(std::size_t index,const FrameStamp& stamp,std::uint64_t invocation,
                 std::optional<std::uint64_t> time) {
        const auto event=projection.event(index,stamp);
        const StreamingPublicationReceipt receipt{settings.prepared_context_generation,ticket,invocation,time};
        observe_noalloc(evidence,event,receipt);
    }
    void send(const dsp_kernels::rhythm::Output& output,const std::array<std::size_t,8>& order,
              FrameStamp stamp=fixture::window(),std::uint64_t invocation=UINT64_MAX-1) {
        const auto before=allocation_count();
        check(projection.project(output)==Status::ok,"prepare actual product-codec payload for observer unit boundary");
        for(std::size_t at=0;at<order.size();++at)observe(order[at],stamp,invocation,UINT64_MAX-7+at);
        check(allocation_count()==before,"projection and complete cohort consume only prepared storage");
    }
    QJsonObject finish(std::uint64_t emitted=4096) {
        evidence.emitted_target_samples(emitted);
        check(evidence.terminal(settings.prepared_context_generation,
            {ticket,{4,1},Status::ok,dataflow_runtime::NumericTerminal::Succeeded})==StreamingIngressStatus::Ok,
            "release exact accepted root on aggregate terminal");
        evidence.finish();
        return evidence.report({QString(64,'a'),QString(64,'b'),QString(64,'c'),"controlled-unit-monotonic-clock"});
    }
};
constexpr std::array<std::size_t,8> forward_ports{0,1,2,3,4,5,6,7};
constexpr std::array<std::size_t,8> permuted_ports{7,2,5,0,3,6,1,4};
QJsonObject first_frame(const QJsonObject& report) {
    const auto frames=report.value("frames").toArray();
    check(!frames.isEmpty(),"cold report contains the actual accepted cohort");
    return frames.at(0).toObject();
}
QString fingerprint(const QJsonObject& report) {
    return first_frame(report).value("projection").toObject().value("payload_fingerprint_sha256").toString();
}
void cohort_exact_receipts_and_prepared_reserve() {
    CohortFixture fixture(1456,UINT64_C(9007199254740995));
    fixture.send(streaming_rhythm_test::cohort_output(),forward_ports);
    const auto report=fixture.finish();
    check(fixture.evidence.complete(),"complete owning cohort and final drain certify evidence completeness");
    const auto frame=first_frame(report);
    check(report.value("identity").toObject().value("workers").isNull() &&
        report.value("identity").toObject().value("packet_samples").isNull(),
        "unrecorded execution context never invents current CLI worker/packet defaults");
    StreamingEvidenceIdentity actual{QString(64,'a'),QString(64,'b'),QString(64,'c')};
    actual.workers=2;actual.packet_samples=97;
    const auto actual_identity=fixture.evidence.report(actual).value("identity").toObject();
    check(actual_identity.value("workers").toInt()==2 && actual_identity.value("packet_samples").toInt()==97,
        "cold report preserves explicitly supplied nondefault execution context");
    const auto key=frame.value("key").toObject();
    check(key.value("availability").toString()=="available" && key.value("reason").isNull(),
        "known producing invocation certifies complete key availability");
    check(key.value("prepared_context_generation").toString()=="9007199254740995" &&
        key.value("producer_invocation").toString()=="18446744073709551614","serializer preserves exact context and producing invocation");
    const auto dependency=frame.value("feature_dependency").toObject();
    check(dependency.value("ingress_ticket").toString()=="9007199254740993" &&
        dependency.value("offer_monotonic_ns").toString()=="0","large trigger identity differs from valid zero offer clock");
    const auto publication=frame.value("publication").toObject();
    check(publication.value("first_selected_callback_ns").toString()=="18446744073709551608" &&
        publication.value("last_selected_callback_ns").toString()=="18446744073709551615","first/last callback clocks stay exact");
    const auto storage=report.value("storage").toObject();
    const auto bytes=storage.value("frame_record_bytes").toInteger();
    check(bytes>0 && bytes<=512 && storage.value("frame_capacity").toInteger()==1456 &&
        storage.value("frame_reserved_bytes").toInteger()==1456*bytes,"actual record reservation includes top1/event/fingerprint under the fixed bound");
    check(storage.value("cohort_numeric_capacity_bytes").toInteger()==23624 &&
        storage.value("parity_schema").toString()=="rhythm-projection-parity.v2","prepared schema2 payload scratch and named parity schema");
    const auto timing_bytes=storage.value("timing_frame_record_bytes").toInteger();
    check(timing_bytes>0 && timing_bytes<=320 && storage.value("timing_frame_capacity").toInteger()==1456 &&
        storage.value("timing_frame_reserved_bytes").toInteger()==1456*timing_bytes,"schema2 supplemental trace is separately bounded and charged");
    const auto decision_bytes=storage.value("decision_frame_record_bytes").toInteger();
    check(decision_bytes==478*8 && storage.value("decision_frame_capacity").toInteger()==1456 &&
        storage.value("decision_frame_reserved_bytes").toInteger()==1456*decision_bytes,
        "published decision copies, Grid/TempoDynamics, forecast and refinement use their own bounded, paid array");
    check(frame.value("acoustic_event").toObject().value("sequence").toString()=="9007199254740993",
        "retained acoustic event identity never passes through Double");
}
void check_disjoint_observer_storage(const QJsonObject& report,const StreamingPcmEvidence& observer,
                                    std::size_t domain_bytes) {
    const auto storage=report.value("storage").toObject();
    const auto owner=storage.value("observer_owner_object_bytes").toInteger();
    const auto impl=storage.value("observer_impl_object_bytes").toInteger();
    const auto frames=storage.value("frame_reserved_bytes").toInteger();
    const auto ingress=storage.value("ingress_reserved_bytes").toInteger();
    const auto timing=storage.value("timing_frame_reserved_bytes").toInteger(),failures=storage.value("failure_outcome_reserved_bytes").toInteger();
    const auto decisions=storage.value("decision_frame_reserved_bytes").toInteger();
    const auto cohort=storage.value("cohort_numeric_capacity_bytes").toInteger()+
        storage.value("cohort_metadata_reserved_bytes").toInteger();
    check(owner==qint64(sizeof(StreamingPcmEvidence)) && impl>=cohort && cohort>0,
        "public observer size is independent and cohort payload/metadata is a contained Impl breakdown");
    check(storage.value("observer_known_object_and_arrays_bytes").toInteger()==owner+impl+frames+timing+decisions+failures+ingress,
        "known ownership is additive across disjoint objects/arrays and never charges contained cohort twice");
    check(storage.value("ingress_record_bytes").toInteger()==qint64(sizeof(StreamingIngressRecord)) &&
        ingress==qint64(observer.ledger().reserved_bytes()),"separate owning ledger array reserve is charged exactly once");
    check(storage.value("settings_source_domain_capacity").toInteger()>=qint64(domain_bytes),
        "string capacity is retained as a diagnostic, not inferred extra heap/SBO ownership");
    for(const auto* name:{"settings_source_domain_extra_heap_bytes","opaque_hash_backend_bytes",
                         "allocator_overhead_bytes","stack_peak_bytes"})
        check(storage.value(name).isNull(),"string heap, backend, allocator and stack unknowns must remain explicit null");
    check(storage.value("complete_process_ram").isBool() && !storage.value("complete_process_ram").toBool() &&
        !storage.value("accounting_scope").toString().isEmpty(),"known observer accounting is explicitly scoped, never complete process RAM");
}
void observer_objects_arrays_and_contained_cohort_are_not_double_charged() {
    for(const auto length:{1u,128u}) {
        StreamingPcmEvidence observer;
        StreamingEvidenceSettings settings;
        settings.analyzer=42;settings.ingress_capacity=2;settings.frame_capacity=1;
        settings.source_clock_domain=std::string(length,'d');
        check(observer.prepare(settings),"prepare short/long domain ownership cases without assuming a string SBO implementation");
        observer.finish();
        const auto report=observer.report({QString(64,'a'),QString(64,'b'),QString(64,'c'),"controlled-unit-monotonic-clock"});
        check_disjoint_observer_storage(report,observer,length);
    }
}
void full_payload_fingerprint_detects_hidden_changes_and_ignores_arrival_order() {
    auto output=fixture::cohort_output();
    CohortFixture baseline;
    baseline.send(output,forward_ports);
    const auto original=baseline.finish();
    check(fingerprint(original)==QString::fromLatin1(fixture::cohort_fingerprint.data(),
        qsizetype(fixture::cohort_fingerprint.size())),"complete payload matches independent canonical-byte SHA256 oracle");
    CohortFixture reordered;
    reordered.send(output,permuted_ports);
    const auto reordered_report=reordered.finish();
    check(fingerprint(original)==fingerprint(reordered_report),"canonical port order is independent of callback arrival order");
    output.candidates[1].acf=.625f;
    CohortFixture changed;
    changed.send(output,forward_ports);
    const auto changed_report=changed.finish();
    check(first_frame(original).value("top1")==first_frame(changed_report).value("top1") &&
        first_frame(original).value("acoustic_event")==first_frame(changed_report).value("acoustic_event"),
        "negative fingerprint fixture changes no retained top1/event summary");
    check(fingerprint(original)!=fingerprint(changed_report),
        "non-retained alternative payload must alter the complete eight-port fingerprint");
}
void completed_cohort_owns_values_before_borrowed_storage_changes() {
    CohortFixture copied;
    copied.send(fixture::cohort_output(),forward_ports);
    copied.projection.storage.fill(std::byte{0x7f});
    const auto report=copied.finish();
    check(fingerprint(report)==QString::fromLatin1(fixture::cohort_fingerprint.data(),
        qsizetype(fixture::cohort_fingerprint.size())),"digest belongs to callback-time payload, not a later borrowed view");
    const auto frame=first_frame(report);
    check(frame.value("top1").toObject().value("bpm").toDouble()==120 &&
        frame.value("acoustic_event").toObject().value("sequence").toString()=="9007199254740993",
        "retained primitive values remain owned after all borrowed payload storage is overwritten");
}
void published_decision_trace_preserves_order_masks_support_and_ownership() {
    namespace r=dsp_kernels::rhythm;
    auto output=fixture::cohort_output();
    output.candidates[0].score=.25f;output.candidates[0].phase_penalty=.0625f;
    output.octave={dsp_kernels::rhythm::Status::Determined,dsp_kernels::rhythm::Reason::None,120.f,0.f,5};
    output.tempo_dynamics={r::Status::Ambiguous,r::Reason::Octave,.375f,0.,.0625,.125,{}};
    CohortFixture copied;copied.send(output,permuted_ports);
    copied.projection.storage.fill(std::byte{0x7f});
    const auto frame=first_frame(copied.finish());
    const auto trace=frame.value("decision_trace").toObject();
    const auto alternatives=trace.value("alternatives").toObject(),octave=trace.value("octave").toObject();
    const auto rows=alternatives.value("rows").toArray();
    check(alternatives.value("port").toInt()==13 && alternatives.value("availability")=="available" && rows.size()==2,
        "actual port13 row count survives borrowed-storage overwrite and permuted callbacks");
    check(alternatives.value("columns").toArray()==QJsonArray{"mask","bpm","period_s","raw_score","ioi_support","acf_support","phase_support","phase_penalty","t_obs"},
        "trace column IDs are the existing public contract");
    check(rows.at(0).toArray()==QJsonArray{1,120,.5,.25,.5,.25,.125,.0625,0} &&
        rows.at(1).toArray()==QJsonArray{0,80,.75,.5,.25,.125,0,0,0},
        "all Float64 support values and witness masks are retained without score sorting or timestamp substitution");
    check(frame.value("top1").toObject().value("bpm").toDouble()==120 &&
        frame.value("top1").toObject().value("raw_score").toDouble()==.25,
        "the first published candidate remains primary even when the second raw score is greater");
    check(octave.value("port").toInt()==19 && octave.value("values").toArray()==QJsonArray{3,2,0,120,0,5} &&
        octave.value("chosen_bpm").toDouble()==120 && octave.value("gap").isDouble() && octave.value("gap").toDouble()==0,
        "actual chosen candidate and present zero gap preserve the public Octave mask");
    const auto dynamics=trace.value("tempo_dynamics").toObject();
    check(dynamics.value("port").toInt()==12 && dynamics.value("row").toInt()==3 && dynamics.value("availability")=="available",
        "TempoDynamics belongs to the available P12 estimate row");
    const auto values=dynamics.value("values").toArray();
    check(values.size()==21 && values.at(0).toInt()==15 && values.at(1).toInt()==1 && values.at(2).toInt()==4 &&
        values.at(3).toDouble()==.375 && values.at(4).toDouble()==0 && values.at(5).toDouble()==.0625 && values.at(6).toDouble()==.125,
        "TempoDynamics preserves its own assessment, masked origin and support after borrowed storage is overwritten");
}
void ambiguous_octave_trace_never_invents_a_choice() {
    auto output=fixture::cohort_output();
    output.octave={dsp_kernels::rhythm::Status::Ambiguous,dsp_kernels::rhythm::Reason::NoIndependentAccents,std::nullopt,std::nullopt,0};
    CohortFixture copied;copied.send(output,forward_ports);
    const auto trace=first_frame(copied.finish()).value("decision_trace").toObject();
    const auto octave=trace.value("octave").toObject();
    check(octave.value("values").toArray()==QJsonArray{0,1,9,0,0,0} &&
        octave.value("chosen_bpm").isNull() && octave.value("gap").isNull(),
        "Ambiguous/NoIndependentAccents remains absent choice and gap, distinct from known zero");
}
void state_and_changes_trace_owns_actual_masks_and_episode_order() {
    auto output=fixture::cohort_output();
    output.bpm=120;output.period_s=.5;output.grid_period_s=.5;output.grid_phase_s=0;output.next_beat_s=.5;
    output.raw_support=.75f;output.periodicity=.25f;output.last_acf_t_obs=0;
    output.change={true,false,120,110,.02,.03,.125f,7,4};
    output.previous_episode={true,true,118,120,0,.01,.25f,9,3};
    CohortFixture copied;copied.send(output,permuted_ports);
    copied.projection.storage.fill(std::byte{0x7f});
    const auto frame=first_frame(copied.finish()),trace=frame.value("decision_trace").toObject();
    const auto state=trace.value("state").toObject(),changes=trace.value("changes").toObject();
    check(state.value("port").toInt()==16 && state.value("availability")=="available" &&
        state.value("columns").toArray().size()==26,"State retains the existing26-column public port");
    check(state.value("values").toArray()==QJsonArray{479,120,.5,.5,0,.5,0,.75,.25,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        "known-zero phase/witness and absent future bounds preserve mask/value bytes, without inferring Timely");
    check(changes.value("port").toInt()==17 && changes.value("columns").toArray()==
        QJsonArray{"present","acoustic_only","from_bpm","to_bpm","point_s","confirm_s","spread","group","intervals"},
        "Changes uses existing9-column contract, not generic event timestamps");
    const auto rows=changes.value("rows").toArray();
    check(rows.size()==2 && rows.at(0).toArray()==QJsonArray{1,0,120,110,.02,.03,.125,7,4} &&
        rows.at(1).toArray()==QJsonArray{1,1,118,120,0,.01,.25,9,3},
        "current then previous episode, confirmation and acoustic-only flags survive borrowed overwrite");
    check(frame.value("key").toObject().value("producer_invocation").toString()=="18446744073709551614",
        "all diagnostic ports share the existing exact cohort producing key");
}
void canonical_fingerprint_ignores_padding_and_retired_capacity() {
    CohortFixture padded;
    alignas(double) std::array<std::byte,1536> padded_estimates;
    padded_estimates.fill(std::byte{0x5a});padded.projection.storage.fill(std::byte{0x6b});
    check(padded.projection.project(fixture::cohort_output())==Status::ok,"prepare original contiguous primitive payload");
    const auto original=padded.projection.targets[0].storage;
    for(std::size_t row=0;row<6;++row)
        std::copy_n(original.begin()+std::ptrdiff_t(row*168),168,padded_estimates.begin()+std::ptrdiff_t(row*192));
    padded.projection.planes[0].stride_bytes={192,8};
    padded.projection.targets[0].storage=padded_estimates;
    for(std::size_t index=0;index<8;++index)padded.observe(index,fixture::window(),1,100+index);
    check(fingerprint(padded.finish())==QString::fromLatin1(fixture::cohort_fingerprint.data(),
        qsizetype(fixture::cohort_fingerprint.size())),"canonical logical primitive bits exclude physical strides/padding and retired rows");
}
QJsonObject unavailable_report(const dsp_kernels::rhythm::Output& old_output) {
    CohortFixture unavailable;
    check(unavailable.projection.project(old_output)==Status::ok,"prepare retired payload for unavailable publication case");
    for(const auto index:{1u,2u,3u})unavailable.projection.targets[index].actual[0]=0;
    auto stamp=fixture::window();stamp.available=false;
    for(std::size_t index=0;index<8;++index) {
        auto event=unavailable.projection.event(index,stamp);
        event.status=Status::unavailable;
        observe_noalloc(unavailable.evidence,event,{1,CohortFixture::ticket,1,100+index});
    }
    return unavailable.finish();
}
void unavailable_and_available_empty_are_distinct() {
    auto output=fixture::cohort_output();
    const auto unavailable=unavailable_report(output);
    const auto projection=first_frame(unavailable).value("projection").toObject();
    check(projection.value("complete_port_mask").toInteger()==255 &&
        projection.value("available_port_mask").toInteger()==0,"all unavailable callbacks are observed without claiming available data");
    const auto statuses=projection.value("status_codes").toArray();
    for(const auto status:statuses)
        check(status.toString()=="unavailable","unavailable status is not a successful empty table");
    output.candidates[0].bpm=161;
    check(fingerprint(unavailable)==fingerprint(unavailable_report(output)),
        "unavailable fingerprint never reads different retired payload bytes");
    CohortFixture empty;
    output=dsp_kernels::rhythm::Output{};output.onset_channel_count=1;
    empty.send(output,forward_ports);
    const auto available=empty.finish();
    const auto absent_trace=first_frame(unavailable).value("decision_trace").toObject();
    const auto empty_trace=first_frame(available).value("decision_trace").toObject();
    check(absent_trace.value("alternatives").toObject().value("rows").isNull() &&
        absent_trace.value("octave").toObject().value("values").isNull(),
        "unavailable decision ports expose null payloads rather than retired data or empty-available rows");
    check(absent_trace.value("state").toObject().value("values").isNull() &&
        absent_trace.value("changes").toObject().value("rows").isNull(),
        "unavailable State/Changes do not leak the retained payload or fabricate zero observations");
    check(empty_trace.value("state").toObject().value("values").toArray().size()==26 &&
        empty_trace.value("changes").toObject().value("rows").toArray()==
        QJsonArray{QJsonArray{0,0,0,0,0,0,0,0,0},QJsonArray{0,0,0,0,0,0,0,0,0}},
        "available no-change rows remain actual present=false rows, distinct from unavailable");
    check(empty_trace.value("alternatives").toObject().value("rows").isArray() &&
        empty_trace.value("alternatives").toObject().value("rows").toArray().isEmpty() &&
        empty_trace.value("octave").toObject().value("values").toArray()==QJsonArray{0,0,0,0,0,0},
        "available empty Alternatives and actual unknown Octave values remain distinct from unavailable");
    check(first_frame(available).value("projection").toObject().value("available_port_mask").toInteger()==255 &&
        fingerprint(available)!=fingerprint(unavailable),"available-empty cohort remains distinct from unavailable output");
}
void incomplete_repeated_and_mismatched_cohorts_are_not_complete() {
    CohortFixture incomplete;
    check(incomplete.projection.project(fixture::cohort_output())==Status::ok,"seed active cohort payload");
    for(std::size_t index=0;index<7;++index)incomplete.observe(index,fixture::window(),1,100+index);
    auto next=fixture::window(600);next.sequence=6;
    incomplete.send(fixture::cohort_output(),forward_ports,next,2);
    const auto incomplete_report=incomplete.finish(4696);
    check(!incomplete.evidence.complete() && !incomplete_report.value("run").toObject().value("incomplete_reasons").toArray().isEmpty(),
        "next invocation exposes incomplete previous cohort rather than silently dropping it");
    CohortFixture repeated;
    check(repeated.projection.project(fixture::cohort_output())==Status::ok,"seed duplicate-port fixture");
    repeated.observe(0,fixture::window(),1,100);
    repeated.observe(0,fixture::window(),1,101);
    for(std::size_t index=1;index<8;++index)repeated.observe(index,fixture::window(),1,102+index);
    repeated.finish();
    check(!repeated.evidence.complete(),"duplicate selected callback cannot certify a cohort");
    CohortFixture mismatch;
    check(mismatch.projection.project(fixture::cohort_output())==Status::ok,"seed stamp-mismatch fixture");
    for(std::size_t index=0;index<8;++index) {
        auto stamp=fixture::window();
        if(index==7)stamp.discontinuity=true;
        mismatch.observe(index,stamp,1,100+index);
    }
    mismatch.finish();
    check(!mismatch.evidence.complete(),"equal port count with different complete FrameStamp identity is incomplete");
}
void reject_changed_last_stamp(const FrameStamp& last) {
    CohortFixture mismatch;
    check(mismatch.projection.project(fixture::cohort_output())==Status::ok,"seed complete-stamp identity case");
    for(std::size_t index=0;index<7;++index)mismatch.observe(index,fixture::window(),1,100+index);
    mismatch.observe(7,last,1,107);
    mismatch.finish();
    check(!mismatch.evidence.complete(),"any selected-port identity/time/interval mismatch prevents complete cohort");
}
void full_stamp_and_clock_are_cohort_identity() {
    for(const auto field:std::array{&FrameStamp::epoch,&FrameStamp::producer_epoch,&FrameStamp::generation,
        &FrameStamp::graph_revision,&FrameStamp::sequence,&FrameStamp::source_sequence,
        &FrameStamp::sample_count,&FrameStamp::latency_samples}) {
        auto stamp=fixture::window();++(stamp.*field);reject_changed_last_stamp(stamp);
    }
    for(const auto field:std::array{&FrameStamp::timestamp_ticks,&FrameStamp::sample_begin}) {
        auto stamp=fixture::window();++(stamp.*field);reject_changed_last_stamp(stamp);
    }
    auto stamp=fixture::window();++stamp.latency_seconds.numerator;reject_changed_last_stamp(stamp);
    stamp=fixture::window();++stamp.latency_seconds.denominator;reject_changed_last_stamp(stamp);
    stamp=fixture::window();stamp.has_sample_interval=false;reject_changed_last_stamp(stamp);
    stamp=fixture::window();stamp.frequency_dependent_latency=true;reject_changed_last_stamp(stamp);
    stamp=fixture::window();stamp.stream_id="other-stream";reject_changed_last_stamp(stamp);
    for(unsigned which=0;which<4;++which) {
        CohortFixture mismatch;
        auto& clock=mismatch.projection.contracts[7].clock;
        if(which==0)clock.domain="other-clock";
        if(which==1)++clock.sample_rate;
        if(which==2)++clock.tick_seconds.numerator;
        if(which==3)++clock.tick_seconds.denominator;
        mismatch.send(fixture::cohort_output(),forward_ports);
        mismatch.finish();
        check(!mismatch.evidence.complete(),"contract clock domain/rational/rate must agree across selected ports");
    }
}
void bounded_record_overflow_and_multievent_do_not_truncate() {
    CohortFixture bounded(1);
    bounded.send(fixture::cohort_output(),forward_ports,fixture::window(),1);
    auto next=fixture::window(600);next.sequence=6;
    auto output=fixture::cohort_output();output.event_count=0;
    bounded.send(output,forward_ports,next,2);
    bounded.finish(4696);
    check(!bounded.evidence.complete() && bounded.evidence.frame_count()<=1,
        "record capacity exhaustion is explicit incompleteness, never unreported truncation/growth");
    CohortFixture multi;
    output=fixture::cohort_output();output.event_count=2;output.events[1]=output.events[0];++output.events[1].sequence;
    multi.send(output,forward_ports);
    const auto report=multi.finish();
    check(!multi.evidence.complete(),"restricted one-channel observer refuses unexpected multiple native events");
    const auto frame=first_frame(report),projection=frame.value("projection").toObject();
    const auto shapes=projection.value("actual_shapes").toArray();
    check(projection.value("event_count").toInteger()==2 && projection.value("candidate_count").toInteger()==2 &&
        shapes.at(2).toArray().at(0).toInteger()==2 && shapes.at(3).toArray().at(0).toInteger()==2,
        "unsupported event shape2 remains count2 in metadata, independently of summary availability");
    const auto event=frame.value("acoustic_event").toObject();
    check(!event.value("present").toBool(),"unexpected multi-event output cannot be truncated to a one-event summary");
    check(event.value("event_coordinate").toString()=="diagnostic_window_start",
        "absent diagnostic event retains its declared coordinate convention");
    for(auto at=event.begin();at!=event.end();++at)
        if(at.key()!="present" && at.key()!="event_coordinate")
            check(at.value().isNull(),"unsupported multi-event summary fields stay absent");
}
void unavailable_content_and_publication_keep_honest_nulls() {
    CohortFixture dependent;
    auto stamp=fixture::window();stamp.frequency_dependent_latency=true;
    dependent.send(fixture::cohort_output(),forward_ports,stamp);
    const auto dependent_report=dependent.finish();
    const auto dependent_frame=first_frame(dependent_report);
    const auto content=dependent_frame.value("content").toObject();
    check(content.value("availability").toString()=="unavailable" &&
        content.value("reason").toString()=="frequency_dependent_latency","corrected content timing is explicitly unavailable");
    check(content.value("start_s").isNull() && content.value("center_s").isNull() &&
        content.value("end_exclusive_s").isNull(),"unavailable corrected coordinates are null, not zero");
    check(dependent_frame.value("window").toObject().value("target_sample_count").toString()=="4096",
        "frequency-dependent correction refusal preserves the raw interval");
    const auto raw=dependent_frame.value("window").toObject();
    check(raw.value("availability").toString()=="available" && raw.value("reason").isNull() &&
        raw.value("target_sample_begin").toString()=="0","valid frequency-dependent interval remains available in the raw time domain");
    check(!dependent.evidence.complete() && !dependent_report.value("run").toObject().value("complete").toBool(),
        "required corrected content loss prevents fixed-profile evidence completeness without invalidating the raw interval");
    CohortFixture missing_clock;
    check(missing_clock.projection.project(fixture::cohort_output())==Status::ok,"seed missing publication clock case");
    for(std::size_t index=0;index<8;++index)missing_clock.observe(index,fixture::window(),1,std::nullopt);
    const auto missing_report=missing_clock.finish();
    const auto publication=first_frame(missing_report).value("publication").toObject();
    check(!missing_clock.evidence.complete() && publication.value("availability").toString()=="unavailable" &&
        publication.value("reason").toString()=="missing_publication_clock","missing required callback clocks prevent evidence completeness");
    check(publication.value("first_selected_callback_ns").isNull() &&
        publication.value("last_selected_callback_ns").isNull(),"missing nanosecond receipts never serialize as string zero");
}
void raw_interval_and_corrected_content_failures_stay_separate() {
    CohortFixture missing;
    auto stamp=fixture::window();stamp.has_sample_interval=false;
    missing.send(fixture::cohort_output(),forward_ports,stamp);
    const auto missing_report=missing.finish(),missing_frame=first_frame(missing_report);
    const auto raw=missing_frame.value("window").toObject(),content=missing_frame.value("content").toObject();
    check(!missing.evidence.complete() && raw.value("availability").toString()=="unavailable" &&
        raw.value("reason").toString()=="missing_interval","absent raw interval is explicitly unavailable and incomplete");
    check(raw.value("target_sample_begin").isNull() && raw.value("target_sample_count").isNull(),
        "missing interval never invents target begin/count as numeric zero");
    check(raw.value("stamp_ticks").toString()=="0" && raw.value("nominal_delay_numerator").toString()=="1" &&
        raw.value("nominal_delay_denominator").toString()=="1000","known stamp and nominal-delay diagnostics survive missing interval");
    check(content.value("availability").toString()=="unavailable" && content.value("reason").toString()=="missing_interval" &&
        content.value("start_s").isNull() && content.value("center_s").isNull() && content.value("end_exclusive_s").isNull(),
        "source stamp/known delay cannot substitute for missing required interval content coordinates");
    for(auto invalid:fixture::invalid_raw_windows())for(const auto dependent:{false,true}) {
        CohortFixture rejected;
        invalid.frequency_dependent_latency=dependent;
        rejected.send(fixture::cohort_output(),forward_ports,invalid);
        const auto report=rejected.finish(),frame=first_frame(report);
        const auto window=frame.value("window").toObject(),corrected=frame.value("content").toObject();
        check(!rejected.evidence.complete() && window.value("availability").toString()=="unavailable" &&
            window.value("reason").toString()=="invalid_interval","invalid raw interval remains invalid even with frequency-dependent correction");
        check(window.value("target_sample_begin").toString()==QString::number(qlonglong(invalid.sample_begin)) &&
            window.value("target_sample_count").toString()==QString::number(qulonglong(invalid.sample_count)),
            "present invalid raw begin/count remain exact diagnostic values, including real zero");
        check(corrected.value("availability").toString()=="unavailable" && corrected.value("reason").toString()=="invalid_interval" &&
            corrected.value("start_s").isNull() && corrected.value("center_s").isNull() && corrected.value("end_exclusive_s").isNull(),
            "invalid raw interval cannot acquire invented corrected coordinates or a frequency-dependent surrogate reason");
    }
}
void missing_dependency_never_uses_last_accepted_ticket() {
    CohortFixture missing;
    check(missing.projection.project(fixture::cohort_output())==Status::ok,"seed unresolved trigger case");
    for(std::size_t index=0;index<8;++index) {
        const auto event=missing.projection.event(index);
        const StreamingPublicationReceipt receipt{1,std::nullopt,1,100+index};
        observe_noalloc(missing.evidence,event,receipt);
    }
    const auto report=missing.finish();
    const auto dependency=first_frame(report).value("feature_dependency").toObject();
    check(!missing.evidence.complete() && dependency.value("availability").toString()=="unavailable" &&
        dependency.value("reason").toString()=="missing_dependency","missing publication lineage is not inferred from the last offer");
    for(const auto* name:{"ingress_ticket","accepted_source_end","available_source_s","offer_monotonic_ns"})
        check(dependency.value(name).isNull(),"unresolved trigger values are null with explicit reason");
}
void selected_error_status_cannot_look_like_successful_empty_output() {
    CohortFixture failure;
    check(failure.projection.project(fixture::cohort_output())==Status::ok,"seed error with old visible payload");
    for(std::size_t index=0;index<8;++index) {
        auto event=failure.projection.event(index);
        event.status=static_cast<Status>(4660);
        observe_noalloc(failure.evidence,event,{1,CohortFixture::ticket,1,100+index});
    }
    const auto report=failure.finish();
    check(!failure.evidence.complete(),"unknown selected-port error prevents complete evidence");
    const auto frame=first_frame(report);
    const auto projection=frame.value("projection").toObject();
    check(projection.value("complete_port_mask").toInteger()==255 &&
        projection.value("available_port_mask").toInteger()==255,
        "raw stamp availability is preserved independently of error status");
    const auto names=projection.value("status_codes").toArray(),codes=projection.value("raw_status_codes").toArray();
    check(names.size()==8 && codes.size()==8,"all selected error statuses remain explicit");
    for(qsizetype index=0;index<8;++index)
        check(names.at(index).toString()=="other_error" && codes.at(index).toInteger()==4660,
            "unknown status keeps canonical error name and exact raw status code");
    check(!frame.value("top1").toObject().value("present").toBool() &&
        !frame.value("acoustic_event").toObject().value("present").toBool(),"error callbacks never read stale successful payload");
    check(fingerprint(report)==QString::fromLatin1(fixture::error_cohort_fingerprint.data(),
        qsizetype(fixture::error_cohort_fingerprint.size())),"error fingerprint is canonical metadata only despite raw available=true");
    CohortFixture unreadable;
    check(unreadable.projection.project(fixture::cohort_output())==Status::ok,"prepare error metadata with no readable payload");
    for(std::size_t index=0;index<8;++index) {
        auto event=unreadable.projection.event(index);
        event.status=static_cast<Status>(4660);
        std::get<NumericView>(event.frame.payload).storage={};
        observe_noalloc(unreadable.evidence,event,{1,CohortFixture::ticket,1,100+index});
    }
    const auto unreadable_report=unreadable.finish();
    check(fingerprint(unreadable_report)==fingerprint(report) &&
        first_frame(unreadable_report).value("projection")==projection,
        "error metadata and fingerprint never depend on readable stale payload storage");
}
void known_selected_errors_keep_canonical_status_names() {
    const std::array cases{std::pair{Status::invalid_argument,"invalid_argument"},std::pair{Status::overflow,"overflow"}};
    for(const auto& [status,name]:cases) {
        CohortFixture failure;
        check(failure.projection.project(fixture::cohort_output())==Status::ok,"prepare known error metadata");
        for(std::size_t index=0;index<8;++index) {
            auto event=failure.projection.event(index);
            event.status=status;std::get<NumericView>(event.frame.payload).storage={};
            observe_noalloc(failure.evidence,event,{1,CohortFixture::ticket,1,100+index});
        }
        const auto report=failure.finish(),projection=first_frame(report).value("projection").toObject();
        const auto names=projection.value("status_codes").toArray(),codes=projection.value("raw_status_codes").toArray();
        check(!failure.evidence.complete() && names.size()==8 && codes.size()==8,"selected error remains incomplete with all raw status metadata");
        for(qsizetype index=0;index<8;++index)
            check(names.at(index).toString()==name && codes.at(index).toInteger()==std::uint32_t(status),
                "known status has its canonical name; other_error is reserved for unknown raw codes");
    }
}
void missing_producer_invocation_is_null_not_a_fabricated_zero_key() {
    CohortFixture missing;
    check(missing.projection.project(fixture::cohort_output())==Status::ok,"prepare unresolved producing-invocation case");
    for(std::size_t index=0;index<8;++index)
        observe_noalloc(missing.evidence,missing.projection.event(index),
            {1,CohortFixture::ticket,std::nullopt,100+index});
    const auto report=missing.finish(),key=first_frame(report).value("key").toObject();
    check(!missing.evidence.complete() && !report.value("run").toObject().value("complete").toBool(),
        "missing actual producing invocation cannot certify a complete cohort");
    check(key.value("producer_invocation").isNull() && key.value("availability").toString()=="unavailable" &&
        key.value("reason").toString()=="missing_producer_invocation",
        "unresolved producing key stays null with explicit availability/reason instead of string zero");
}
void reject_asymmetric_event_pair(std::size_t port,unsigned mismatch) {
    CohortFixture broken;
    check(broken.projection.project(fixture::cohort_output())==Status::ok,"prepare one current acoustic event and exact sequence");
    if(mismatch==2)broken.projection.targets[port].actual[0]=0;
    for(std::size_t index=0;index<8;++index) {
        auto event=broken.projection.event(index);
        if(index==port && mismatch==0)event.status=Status::unavailable;
        if(index==port && mismatch==1)event.frame.stamp.available=false;
        observe_noalloc(broken.evidence,event,{1,CohortFixture::ticket,1,100+index});
    }
    const auto report=broken.finish(),frame=first_frame(report);
    check(!broken.evidence.complete() && !report.value("run").toObject().value("complete").toBool(),
        "asymmetric Events/Sequence status, raw availability or count is not one logical event table");
    const auto event=frame.value("acoustic_event").toObject();
    check(!event.value("present").toBool(),"incoherent logical event pair publishes no single-event summary");
    check(event.value("event_coordinate")=="diagnostic_window_start","incoherent pair retains the declared diagnostic coordinate system");
    for(auto at=event.begin();at!=event.end();++at)
        if(at.key()!="present" && at.key()!="event_coordinate")
            check(at.value().isNull(),"incoherent event summary keeps every event value absent");
}
void event_sequence_pair_requires_matching_status_availability_and_count() {
    for(const auto port:{2u,3u})for(unsigned mismatch=0;mismatch<3;++mismatch)
        reject_asymmetric_event_pair(port,mismatch);
}
void observer_replacement_requires_a_drained_context() {
    CohortFixture fixture;
    auto next=fixture.settings;next.prepared_context_generation=2;
    check(!fixture.evidence.prepare(next) && fixture.evidence.ledger().active()==1,
        "replacement refuses while the prior context owns an accepted root");
    fixture.send(streaming_rhythm_test::cohort_output(),forward_ports);
    fixture.finish();
    check(fixture.evidence.prepare(next) && fixture.evidence.frame_count()==0 && fixture.evidence.ledger().active()==0,
        "next context starts only after final old terminal and clears prior retained records");
    check(fixture.evidence.accepted(2,CohortFixture::ticket,0,6400,77)==StreamingIngressStatus::Ok,"same ticket can belong to a new context");
    const dataflow_runtime::NumericTerminalEvent terminal{CohortFixture::ticket,{4,1},Status::ok,dataflow_runtime::NumericTerminal::Succeeded};
    check(fixture.evidence.terminal(1,terminal)==StreamingIngressStatus::ContextMismatch &&
        fixture.evidence.ledger().active()==1,"late old terminal cannot release the new context's ticket");
    check(fixture.evidence.terminal(2,terminal)==StreamingIngressStatus::Ok &&
        fixture.evidence.ledger().active()==0,"only the new context's own aggregate terminal releases its root");
}
void observer_record_limit_is_a_prepared_boundary() {
    StreamingPcmEvidence observer;
    StreamingEvidenceSettings settings;settings.analyzer=42;settings.ingress_capacity=1;settings.frame_capacity=1457;
    check(!observer.prepare(settings),"observer cannot raise the explicit 1456-record bound");
}
void feeder_failure_cannot_be_hidden_by_complete_counters() {
    CohortFixture failed;
    failed.send(fixture::cohort_output(),forward_ports);
    failed.evidence.processing_failed();
    const auto report=failed.finish();
    check(!failed.evidence.complete() && !report.value("run").toObject().value("complete").toBool() &&
        !report.value("run").toObject().value("incomplete_reasons").toArray().isEmpty(),
        "decode/feeder/drain failure remains incomplete despite complete-looking accepted counters and cohort");
}
void streaming_composition_reuses_one_frontend_without_history() {
    auto builder=rhythm_frontend::make({},48000,4096);
    const auto before_nodes=builder.graph.nodes.size();
    const auto native=streaming_rhythm::append(builder,rhythm_frontend::endpoints(),{},20000);
    check(builder.graph.nodes.size()==before_nodes+2,"native append adds only Features and Analyzer");
    check(builder.node(native.features.node).kind=="RhythmFeatures" &&
        builder.node(native.analyzer.node).kind=="RhythmAnalyzer","named endpoints identify the existing operations");
    const auto fft_count=std::count_if(builder.graph.nodes.begin(),builder.graph.nodes.end(),
        [](const auto& node){return node.kind=="RealFourier";});
    const auto history_count=std::count_if(builder.graph.nodes.begin(),builder.graph.nodes.end(),
        [](const auto& node){return node.kind=="Spectrogram";});
    check(fft_count==1 && history_count==0,"native bridge keeps the shared RFFT and no mandatory 512x96 history");
    const auto& input=builder.node(native.analyzer.node).inputs.front();
    const auto contract=std::get<NumericContract>(input.contract.view());
    check(contract.dtype==DType::Float32 && contract.shape.rank==Rank::Vector &&
        contract.shape.extents[0]==ExtentBounds{96,96},"Analyzer consumes the explicit 96-feature Float32 vector");
    const auto frontend=rhythm_frontend::endpoints();
    check(std::any_of(builder.graph.edges.begin(),builder.graph.edges.end(),[&](const auto& edge){
        return edge.from==frontend.sample_rate.node && edge.output_port==frontend.sample_rate.port &&
            edge.to==native.analyzer.node && edge.input_port==domain::target_sample_rate_input;
    }),"Analyzer Fs is an explicit frontend configuration edge");
    check(streaming_rhythm::profile_id=="streaming-r4.shared-peak96.36k4096h600.v1","stable frozen native profile identity");
}
void incompatible_streaming_append_is_atomic() {
    const rhythm_frontend::Profile fixed;
    for(unsigned which=0;which<5;++which) {
        auto builder=rhythm_frontend::make(fixed,48000,4096);
        auto rejected=fixed;
        if(which==0)rejected.sample_rate=32000;
        if(which==1)rejected.fft_size=2048;
        if(which==2)rejected.hop_samples=601;
        if(which==3)rejected.window_function="rectangular";
        if(which==4)rejected.periodic=false;
        const auto nodes=builder.graph.nodes.size(),edges=builder.graph.edges.size();
        bool refused=false;
        try {streaming_rhythm::append(builder,rhythm_frontend::endpoints(),rejected,20000);}
        catch(const std::invalid_argument&) {refused=true;}
        check(refused && builder.graph.nodes.size()==nodes && builder.graph.edges.size()==edges,
            "incompatible fixed profile refuses before native graph additions");
    }
    auto builder=rhythm_frontend::make(fixed,48000,4096);
    const auto nodes=builder.graph.nodes.size(),edges=builder.graph.edges.size();
    bool refused=false;
    try {streaming_rhythm::append(builder,rhythm_frontend::endpoints(),fixed,10000);}
    catch(const std::invalid_argument&) {refused=true;}
    check(refused && builder.graph.nodes.size()==nodes && builder.graph.edges.size()==edges,
        "overlapping native IDs refuse before graph mutation");
}
dataflow_runtime::NumericRuntimeProfile controlled_profile(graph_scheduler_fixture::Workers& workers) {
    constexpr FrameLimits frames{1,1048576,4194304,1048576,4096,65536};
    dataflow_runtime::NumericRuntimeProfile profile{{256,1024,64,128,4194304,16777216,frames},
        {{33554432,33554432,33554432,1048576},0,134217728},
        {1048576,8,4194304,4194304,4194304},{true,true,true}};
    profile.music_enabled=true;profile.experimental_resampling_enabled=true;
    profile.resampler_backend=&desktop_resampling::speex_backend_factory();
    profile.ready_task_executor=&workers;profile.ready_task_slots=16;profile.ready_task_workers=2;
    profile.source_terminal_slots=1;
    return dsp_graph_adapters::with_dsp_operations(std::move(profile));
}
domain::NumericProcessingGraph controlled_graph(streaming_rhythm::Ports& ports) {
    auto builder=rhythm_frontend::make({},48000,4096);
    ports=streaming_rhythm::append(builder,rhythm_frontend::endpoints(),{},20000);
    builder.chain(30000,"AbsoluteValue",ports.features.node,{},ports.features.port);
    return builder.finish();
}
struct PreparedRmsCapture {
    rhythm_frontend::Port output;
    FrameStamp stamp;
    float value=0;
    unsigned available=0;
    static void receive(void* raw,const dataflow_runtime::NumericPortFrameView& event) {
        auto& self=*static_cast<PreparedRmsCapture*>(raw);
        if(event.direction!=domain::PortDirection::Output || event.identity.node!=self.output.node ||
           event.identity.port!=self.output.port || !event.frame.stamp.available || event.status!=Status::ok)return;
        std::uint64_t bits=0;
        check(load_bits(std::get<NumericView>(event.frame.payload),{0,0,0},DType::Float32,bits)==Status::ok,
            "stock reduction publishes the declared Float32 RMS");
        self.value=std::bit_cast<float>(std::uint32_t(bits));self.stamp=event.frame.stamp;++self.available;
    }
};
void raw_rms_prepared_graph_rounds_only_after_a_complete_block() {
    graph_scheduler_fixture::Workers workers;
    auto profile=controlled_profile(workers);profile.ready_task_executor=nullptr;profile.ready_task_workers=0;
    auto builder=rhythm_frontend::make({},48000,4096);
    PreparedRmsCapture captured{streaming_rhythm::append_pcm_energy(builder,{1,0},12002)};
    const auto graph=builder.finish();
    std::shared_ptr<const dataflow_runtime::PreparedGraph> plan;std::unique_ptr<dataflow_runtime::RuntimeContext> context;
    check(dataflow_runtime::PreparedGraph::prepare_numeric(graph,profile,plan,context)==Status::ok,"prepare the exact stock raw branch");
    const auto in=std::get<NumericContract>(graph.nodes.front().outputs[0].contract.view());
    const PlaneLayout plane{0,{sizeof(float),0}};std::array<float,4096> pcm{};
    for(unsigned packet=0;packet<4;++packet){
        pcm[0]=packet==0?.5f:0.f;
        const auto count=packet==3?32u:256u;
        auto stamp=fixture::window(packet*256,count,{0,1});stamp.sequence=stamp.source_sequence=packet+1;
        const NumericView view{&in,std::as_bytes(std::span(pcm)),{&plane,1},{count,1}};
        check(plan->process_numeric_ports(1,{stamp,view},*context,{4,1},{PreparedRmsCapture::receive,nullptr,nullptr,&captured})==Status::ok,
            "accept real PCM with nonexact mathematical RMS");
        check(captured.available==(packet==3?1u:0u),"publish only after all 800 source samples arrive");
    }
    check(captured.stamp.has_sample_interval && captured.stamp.sample_begin==0 && captured.stamp.sample_count==800 &&
        captured.value==float(.5/std::sqrt(800.)),"retain exact raw interval and ties-even Float32 RMS");
}
struct ControlledRun {
    graph_scheduler_fixture::Workers workers;
    streaming_rhythm::Ports ports;
    dataflow_runtime::NumericRuntimeProfile profile=controlled_profile(workers);
    domain::NumericProcessingGraph graph=controlled_graph(ports);
    std::shared_ptr<const dataflow_runtime::PreparedGraph> plan;
    std::unique_ptr<dataflow_runtime::RuntimeContext> context;
    StreamingPcmEvidence evidence;
    NumericContract source=std::get<NumericContract>(graph.nodes.front().outputs[0].contract.view());
    std::array<float,4096> input{};
    std::uint64_t target_samples=0,selected_callbacks=0,terminal_count=0;
    std::uint64_t last_publication_ticket=0,last_offer_ns=0;
    ControlledRun() {
        workers.traces.reserve(4096);workers.threads.reserve(2);workers.paused_node=30000;
        check(dataflow_runtime::PreparedGraph::prepare_numeric(graph,profile,plan,context)==Status::ok,
            "prepare the actual shared native graph with a second routed feature descendant");
        StreamingEvidenceSettings settings;
        settings.analyzer=ports.analyzer.node;settings.ingress_capacity=context->scheduler_diagnostics().ingress_capacity;
        settings.intended_source_samples=8000;settings.source_clock_domain=std::string(source.clock.domain);
        check(evidence.prepare(settings),"prepare observer to the actual scheduler's ingress capacity");
        check(evidence.ledger().capacity()==context->scheduler_diagnostics().ingress_capacity,
            "observer ledger is bounded by the prepared scheduler, not an arbitrary extra history");
        workers.start(2);
    }
    static std::uint64_t now() noexcept {
        return std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    }
    static void output(void* user,const dataflow_runtime::NumericPortFrameView& event) {
        auto& self=*static_cast<ControlledRun*>(user);
        const auto pcm=rhythm_frontend::endpoints().pcm;
        if(event.direction!=domain::PortDirection::Output)return;
        if(event.identity.node==pcm.node && event.identity.port==pcm.port && event.frame.stamp.available)
            self.target_samples+=std::get<NumericView>(event.frame.payload).actual[0];
        if(event.identity.node!=self.ports.analyzer.node || event.identity.port<12 || event.identity.port>19)return;
        const auto ticket=self.context->numeric_publication_ingress(event.publication);
        const auto invocation=self.context->numeric_publication_invocation(event.publication);
        check(ticket && invocation && self.evidence.ledger().find(1,ticket).has_value(),
            "every actual selected callback resolves a still-resident accepted triggering ticket");
        self.last_publication_ticket=ticket;++self.selected_callbacks;
        observe_noalloc(self.evidence,event,{1,ticket,invocation,now()});
    }
    static void terminal(void* user,const dataflow_runtime::NumericTerminalEvent& event) noexcept {
        auto& self=*static_cast<ControlledRun*>(user);
        check(self.evidence.terminal(1,event)==StreamingIngressStatus::Ok,"only actual aggregate terminal releases the accepted root");
        ++self.terminal_count;
    }
    dataflow_runtime::NumericRuntimeCallbacks callbacks() {return {output,nullptr,nullptr,this,terminal};}
    dataflow_runtime::NumericSubmission offer(std::uint64_t sequence,std::int64_t begin,std::size_t count,bool bind=true) {
        FrameStamp stamp;
        stamp.sequence=stamp.source_sequence=sequence;stamp.epoch=stamp.producer_epoch=stamp.generation=1;
        stamp.graph_revision=4;stamp.stream_id="controlled-streaming-pcm";stamp.timestamp_ticks=stamp.sample_begin=begin;
        stamp.sample_count=count;stamp.has_sample_interval=true;
        const PlaneLayout plane{0,{sizeof(float),0}};
        const NumericView view{&source,std::as_bytes(std::span{input}),{&plane,1},{count,1}};
        const auto offered=last_offer_ns=now();
        const auto submitted=plan->submit_numeric_ports(1,0,{stamp,view},*context,{4,1},callbacks());
        if(bind && submitted.admission==dataflow_runtime::NumericAdmission::Accepted)
            check(evidence.accepted(1,submitted.ticket,begin,count,offered)==StreamingIngressStatus::Ok,
                "deferred accepted ticket is bound before owner commit/publication");
        return submitted;
    }
    template<class Predicate> void service_until(Predicate done) {
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
        for(;;) {
            check(plan->commit_ready_tasks(*context,{4,1},callbacks())==Status::ok,"owner commits actual queued descendants");
            if(done())return;
            check(std::chrono::steady_clock::now()<deadline,"bounded actual descendant/publication/terminal progress");
            std::unique_lock lock(workers.mutex);
            workers.changed.wait_for(lock,std::chrono::milliseconds(1));
        }
    }
    void drain() {service_until([&]{return !context->has_pending_tasks() && evidence.ledger().active()==0;});}
};
void actual_descendant_lifetime_prevents_early_release_and_allows_retry() {
    ControlledRun run;
    check(run.offer(1,0,4096).admission==dataflow_runtime::NumericAdmission::Accepted,"accept finite prefix before first complete target window");
    run.drain();
    check(run.target_samples<4096 && run.evidence.frame_count()==0,"actual partial target window produces no invented native cohort");
    const auto trigger=run.offer(2,4096,1904);
    check(trigger.admission==dataflow_runtime::NumericAdmission::Accepted,"accept first full-window trigger");
    run.service_until([&]{
        std::lock_guard lock(run.workers.mutex);
        return run.evidence.frame_count()>0 && run.workers.paused_started;
    });
    check(run.evidence.ledger().find(1,trigger.ticket).has_value() &&
        run.context->scheduler_diagnostics().active_ingress==1,"first complete selected cohort cannot release a still-held second descendant");
    const auto accepted=run.evidence.ledger().accepted_samples(),frontier=run.evidence.ledger().source_frontier_end();
    check(run.offer(3,6000,2000).admission==dataflow_runtime::NumericAdmission::NotAccepted,
        "held accepted root exhausts the prepared single-source ingress credit");
    check(run.evidence.ledger().accepted_samples()==accepted &&
        run.evidence.ledger().source_frontier_end()==frontier && run.evidence.ledger().active()==1,
        "would-block attempt advances neither accepted sum nor source frontier and creates no ledger root");
    {
        std::lock_guard lock(run.workers.mutex);
        run.workers.resume=true;
    }
    run.workers.changed.notify_all();run.drain();
    check(!run.workers.barrier_timeout && !run.evidence.ledger().find(1,trigger.ticket),
        "only final descendant/publication terminal retires the triggering ticket");
    const auto reused=run.offer(3,6000,2000);
    check(reused.admission==dataflow_runtime::NumericAdmission::Accepted,"same provider attempt can retry after terminal credit release");
    const auto receipt=run.evidence.ledger().find(1,reused.ticket);
    check(receipt && receipt->ticket!=trigger.ticket && receipt->accepted_source_end==8000 &&
        receipt->offer_monotonic_ns==run.last_offer_ns,"actual slot reuse replaces every prior trigger/offer/frontier field");
    run.drain();
    check(run.offer(4,8000,0).admission==dataflow_runtime::NumericAdmission::Rejected,"malformed empty PCM is rejected before accepted-ledger binding");
    check(run.evidence.ledger().accepted_samples()==8000 && run.evidence.ledger().source_frontier_end()==8000 &&
        run.evidence.ledger().active()==0,"rejected attempt preserves accepted counter/frontier and empty ledger");
    run.evidence.emitted_target_samples(run.target_samples);run.evidence.finish();
    const auto expected=run.target_samples<4096?0:1+(run.target_samples-4096)/600;
    check(run.evidence.complete() && run.evidence.frame_count()==expected &&
        run.context->scheduler_diagnostics().active_ingress==0 && !run.context->has_pending_tasks(),
        "final native cohorts, aggregated terminals and observer ledger drain completely");
}
struct AdapterClock {
    std::atomic<std::uint64_t> ns{0},state{(UINT64_C(1)<<32)|7};
    std::atomic<std::uint64_t> advance_to{0},reads{0};std::atomic_bool advance_once=false;
    static dsp_kernels::rhythm::ClockReading read(const void* raw) noexcept {
        auto& self=*const_cast<AdapterClock*>(static_cast<const AdapterClock*>(raw));const auto value=self.state.load();
        const auto ns=self.ns.load();++self.reads;
        if(self.advance_once.exchange(false))self.ns=self.advance_to.load();
        return {ns,value>>32,std::uint32_t(value),0};
    }
};
StreamingClockFixture adapter_clock_fixture(const std::shared_ptr<AdapterClock>& clock,std::uint64_t origin=0) {
    StreamingClockFixture result;result.clock={AdapterClock::read,clock.get(),clock};
    result.mapping={1,1,1,1,1,origin,0,UINT64_MAX,0,0,1,0,0,0,8191};return result;
}
signal_contracts::ClockContract adapter_feature_clock() {
    signal_contracts::ClockContract result;result.domain="controlled-adapter";
    result.sample_rate=36000;result.tick_seconds={1,36000};return result;
}
void actual_recipe_binds_feature_clock_and_one_source_ledger_before_prepare() {
    graph_scheduler_fixture::Workers workers;auto profile=controlled_profile(workers);
    streaming_rhythm::Ports ports;const auto graph=controlled_graph(ports);
    const auto node=std::find_if(graph.nodes.begin(),graph.nodes.end(),[&](const auto& value){return value.id==ports.analyzer.node;});
    check(node!=graph.nodes.end() && node->inputs.size()>1,"evaluated actual recipe retains data plus explicit configuration ports");
    check(std::ranges::any_of(node->inputs,[](const auto& value){return value.id==domain::target_sample_rate_input;}),
        "actual Analyzer recipe retains its explicit Fs configuration input");
    const auto feature_clock=streaming_feature_clock(*node);
    check(feature_clock && feature_clock->sample_rate==36000,"Session helper selects the actual declared data0 feature clock");
    auto invalid=*node;invalid.inputs.front().id=1;
    check(!streaming_feature_clock(invalid),"missing explicit data0 is refused rather than inferred from configuration");
    auto clock=std::make_shared<AdapterClock>();const auto fixture=adapter_clock_fixture(clock);
    auto adapter=StreamingTimingAdapter::prepare(profile.source_terminal_slots.value_or(profile.result_slots_per_node),1,&fixture);
    check(adapter && adapter->origin_ns()==0 && clock->reads==1,"one functional origin/ledger exists before numeric preparation");
    profile.streaming_rhythm_timing=adapter->port(*feature_clock,1);
    check(bool(profile.streaming_rhythm_timing),"pin the actual recipe feature-clock binding before prepare");
    std::shared_ptr<const dataflow_runtime::PreparedGraph> plan;std::unique_ptr<dataflow_runtime::RuntimeContext> context;
    check(dataflow_runtime::PreparedGraph::prepare_numeric(graph,profile,plan,context)==Status::ok,
        "cold prepare actual frontend/native recipe with parameter ports and the pinned functional adapter");
    const auto global=context->scheduler_diagnostics().ingress_capacity,source=adapter->ledger().capacity();
    check(source==1 && global>source,"SOURCE1 ingress credit is distinct from global capacity including constant roots");
    StreamingEvidenceSettings settings;settings.analyzer=ports.analyzer.node;settings.ingress_capacity=source;settings.timing_kind=2;
    settings.timing_policy=profile.streaming_rhythm_timing->timing.policy;
    settings.source_clock_domain=std::string(std::get<NumericContract>(graph.nodes.front().outputs[0].contract.view()).clock.domain);
    StreamingPcmEvidence evidence;check(evidence.prepare(settings,adapter->ledger()),"cold observer borrows the same SOURCE1-scoped ledger");
    check(&evidence.ledger()==&adapter->ledger() && !adapter->ledger().active(),"observer does not replace or duplicate the functional ledger");
    StreamingPcmEvidence wrong_scope;settings.ingress_capacity=global;
    check(!wrong_scope.prepare(settings,adapter->ledger()),"global root capacity cannot masquerade as SOURCE1 ledger capacity");
    check(clock->reads==1,"cold graph/evidence preparation does not retime the pinned origin or sample a second clock");
}
void adapter_unknown_epoch_storage_is_not_a_restart() {
    auto clock=std::make_shared<AdapterClock>();const auto fixture=adapter_clock_fixture(clock);
    auto adapter=StreamingTimingAdapter::prepare(2,41,&fixture);check(adapter && adapter->origin_ns()==0,"known zero origin is sampled before preparation");
    const auto port=adapter->port(adapter_feature_clock(),1);check(bool(port),"pin one immutable adapter binding");
    clock->state=0;const auto unknown=adapter->offer_entry(48000,48000,false);
    check(!unknown.flags && !unknown.reason,"unknown epoch storage0 is not a permanent restart inference");
    auto source=streaming_rhythm_test::window(0,48000);check(adapter->accepted(1,source,unknown)==StreamingIngressStatus::Ok,"accepted unknown-clock root is still accounted");
    dsp_kernels::rhythm::DependencyTiming dependency;
    check(port->resolve_dependency(port->user,41,1,streaming_rhythm_test::window(),dependency) && !(dependency.flags&8),"missing offer clock is explicit absence, never knownzero");
    check(adapter->terminal(1)==StreamingIngressStatus::Ok,"release unknown root only at aggregate terminal");
    clock->state=(UINT64_C(1)<<32)|7;clock->ns=UINT64_C(100000000000);
    const auto recovered=adapter->offer_entry(96000,48000,false);
    check(recovered.flags==7 && !recovered.reason && recovered.observed_provider_epoch==1,"same actual epoch can continue after transient unknown");
    source.sample_begin=48000;check(adapter->accepted(2,source,recovered)==StreamingIngressStatus::Ok,"known continuation root is admitted");
    check(port->resolve_dependency(port->user,41,2,streaming_rhythm_test::window(),dependency) && dependency.flags==127 && dependency.source_offer_ns==recovered.ns,
        "actual SOURCE prefix/known receipt resolve before worker dispatch");
    check(adapter->terminal(2)==StreamingIngressStatus::Ok,"drain controlled continuation");
    clock->state=7;check(adapter->offer_entry(96000,48000,false).reason==4,"present epoch0 is a real mismatch, unlike absent stored0");
    clock->state=(UINT64_C(1)<<32)|7;check(adapter->offer_entry(96000,48000,false).reason==4,"a proved epoch restart stays invalid until reprepare");
}
void adapter_integer_origin_and_source_window_coverage_are_explicit() {
    auto clock=std::make_shared<AdapterClock>();constexpr auto origin=UINT64_C(9007199254740993);clock->ns=origin;
    const auto fixture=adapter_clock_fixture(clock,origin);auto adapter=StreamingTimingAdapter::prepare(1,41,&fixture);
    clock->ns=origin+20833;clock->advance_to=origin+20834;clock->advance_once=true;const auto before=clock->reads.load();
    const auto offer=adapter->offer_entry(1,48000,true);
    check(offer.flags==7 && offer.ns==origin+20834 && adapter->origin_ns()==origin && clock->reads==before+2,
        "ceil one SOURCE sample is20834ns: the 20833ns reading must wait and re-sample before release");
    const auto port=adapter->port(adapter_feature_clock(),1);auto source=streaming_rhythm_test::window(0,1);
    check(adapter->accepted(1,source,offer)==StreamingIngressStatus::Ok,"retain a small real SOURCE prefix");
    dsp_kernels::rhythm::DependencyTiming dependency;
    check(port->resolve_dependency(port->user,41,1,streaming_rhythm_test::window(),dependency) && !(dependency.flags&64),
        "an old/short SOURCE prefix cannot claim a later native window's data coverage");
    check(adapter->terminal(1)==StreamingIngressStatus::Ok,"release only the actual root");
    auto unknown_mapping=fixture;unknown_mapping.mapping.flags&=~4096U;
    auto missing=StreamingTimingAdapter::prepare(1,42,&unknown_mapping);const auto missing_port=missing->port(adapter_feature_clock(),1);
    clock->ns=origin+UINT64_C(100000000000);source.sample_count=48000;
    const auto later=missing->offer_entry(48000,48000,false);check(missing->accepted(1,source,later)==StreamingIngressStatus::Ok,"accept independently available SOURCE input");
    check(missing_port->resolve_dependency(missing_port->user,42,1,streaming_rhythm_test::window(),dependency) && !(dependency.flags&64),
        "stored sample_origin0 without explicit presence cannot certify native-window coverage");
    check(missing->terminal(1)==StreamingIngressStatus::Ok,"drain missing-origin test root");
}
namespace r=dsp_kernels::rhythm;
static r::ClockReading unused_clock(const void*) noexcept {return {};}
static bool unused_dependency(const void*,std::uint64_t,std::uint64_t,const FrameStamp&,r::DependencyTiming&) noexcept {return false;}
void streaming_auto_energy_requires_compatible_owner_authority() {
    Options options;options.beat_graph=BeatGraph::StreamingRhythm;options.streaming_timing=StreamingTimingMode::CorrectedPaced;
    const auto unknown=select_streaming_energy(options,48000,{});
    check(unknown.requested=="auto" && !unknown.effective && unknown.unavailable_reason=="owner_timing_required",
        "ordinary Native without declared authority leaves PCM energy unavailable");
    dataflow_runtime::StreamingRhythmTimingPort authority;
    auto& timing=authority.timing.policy;
    timing.mapping={1,1,1,1,1,0,0,UINT64_MAX,0,0,1,0,0,0,8191};
    timing.source_boundary=r::SourceDataBoundary::SourceOfferEntryReceipt;
    authority.timing.clock.sample_clock=unused_clock;authority.resolve_dependency=unused_dependency;
    timing.leases.fill(9.);
    timing.leases[unsigned(r::Primitive::AnchorSubdivision)].reset();
    const auto incomplete=select_streaming_energy(options,48000,&authority);
    check(!incomplete.effective && incomplete.unavailable_reason=="rank_and_phase_leases_required",
        "an unspecified phase lease cannot activate the automatic owner");
    timing.leases[unsigned(r::Primitive::AnchorSubdivision)]=9.;
    const auto active=select_streaming_energy(options,48000,&authority);
    check(active.requested=="auto" && active.effective==r::BeatPhaseUpdate::HoldAndRecalculate && active.unavailable_reason.empty(),
        "ordinary corrected-paced Native with compatible authority activates the existing managed mode");
    options.streaming_beat_phase_update="per-block";
    const auto explicit_fixed=select_streaming_energy(options,48000,&authority);
    check(explicit_fixed.requested=="per-block" && explicit_fixed.effective==r::BeatPhaseUpdate::PerBlock,
        "explicit fixed experiments preserve their own owner policy");
    options.streaming_beat_phase_update.clear();options.streaming_pcm_energy_phase_at_raw=340736;
    const auto advisory=select_streaming_energy(options,48000,&authority);
    check(advisory.requested=="advisory" && !advisory.effective,"the existing advisory request does not activate the owner");
}
struct CorePcmOwner {
    static constexpr std::uint64_t origin=1000000000;
    std::uint64_t now=origin,ticket=0,end=0,offer=0;
    dataflow_runtime::StreamingOutcomeHeader outcome;
    unsigned mask=0,cohorts=0,post_gap_cohorts=0;
    bool gap=false;
    domain::NodeId analyzer=-1;
    dataflow_runtime::RuntimeContext* context=nullptr;
    r::EnergyPhaseStatistics energy{};
    static r::ClockReading clock(const void* user) noexcept {
        return {static_cast<const CorePcmOwner*>(user)->now,1,7,0};
    }
    static void accepted(void* user,const dataflow_runtime::NumericSourceAcceptance& event) noexcept {
        auto& self=*static_cast<CorePcmOwner*>(user);
        const auto& stamp=event.stamp;
        self.ticket=event.ingress_ticket;
        self.end=std::uint64_t(stamp.sample_begin)+stamp.sample_count;
        self.offer=self.now;
    }
    static bool resolve(const void* user,std::uint64_t context,std::uint64_t ticket,const FrameStamp& stamp,
                        r::DependencyTiming& out) noexcept {
        const auto& self=*static_cast<const CorePcmOwner*>(user);
        if(ticket!=self.ticket || stamp.epoch!=1 || !stamp.has_sample_interval || stamp.sample_begin<0)return false;
        const auto end=std::uint64_t(stamp.sample_begin)+stamp.sample_count;
        const bool covered=stamp.sample_count==800?end<=self.end:end*4<=self.end*3;
        out={context,ticket,self.end,self.offer,covered?127U:63U,0,1};
        return true;
    }
    static void statistics(void* user,const r::EnergyPhaseStatistics& stats) noexcept {
        static_cast<CorePcmOwner*>(user)->energy=stats;
    }
    static void receive(void* user,const dataflow_runtime::NumericPortFrameView& event) {
        auto& self=*static_cast<CorePcmOwner*>(user);
        if(event.direction!=domain::PortDirection::Output || event.identity.node!=self.analyzer)return;
        const auto receipt=self.context->streaming_publication_receipt(event.publication);
        if(!receipt || receipt->header.disposition!=dataflow_runtime::StreamingOutcomeDisposition::Issued)return;
        check(event.identity.port<20,"Native PCM publication uses a declared output port");
        const auto bit=1U<<event.identity.port;
        check(!(self.mask&bit) && (!self.mask || self.outcome==receipt->header),
            "actual public Native Core outputs join all20 under a single decision identity");
        self.outcome=receipt->header;self.mask|=bit;
        if(event.identity.port==18)self.check_forecast(event);
        if(self.mask!=((1U<<20)-1))return;
        self.mask=0;++self.cohorts;
        if(self.gap)++self.post_gap_cohorts;
    }
    void check_forecast(const dataflow_runtime::NumericPortFrameView& event) const {
        const auto& values=std::get<NumericView>(event.frame.payload);
        std::uint64_t status=0;
        check(load_bits(values,{0,31,0},DType::UInt64,status)==Status::ok &&
            status!=std::uint64_t(r::ForecastDisposition::Timely),
            "PCM fitting authority without forecast visibility cannot certify a timely forecast");
    }
    std::shared_ptr<dataflow_runtime::StreamingRhythmTimingPort> timing(const std::shared_ptr<CorePcmOwner>& self) {
        auto port=std::make_shared<dataflow_runtime::StreamingRhythmTimingPort>();
        auto& policy=port->timing.policy;
        policy.mapping={1,1,1,1,1,origin,origin,UINT64_MAX,0,0,1,0,0,0,8191};
        policy.source_boundary=r::SourceDataBoundary::AcceptedSourceIngressReceipt;
        policy.leases.fill(9.);
        port->timing.clock={clock,this,self};
        port->resolve_dependency=resolve;port->user=this;port->owner=self;
        port->source_clock_domain="local";port->source_tick_seconds={1,36000};port->source_sample_rate=36000;
        port->kernel_profile=2;port->prepared_context_generation=1;port->reserved_bytes=sizeof(CorePcmOwner)+sizeof(*port);
        return port;
    }
};
void feed_public_pcm(const dataflow_runtime::PreparedGraph& graph,CorePcmOwner& owner,const NumericContract& input,
                     unsigned packet,std::uint64_t begin,bool discontinuity=false) {
    constexpr std::size_t count=4096;
    std::array<float,count> pcm{};
    for(std::size_t i=0;i<pcm.size();++i){
        const auto sample=begin+i;
        if(sample%24000<4000)pcm[i]=float(.5*std::sin(6.283185307179586*sample/120.));
    }
    const PlaneLayout plane{0,{sizeof(float),0}};
    auto stamp=fixture::window(std::int64_t(begin),count,{0,1});
    stamp.sequence=stamp.source_sequence=packet+1;stamp.discontinuity=discontinuity;
    owner.now=owner.origin+(begin+count)*21000+1000000;
    const NumericView view{&input,std::as_bytes(std::span(pcm)),{&plane,1},{count,1}};
    check(graph.process_numeric_ports(1,{stamp,view},*owner.context,{4,1},{CorePcmOwner::receive,nullptr,nullptr,&owner})==Status::ok,
        "run the actual PCM source and shared streaming frontend through the public Core entry point");
}
void check_direct_pcm_binding(const domain::NumericProcessingGraph& graph,dataflow_runtime::NumericRuntimeProfile profile,
                              dataflow_runtime::StreamingPcmEnergyBinding route) {
    using namespace dataflow_runtime;
    auto other=graph;
    const auto reducer=std::ranges::find(other.nodes,route.rms_node,&domain::ConfiguredProcessingNode::id);
    check(reducer!=other.nodes.end(),"the direct binding refers to a real reducer");
    std::get<domain::ReduceProcessingParameters>(reducer->parameters).operation=domain::NumericReduction::MaxAbs;
    const auto status=[&](const auto& candidate){
        std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
        return PreparedGraph::prepare_numeric(candidate,profile,plan,context);
    };
    check(status(other)==Status::ok,"the impostor is a valid same-clock scalar graph without an energy binding");
    for(const auto policy:{r::BeatPhaseUpdate::PerBlock,r::BeatPhaseUpdate::HoldAndRecalculate}){
        route.policy=policy;profile.streaming_pcm_energy=route;
        check(status(graph)==Status::ok,"direct continuous binding accepts the genuine RAW/RMS route");
        check(status(other)==Status::incompatible_contract,"a valid same-clock MaxAbs output cannot be admitted as continuous RMS");
    }
}
void check_configured_pcm_policy(const domain::NumericProcessingGraph& graph,dataflow_runtime::NumericRuntimeProfile profile,
                                 dataflow_runtime::StreamingPcmEnergyBinding route) {
    using namespace dataflow_runtime;
    auto configured=graph;
    const auto analyzer=std::ranges::find(configured.nodes,route.analyzer_node,&domain::ConfiguredProcessingNode::id);
    check(analyzer!=configured.nodes.end(),"the stored request identifies the configured analyzer");
    auto& fields=std::get<domain::TransformProcessingParameters>(analyzer->parameters).values;
    fields.push_back({std::string(domain::beat_phase_update_key),std::string{"per-block"}});
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    check(PreparedGraph::prepare_numeric(configured,profile,plan,context)!=Status::ok,
        "explicit Fixed cannot select itself without admitted binding despite a supplied clock");
    const auto selected=prepare_streaming_pcm_energy(profile,configured,BeatPhaseUpdateRequest::Auto,route);
    check(selected.requested==BeatPhaseUpdateRequest::PerBlock && selected.effective==r::BeatPhaseUpdate::PerBlock,
        "the explicit saved Fixed request overrides an Auto host default when owner proof is real");
    check(PreparedGraph::prepare_numeric(configured,profile,plan,context)==Status::ok,
        "matching persisted policy and owner binding admit the same configured graph");
    const auto conflict=prepare_streaming_pcm_energy(profile,configured,BeatPhaseUpdateRequest::HoldAndRecalculate,route);
    check(!conflict.effective && profile.streaming_pcm_energy->policy==r::BeatPhaseUpdate::PerBlock,
        "conflicting host choice cannot replace the admitted saved policy");
}
void public_core_activates_declared_pcm_route() {
    using namespace dataflow_runtime;
    auto owner=std::make_shared<CorePcmOwner>();
    auto composition=streaming_rhythm::make_shared();
    auto& builder=composition.builder;
    owner->analyzer=composition.streaming.analyzer.node;
    const auto rms=streaming_rhythm::append_pcm_energy(builder,{1,0},12002,composition.streaming.analyzer.node);
    auto graph=builder.finish();
    graph_scheduler_fixture::Workers workers;
    auto profile=controlled_profile(workers);profile.ready_task_executor=nullptr;profile.ready_task_workers=0;
    profile.streaming_rhythm_timing=owner->timing(owner);
    const StreamingPcmEnergyBinding route{1,rms.node,owner->analyzer,0,rms.port,1,r::BeatPhaseUpdate::OneShot,
        CorePcmOwner::statistics,owner.get()};
    check_direct_pcm_binding(graph,profile,route);
    check_configured_pcm_policy(graph,profile,route);
    auto broken=graph;
    std::erase_if(broken.edges,[&](const auto& edge){return edge.to==rms.node;});
    const auto refused=prepare_streaming_pcm_energy(profile,broken,BeatPhaseUpdateRequest::Auto,route);
    check(refused.unavailable==StreamingPcmEnergyUnavailable::IncompatibleRoute && !profile.streaming_pcm_energy,
        "an isolated same-clock RMS node cannot qualify as an energy source");
    const auto selected=prepare_streaming_pcm_energy(profile,graph,BeatPhaseUpdateRequest::Auto,route);
    check(selected.effective==r::BeatPhaseUpdate::HoldAndRecalculate && profile.streaming_pcm_energy->policy==*selected.effective,
        "Core installs Managed from explicit eligible owner and graph contracts");
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    profile.streaming_alternate_grid=StreamingAlternateGridBinding{rms.node,true};
    check(PreparedGraph::prepare_numeric(graph,profile,plan,context)==Status::incompatible_contract,
        "a same-source RMS endpoint cannot impersonate the typed BTrack decision and shared analysis window");
    profile.streaming_alternate_grid.reset();
    check(PreparedGraph::prepare_numeric(graph,profile,plan,context)==Status::ok,"prepare the exact stock Core recipe");
    owner->context=context.get();context->set_numeric_source_acceptance_observer(CorePcmOwner::accepted,owner.get());
    const auto input=std::get<NumericContract>(graph.nodes.front().outputs[0].contract.view());
    for(unsigned packet=0;packet<48;++packet)feed_public_pcm(*plan,*owner,input,packet,packet*4096);
    check(owner->cohorts>0 && !owner->mask && owner->energy.materialized_blocks>4 && owner->energy.observations>0,
        "real admitted PCM reaches bounded owner energy and all20 complete streaming outcomes");
    const auto holds=owner->energy.holds;
    owner->gap=true;
    feed_public_pcm(*plan,*owner,input,48,50*4096,true);
    feed_public_pcm(*plan,*owner,input,49,51*4096);
    check(owner->post_gap_cohorts>0 && !owner->mask && owner->energy.holds==holds,
        "a source gap cannot reuse pre-gap phase when complete streaming cohorts resume");
}
struct CapturePhaseReceipts {
    domain::NodeId analyzer=-1;
    unsigned fit=0,hold=0,grid=0,forecast=0;
    std::uint64_t raw_end=0,next_beat_sequence=0;
    float next_beat=0.f;
    std::array<unsigned,20> reasons{};
    void observe_beat(const dataflow_runtime::NumericPortFrameView& event) {
        check(load_element(std::get<NumericView>(event.frame.payload),{},next_beat)==Status::ok,"observe next beat in source seconds");
        next_beat_sequence=event.frame.stamp.sequence;
    }
    void observe_phase_reason(const FrameStamp& stamp,double reason) {
        if(reason>=0 && reason<reasons.size())++reasons[std::size_t(reason)];
        const bool fitted=reason==double(r::Reason::EnergyPhase),held=reason==double(r::Reason::EnergyPhaseHeld);
        fit+=fitted;hold+=held;++grid;
        if(fitted || held)
            check(next_beat_sequence==stamp.sequence && double(next_beat)>double(raw_end)/48000,
                "sample-relative phase forecasts a nominal beat beyond accepted PCM");
    }
    static void receive(void* raw,const dataflow_runtime::NumericPortFrameView& event) {
        auto& self=*static_cast<CapturePhaseReceipts*>(raw);
        if(event.direction!=domain::PortDirection::Output || event.identity.node!=self.analyzer || !event.frame.stamp.available)return;
        if(event.identity.port==5){self.observe_beat(event);return;}
        if(event.identity.port!=12 && event.identity.port!=18)return;
        const auto& view=std::get<NumericView>(event.frame.payload);
        std::uint64_t bits=0;
        if(event.identity.port==12){
            check(load_bits(view,{0,2,2},DType::Float64,bits)==Status::ok,"observe the actual Grid reason");
            const auto reason=std::bit_cast<double>(bits);
            self.observe_phase_reason(event.frame.stamp,reason);
        }else{
            check(load_bits(view,{0,31,0},DType::UInt64,bits)==Status::ok && bits!=std::uint64_t(r::ForecastDisposition::Timely),
                "sample-relative capture has no physical forecast certificate");
            ++self.forecast;
        }
    }
};
struct ManualCaptureQueue final:dataflow_runtime::ReadyTaskExecutor {
    void ready(dataflow_runtime::ReadyTaskQueue&) noexcept override {}
    void completed() noexcept override {}
};
void commit_captured_pcm(const dataflow_runtime::PreparedGraph& graph,dataflow_runtime::RuntimeContext& context,
    dataflow_runtime::NumericRuntimeCallbacks callbacks) {
    for(unsigned step=0;context.has_pending_tasks() && step<2048;++step){
        while(context.ready_task_queue()->run_one()){}
        check(graph.commit_ready_tasks(context,{4,1},callbacks)==Status::ok,"commit the capture descendants through Core");
    }
    check(!context.has_pending_tasks(),"each real capture root drains in bounded owner steps");
}
enum class CaptureBarrier {None, Gap, Padding};
void check_capture_barrier(const dataflow_runtime::PreparedGraph& graph,dataflow_runtime::RuntimeContext& context,
    FrameStamp stamp,const NumericView& view,dataflow_runtime::NumericRuntimeCallbacks callbacks,CaptureBarrier barrier) {
    using namespace dataflow_runtime;
    check(context.has_pending_tasks(),"a real capture root is still in flight before cut");
    ++stamp.sequence;stamp.source_sequence=stamp.sequence;
    stamp.sample_begin+=std::int64_t(stamp.sample_count)*(barrier==CaptureBarrier::Gap?2:1);
    stamp.timestamp_ticks=stamp.sample_begin;stamp.discontinuity=barrier==CaptureBarrier::Gap;
    if(barrier==CaptureBarrier::Gap)
        check(graph.source_retry_state(1,0,stamp,context)==SourceRetryState::ResumeBarrier,
            "an explicit capture gap hits the owner boundary barrier rather than a full queue");
    const auto admission=barrier==CaptureBarrier::Padding?IngressDelivery::Retryable:IngressDelivery::CapturedLoopback;
    const auto blocked=graph.submit_numeric_ports(1,0,{stamp,view},context,{4,1},callbacks,admission);
    check(blocked.admission==NumericAdmission::NotAccepted && !blocked.ticket,
        "do not accept a captured boundary with outstanding decisions from the preceding segment");
}
void feed_captured_pcm(const dataflow_runtime::PreparedGraph& graph,dataflow_runtime::RuntimeContext& context,
    const NumericContract& contract,CapturePhaseReceipts& receipts,unsigned packet,std::uint64_t begin,
    dataflow_runtime::IngressDelivery admission,bool discontinuity=false,CaptureBarrier barrier=CaptureBarrier::None,bool padding=false) {
    using namespace dataflow_runtime;
    constexpr std::size_t count=4096;
    std::array<float,count> pcm{};
    for(std::size_t i=0;i<pcm.size();++i){
        const auto sample=begin+i;
        if(!padding && sample%24000<4000)pcm[i]=float(.5*std::sin(6.283185307179586*sample/120.));
    }
    const PlaneLayout plane{0,{sizeof(float),0}};
    auto stamp=fixture::window(std::int64_t(begin),count,{0,1});
    stamp.sequence=stamp.source_sequence=packet+1;stamp.discontinuity=discontinuity;
    const NumericView view{&contract,std::as_bytes(std::span(pcm)),{&plane,1},{count,1}};
    const NumericRuntimeCallbacks callbacks{CapturePhaseReceipts::receive,nullptr,nullptr,&receipts};
    receipts.raw_end=begin+count;
    const auto accepted=graph.submit_numeric_ports(1,0,{stamp,view},context,{4,1},callbacks,admission);
    check(accepted.admission==NumericAdmission::Accepted && accepted.ticket>0,"own the real accepted PCM ticket");
    if(barrier!=CaptureBarrier::None)check_capture_barrier(graph,context,stamp,view,callbacks,barrier);
    commit_captured_pcm(graph,context,callbacks);
}
void check_reacquired_capture_then_padding(const dataflow_runtime::PreparedGraph& plan,
    dataflow_runtime::RuntimeContext& context,const NumericContract& input) {
    using dataflow_runtime::IngressDelivery;
    CapturePhaseReceipts reacquired{12001},padding{12001};
    for(unsigned packet=244;packet<400;++packet)
        feed_captured_pcm(plan,context,input,reacquired,packet,(packet+1)*4096,IngressDelivery::CapturedLoopback);
    check(reacquired.fit>0 && reacquired.hold>0,"new real support can restore phase following a gap");
    const auto prior_grid=reacquired.grid;
    feed_captured_pcm(plan,context,input,reacquired,400,401*4096,IngressDelivery::CapturedLoopback,false,CaptureBarrier::Padding);
    check(reacquired.grid>prior_grid,"contiguous provider padding cannot discard preceding real capture results");
    for(unsigned packet=401;packet<403;++packet)
        feed_captured_pcm(plan,context,input,padding,packet,(packet+1)*4096,IngressDelivery::Retryable,false,CaptureBarrier::None,true);
    check(padding.grid>0 && !padding.fit && !padding.hold,"contiguous provider padding under the same incarnation cannot extend a hold");
}
void public_capture_pcm_uses_only_admitted_loopback() {
    using namespace dataflow_runtime;
    auto graph=numeric_streaming_rhythm_example().graph;
    const auto analyzer=std::ranges::find(graph.nodes,12001,&domain::ConfiguredProcessingNode::id);
    check(analyzer!=graph.nodes.end(),"the shipped editable StreamingRhythm analyzer exists");
    auto& fields=std::get<domain::TransformProcessingParameters>(analyzer->parameters).values;
    fields.push_back({std::string(domain::beat_phase_update_key),std::string{"hold-and-recalculate"}});
    graph_scheduler_fixture::Workers workers;
    ManualCaptureQueue queue;
    auto profile=controlled_profile(workers);profile.ready_task_executor=&queue;profile.source_terminal_slots=4;
    profile.captured_loopback_phase=true;
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    check(PreparedGraph::prepare_numeric(graph,profile,plan,context)==Status::ok,"admit the actual loopback route without a wall mapper");
    const auto input=std::get<NumericContract>(graph.nodes.front().outputs[0].contract.view());
    CapturePhaseReceipts ordinary{12001},live{12001},after_gap{12001};
    for(unsigned packet=0;packet<80;++packet)
        feed_captured_pcm(*plan,*context,input,ordinary,packet,packet*4096,IngressDelivery::Retryable);
    check(ordinary.grid>0 && !ordinary.fit && !ordinary.hold,"plain submissions with valid sample stamps cannot impersonate capture");
    for(unsigned packet=80;packet<239;++packet)
        feed_captured_pcm(*plan,*context,input,live,packet,packet*4096,IngressDelivery::CapturedLoopback);
    if(!live.fit || !live.hold){
        std::fprintf(stderr,"Captured grid fit=%u hold=%u rows=%u diagnostics=%u, reason counts:",live.fit,live.hold,live.grid,live.forecast);
        for(unsigned reason=0;reason<live.reasons.size();++reason)if(live.reasons[reason])
            std::fprintf(stderr," %u=%u",reason,live.reasons[reason]);
        std::fputc('\n',stderr);
    }
    check(live.grid>0 && live.forecast>0 && live.fit>0 && live.hold>0,"real accepted loopback returns sample-relative fits and holds");
    std::printf("Accepted loopback fit=%u hold=%u, grid=%u, uncertified diagnostics=%u\n",live.fit,live.hold,live.grid,live.forecast);
    feed_captured_pcm(*plan,*context,input,live,239,239*4096,IngressDelivery::CapturedLoopback,false,CaptureBarrier::Gap);
    for(unsigned packet=240;packet<244;++packet)
        feed_captured_pcm(*plan,*context,input,after_gap,packet,(packet+1)*4096,IngressDelivery::CapturedLoopback,packet==240);
    check(after_gap.grid>0 && !after_gap.fit && !after_gap.hold,"same-epoch RAW gap withdraws the previous sample-relative grid");
    check_reacquired_capture_then_padding(*plan,*context,input);
}
void capture_queue_preserves_provider_padding() {
    using namespace dataflow_runtime;
    using CaptureStatus=graph_core::frames::Status;
    PcmPacketQueue queue;
    check(queue.prepare(48000,64,4,PcmQueueOverflow::PreserveQueued,PcmQueuePacketization::CoalesceIntervals),
        "prepare bounded PCM queue with capture packet coalescing");
    const std::array<float,8> silence{};
    graph_core::frames::Stamp stamp;
    stamp.has_sample_interval=true;stamp.sample_count=silence.size();stamp.producer_epoch=2;stamp.generation=3;
    for(unsigned packet=0;packet<4;++packet){
        stamp.sequence=packet+1;stamp.sample_begin=stamp.timestamp_ticks=packet*silence.size();
        const auto origin=packet==1 || packet==2?PcmPacketProvenance::ProviderPadding:PcmPacketProvenance::Samples;
        check(queue.push(silence,stamp,origin)==CaptureStatus::ok,"enqueue distinguishable real silence and provider padding on one clock");
    }
    check(queue.stats().queued_packets==3,"coalesce adjacent padding without merging captured silence");
    std::array<float,32> output{};std::size_t written=0;
    for(const auto origin:{PcmPacketProvenance::Samples,PcmPacketProvenance::ProviderPadding,PcmPacketProvenance::Samples}){
        check(queue.front_provenance()==origin,"keep provenance through owning queue");
        check(queue.pop(output,written,stamp)==CaptureStatus::ok && written==(origin==PcmPacketProvenance::Samples?8:16),
            "admitted packet fragments cannot contain both origins");
    }
}
void set_capture_phase_policy(domain::ConfiguredProcessingNode& analyzer,std::string policy) {
    auto& fields=std::get<domain::TransformProcessingParameters>(analyzer.parameters).values;
    fields.push_back({std::string(domain::beat_phase_update_key),std::move(policy)});
}
void disabled_pcm_branch_keeps_working_capture_plan() {
    using namespace dataflow_runtime;
    const auto working=numeric_streaming_rhythm_example().graph;
    graph_scheduler_fixture::Workers workers;
    auto profile=controlled_profile(workers);profile.ready_task_executor=nullptr;profile.ready_task_workers=0;
    profile.captured_loopback_phase=true;
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    check(PreparedGraph::prepare_numeric(working,profile,plan,context)==Status::ok,"prepare the working stock capture graph");
    const auto* working_plan=plan.get();const auto* working_context=context.get();
    for(const auto disabled:{12002,12003}){
        auto candidate=working;
        auto branch_node=std::ranges::find(candidate.nodes,disabled,&domain::ConfiguredProcessingNode::id);
        check(branch_node!=candidate.nodes.end(),"stock energy branch contains both declared operations");
        branch_node->enabled=false;
        auto fallback=profile;
        check(bool(prepare_capture_pcm_energy(fallback,candidate)) && !fallback.streaming_sample_pcm_energy,
              "Auto can use the basic analyzer when either energy operation is disabled");
        for(const auto policy:{"per-block","hold-and-recalculate"}){
            auto requested=candidate;
            auto analyzer=std::ranges::find(requested.nodes,12001,&domain::ConfiguredProcessingNode::id);
            check(analyzer!=requested.nodes.end(),"stock StreamingRhythm contains the rhythm analyzer");
            set_capture_phase_policy(*analyzer,policy);
            check(PreparedGraph::prepare_numeric(requested,profile,plan,context)!=Status::ok &&
                  plan.get()==working_plan && context.get()==working_context,
                  "unavailable required energy phase leaves the previously prepared version intact");
        }
    }
}
void explicit_capture_phase_gets_priority_over_auto() {
    using namespace dataflow_runtime;
    auto graph=numeric_streaming_rhythm_example().graph;
    const auto existing=std::ranges::find(graph.nodes,12001,&domain::ConfiguredProcessingNode::id);
    check(existing!=graph.nodes.end(),"stock analyzer with valid capture route is available");
    auto explicit_analyzer=*existing;
    explicit_analyzer.id=13001;
    set_capture_phase_policy(explicit_analyzer,"per-block");
    const auto inbound=graph.edges;
    for(auto edge:inbound)if(edge.to==existing->id){edge.to=explicit_analyzer.id;graph.edges.push_back(edge);}
    graph.nodes.push_back(std::move(explicit_analyzer));
    NumericRuntimeProfile profile;
    profile.captured_loopback_phase=true;
    check(bool(prepare_capture_pcm_energy(profile,graph)) && profile.streaming_sample_pcm_energy &&
          profile.streaming_sample_pcm_energy->analyzer_node==13001 && profile.streaming_sample_pcm_energy->policy==r::BeatPhaseUpdate::PerBlock,
          "an earlier auto analyzer cannot take the only live route away from a later explicit request");
}
std::uint64_t capture_history_rows(const dataflow_runtime::PreparedGraph& graph,
                                   dataflow_runtime::RuntimeContext& context,domain::NodeId history) {
    signal_contracts::DataFrameView snapshot;
    std::uint64_t filled=0;
    const auto status=graph.history(history,0,context,snapshot,&filled);
    // The scenario consumes the count, so it can return the endpoint loan before the next History query.
    context.release_read_barriers();
    if(status!=Status::ok)std::fprintf(stderr,"History node %d returned status %d\n",int(history),int(status));
    check(status==Status::ok,"read the prepared diagnostic History");
    return filled;
}
void changing_capture_phase_preserves_independent_history() {
    using namespace dataflow_runtime;
    constexpr domain::NodeId grid_history=12104,rms_history=12105;
    examples::Builder builder;builder.graph=numeric_streaming_rhythm_example().graph;
    builder.chain(grid_history,"NumberAccumulator",12001,domain::HistoryProcessingParameters{16},11);
    builder.chain(rms_history,"NumberAccumulator",12003,domain::HistoryProcessingParameters{16});
    auto graph=builder.finish();
    graph_scheduler_fixture::Workers workers;
    ManualCaptureQueue queue;
    auto profile=controlled_profile(workers);profile.ready_task_executor=&queue;profile.captured_loopback_phase=true;
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    check(PreparedGraph::prepare_numeric(graph,profile,plan,context)==Status::ok,"prepare Auto with a connected RMS phase input");
    const auto pcm=std::get<NumericContract>(graph.nodes.front().outputs[0].contract.view());
    CapturePhaseReceipts receipts{12001};
    for(unsigned packet=0;packet<8;++packet)
        feed_captured_pcm(*plan,*context,pcm,receipts,packet,packet*4096,IngressDelivery::CapturedLoopback);
    const auto retained=capture_history_rows(*plan,*context,rms_history);
    check(retained>0 && capture_history_rows(*plan,*context,grid_history)>0,"both History branches retain real prepared frames");
    std::erase_if(graph.edges,[](const auto& edge){return edge.to==12001 && edge.input_port==domain::rhythm_pcm_energy_input;});
    std::shared_ptr<const PreparedGraph> next;std::unique_ptr<RuntimeContext> replacement;
    check(PreparedGraph::prepare_numeric(graph,profile,next,replacement,plan.get(),context.get())==Status::ok,
        "removing the optional phase edge keeps Auto operational");
    check(capture_history_rows(*next,*replacement,grid_history)==0 &&
          capture_history_rows(*next,*replacement,rms_history)==retained,
          "changing phase lineage clears analyzer history while preserving the independent RMS history");
}
r::TimingPreparation corrected_evidence_preparation() {
    r::TimingPreparation result;result.policy.mapping={1,1,1,1,1,0,0,UINT64_MAX,0,0,1,0,0,0,8191};
    return result;
}
struct OwnerEnergyWindow {
    dataflow_runtime::detail::StreamingPcmEnergy window{{1,17,42,0,0,1,r::BeatPhaseUpdate::HoldAndRecalculate}};
    dataflow_runtime::StreamingRhythmTimingPort port;
    NumericContract contract;
    std::array<std::uint32_t,1> channels{0};
    PlaneLayout plane{0,{sizeof(float),0}};
    std::uint64_t ready=0;
    OwnerEnergyWindow() {
        port.timing=corrected_evidence_preparation();
        port.timing.clock={sample,this,{}};
        port.resolve_dependency=dependency;
        contract.dtype=DType::Float32;contract.shape.rank=Rank::Scalar;contract.clock={"owner-raw",{1,48000},48000};
        contract.channel_order=channels;
    }
    static r::ClockReading sample(const void* user) noexcept {
        return {static_cast<const OwnerEnergyWindow*>(user)->ready,1,7,0};
    }
    static bool dependency(const void*,std::uint64_t context,std::uint64_t ticket,const FrameStamp& stamp,
        r::DependencyTiming& result) noexcept {
        const auto end=std::uint64_t(stamp.sample_begin)+stamp.sample_count;
        result={context,ticket,end,end*30000,63,0,1};return true;
    }
    void deliver(unsigned block,float rms) {
        auto stamp=fixture::window(block*800,800,{0,1});
        stamp.timestamp_ticks=stamp.sample_begin;
        ready=(block+1)*UINT64_C(24000000)+1;
        const NumericView view{&contract,std::as_bytes(std::span(&rms,1)),{&plane,1},{1,1}};
        std::uint64_t bits=0;
        check(load_bits(view,{0,0,0},DType::Float32,bits)==Status::ok,"fixture binds its Float32 scalar plane");
        const dataflow_runtime::NumericPortFrameView event{"owner",{17,0},domain::PortDirection::Output,
            "ScalarReduce",contract,{stamp,view},Status::ok,{},0,{},{}};
        window.observe(event,port,1,block+1,block+10);
    }
    const r::EnergyPhaseInput& freeze(std::uint64_t count) {
        const auto end=count*800;
        const auto* value=window.freeze(42,fixture::window(),{1,count,end,end*30000+2,127,0,1});
        check(value!=nullptr,"the explicitly bound streaming task owns the observation");
        return *value;
    }
};
void owner_energy_window_advances_only_with_available_raw_blocks() {
    OwnerEnergyWindow owner;
    for(unsigned block=0;block<4;++block)owner.deliver(block,.5f);
    const auto& original=owner.freeze(4);
    check(original.energies.size()==4 && original.materialized_blocks==4 &&
        original.rms_ready.ns==96000001 && original.energies.back()==.25,
        "first owned window uses only four fully materialized RMS blocks");
    owner.deliver(4,.25f);
    check(original.raw_end==3200 && original.energies.back()==.25,"a later RMS producer does not mutate an in-flight snapshot");
    const auto& next=owner.freeze(5);
    check(next.energies.size()==5 && next.energies.back()==.0625 && next.materialized_blocks==5 &&
        next.producer_invocation==14,"next watermark copies just the new admitted block with the producer's receipt");
    check(owner.freeze(5).materialized_blocks==5,"another claimed W at the same RAW block does not copy or freshen it");
    owner.deliver(1,.125f);
    check(owner.freeze(5).energies.empty(),"a late duplicated interior block invalidates even a same-watermark cache");
    owner.deliver(6,.25f);
    check(owner.freeze(7).energies.empty(),"missing intervening RAW support cannot be filled by a later block");
}
struct OwnerBTrackWindow {
    dataflow_runtime::detail::StreamingAlternateGrid receiver;
    dataflow_runtime::StreamingRhythmTimingPort port;
    std::array<double,64> energy{};
    std::uint64_t ingress=1,raw_end=5600;
    explicit OwnerBTrackWindow(bool select):receiver({45,select},42) {
        port.source_clock_domain="owner-pcm";
        port.timing=corrected_evidence_preparation();
        port.timing.clock={sample,this,{}};
        port.user=this;port.resolve_dependency=dependency;
        receiver.source(fixture::window(0,raw_end),ingress);
    }
    static r::ClockReading sample(const void* user) noexcept {
        return {static_cast<const OwnerBTrackWindow*>(user)->raw_end*30000+1,1,7,0};
    }
    static bool dependency(const void* user,std::uint64_t context,std::uint64_t ticket,const FrameStamp&,
        r::DependencyTiming& result) noexcept {
        const auto end=static_cast<const OwnerBTrackWindow*>(user)->raw_end;
        result={context,ticket,end,end*30000,127,0,1};return true;
    }
    void advance(std::uint64_t samples=800,std::uint64_t gap=0) {
        receiver.source(fixture::window(std::int64_t(raw_end+gap),samples),++ingress);
        raw_end+=samples+gap;
    }
    template<class T>
    void deliver(unsigned window_index,domain::PortId id,DType dtype,T value,std::uint64_t invocation) {
        auto stamp=fixture::window(std::int64_t(window_index)*600);
        stamp.sequence=stamp.source_sequence=ingress;
        const std::array<std::uint32_t,1> channels{0};
        NumericContract contract;
        contract.dtype=dtype;contract.shape.rank=Rank::Scalar;contract.clock={"owner-pcm",{1,36000},36000};
        contract.channel_order=channels;
        const PlaneLayout plane{0,{sizeof(T),0}};
        const NumericView view{&contract,std::as_bytes(std::span(&value,1)),{&plane,1},{1,1}};
        const dataflow_runtime::NumericPortFrameView event{"owner",{45,id},domain::PortDirection::Output,
            "AdaptedBTrackBeatDecision",contract,{stamp,view},Status::ok,{4,1},window_index+1,stamp,{}};
        receiver.observe(event,port,1,ingress,invocation);
    }
    void step(unsigned window_index,bool ready=true,bool wrong_invocation=false) {
        if(window_index)advance();
        deliver(window_index,0,DType::Float32,window_index%30?0.0F:1.0F,ingress);
        deliver(window_index,8,DType::UInt8,std::uint8_t(ready),ingress+wrong_invocation);
    }
    std::optional<r::AlternateGridInput> freeze(unsigned window_index,bool active,std::uint64_t context=1) {
        const auto count=std::min<std::uint64_t>(raw_end/800,energy.size());
        energy.fill(active?.25:0.);
        const r::DependencyTiming trigger{context,ingress,raw_end,raw_end*30000,127,0,1};
        r::EnergyPhaseInput proof;
        proof.energies=std::span(energy).first(std::size_t(count));proof.raw_begin=raw_end-count*800;
        proof.raw_end=raw_end;proof.source_epoch=1;proof.dependency=trigger;
        return receiver.freeze(42,&proof,trigger,fixture::window(std::int64_t(window_index)*600));
    }
};
void owner_btrack_requires_coherent_active_support() {
    OwnerBTrackWindow selected(true),warm_only(false);
    for(unsigned window_index=0;window_index<=120;++window_index){
        selected.step(window_index);warm_only.step(window_index);
        if(window_index<120){
            check(!selected.freeze(window_index,true) && !warm_only.freeze(window_index,true),
                "ordinary windows and fewer than four active anchors cannot produce an alternate grid");
        }
    }
    const auto proof=selected.freeze(120,true);
    check(proof && proof->anchors.front().sample==18000 && proof->anchors.back().sample==72000 &&
        proof->anchors.back().ready.ns>proof->anchors.back().dependency.source_offer_ns,
        "four same-window readiness and beat pairs supply real W starts and ordered RAW/owner proofs");
    check(!warm_only.freeze(120,true),"the same warm writer does not select the grid when disabled");
    check(!selected.receiver.freeze(46,nullptr,{},{}) && selected.freeze(120,true).has_value(),
        "an unbound analyzer does not consume the BTrack anchors or clear active support");
    check(!selected.freeze(120,true,2),"a different prepared generation cannot reuse the owned support");
    selected.step(121,true,true);
    check(!selected.freeze(121,true),"a P8 from another invocation invalidates the partial cohort");
    check(proof->anchors.back().sample==72000,"invalidating the writer preserves a worker's copy");
    for(unsigned window_index=122;window_index<=240;++window_index){
        selected.step(window_index);
        selected.freeze(window_index,true);
    }
    check(selected.freeze(240,true).has_value(),"complete new same-scope support can recover");
    selected.advance(24000);
    check(!selected.freeze(241,false),"one newly covered all-zero period withdraws synthetic continuation");
    for(unsigned window_index=241;window_index<=270;++window_index){
        selected.step(window_index);
        check(!selected.freeze(window_index,false),"new zero-tail ticks cannot restart an inactive grid");
    }
    for(unsigned window_index=271;window_index<=390;++window_index){
        selected.step(window_index);
        const auto recovered=selected.freeze(window_index,true);
        check(recovered.has_value()==(window_index==390),"new PCM activity needs four new real anchors after zero-tail loss");
    }
    selected.advance(800,800);
    check(!selected.freeze(391,true),"a RAW interval gap fences old BTrack support before a new W is published");
}
struct OwnerSelectedTempo {
    dataflow_runtime::detail::StreamingSelectedTempo receiver{{45,44},42};
    dataflow_runtime::StreamingRhythmTimingPort port;
    std::uint64_t ingress=1,raw_end=5600;
    OwnerSelectedTempo() {
        port.source_clock_domain="owner-pcm";port.timing=corrected_evidence_preparation();
        port.timing.clock={sample,this,{}};port.user=this;
        port.resolve_dependency=dependency;
        receiver.source(fixture::window(0,raw_end),ingress);
    }
    static r::ClockReading sample(const void* user) noexcept {
        return {static_cast<const OwnerSelectedTempo*>(user)->raw_end*30000+1,1,7,0};
    }
    static bool dependency(const void* user,std::uint64_t context,std::uint64_t ticket,const FrameStamp&,
        r::DependencyTiming& result) noexcept {
        const auto end=static_cast<const OwnerSelectedTempo*>(user)->raw_end;
        result={context,ticket,end,end*30000,127,0,1};return true;
    }
    void advance(std::uint64_t gap=0) {
        receiver.source(fixture::window(std::int64_t(raw_end+gap),800),++ingress);
        raw_end+=800+gap;
    }
    static FrameStamp window(unsigned n) noexcept {
        auto value=fixture::window(std::int64_t(n)*600);
        value.sequence=value.source_sequence=n+1;return value;
    }
    void deliver(unsigned n,domain::NodeId node,domain::PortId port_id,float value,FrameStamp origin) {
        const std::array<std::uint32_t,1> channels{0};
        NumericContract contract;
        contract.dtype=DType::Float32;contract.shape.rank=Rank::Scalar;contract.clock={"owner-pcm",{1,36000},36000};
        contract.channel_order=channels;
        const PlaneLayout plane{0,{sizeof(float),0}};
        const NumericView view{&contract,std::as_bytes(std::span(&value,1)),{&plane,1},{1,1}};
        const dataflow_runtime::NumericPortFrameView event{"owner",{node,port_id},domain::PortDirection::Output,
            "BTrack",contract,{origin,view},Status::ok,{4,1},n+1,window(n),{}};
        receiver.observe(event,port,1,ingress,ingress+10);
    }
    dataflow_runtime::StreamingTempoSelectionReceipt read(bool active,std::uint64_t ticket=0,std::uint64_t end=0,
        std::size_t blocks=4) {
        if(!ticket)ticket=ingress;
        if(!end)end=raw_end;
        const std::array<double,4> energy=active?std::array{1.,1.,1.,1.}:std::array{0.,0.,0.,0.};
        const r::DependencyTiming trigger{1,ticket,end,end*30000,127,0,1};
        r::EnergyPhaseInput proof;
        proof.energies=std::span(energy).last(blocks);
        proof.raw_begin=end-800*blocks;proof.raw_end=end;proof.source_epoch=1;proof.dependency=trigger;
        return receiver.freeze(42,&proof,trigger);
    }
};
void owner_selected_tempo_keeps_original_update_and_withdraws_on_zero() {
    using Source=dataflow_runtime::StreamingTempoSourceStatus;
    OwnerSelectedTempo owner;
    owner.deliver(0,44,0,1,owner.window(0));owner.advance();
    owner.deliver(1,45,9,95,owner.window(0));owner.deliver(1,45,1,95,owner.window(1));
    const auto accepted=owner.read(true);
    check(accepted.alternate && accepted.alternate->bpm==95 && accepted.alternate->comb.sample==0 &&
        accepted.alternate->update.sample==600 && accepted.alternate->update.ready.ns>accepted.alternate->comb.ready.ns,
        "P9 and P1 join their real current W and their distinct accepted comb before selected tempo");
    check(accepted.comb_key.producer_invocation==11 && accepted.comb_key.causal_ticket==1 &&
        accepted.update_key.producer_invocation==12 && accepted.update_key.causal_ticket==2,
        "the two upstream producer identities survive the selected streaming read");
    const auto earlier=owner.read(true,1,5600);
    check(!earlier.alternate && earlier.alternate_status==Source::NoUpdate,"a claiming streaming cohort cannot borrow a future update");
    owner.advance();owner.deliver(2,45,1,97,owner.window(2));
    const auto held=owner.read(true);
    check(held.alternate && held.alternate->bpm==95 && held.alternate->update.ready.ns==accepted.alternate->update.ready.ns,
        "an ordinary held P1 leaves the last true estimate and its readiness unchanged");
    const auto silent=owner.read(false);
    check(!silent.alternate && silent.alternate_status==Source::ZeroPcm,"new literal zero withdraws historical comb tempo");
    owner.advance();owner.deliver(3,45,1,97,owner.window(3));
    check(!owner.read(true).alternate,"new PCM cannot revive a held update without new support");
    owner.deliver(3,44,0,1,owner.window(3));owner.advance();
    owner.deliver(4,45,1,96,owner.window(4));owner.deliver(4,45,9,96,owner.window(3));
    check(owner.read(true).alternate.has_value(),"new successful update on active PCM can recover");
    owner.advance(800);
    check(!owner.read(true).alternate,"a RAW interval gap invalidates prior selected tempo");
}
void owner_selected_tempo_distinguishes_unavailable_input_from_zero_pcm() {
    OwnerSelectedTempo owner;
    owner.deliver(0,44,0,1,owner.window(0));owner.advance();
    owner.deliver(1,45,1,95,owner.window(1));owner.deliver(1,45,9,95,owner.window(0));
    check(owner.read(true).alternate.has_value(),"the complete original PCM witness supports the update");
    const auto incomplete=owner.read(true,0,0,1);
    check(!incomplete.alternate && incomplete.alternate_status==dataflow_runtime::StreamingTempoSourceStatus::MissingPcm,
        "an unavailable old witness is not evidence that the underlying PCM was zero");
}
void selected_tempo_receiver_enforces_original_expiry() {
    StreamingSelectedTempoRecord record;
    record.value.selected={r::SelectedTempoMethod::BTrack,r::TemporalStatus::CertifiedFresh,r::TemporalReason::None,
        95.,.5,600000000,signal_contracts::TimeBounds{1.5,1.5}};
    record.owner_ns=1300000000;
    record.receiver_ns=1400000000;
    const auto mapping=corrected_evidence_preparation().policy.mapping;
    check(qualify_tempo_receiver(record,mapping)==StreamingTempoReceiverStatus::Accepted,
        "actual receiver after owner is inside the original expiry");
    record.receiver_ns=1600000000;
    check(qualify_tempo_receiver(record,mapping)==StreamingTempoReceiverStatus::Expired,
        "delaying only receiver acceptance expires the same genuine update");
}
void owner_energy_hold_cannot_cross_prepared_contexts() {
    r::detail::EnergyPhaseTracking tracker;
    r::DependencyTiming receipt{41,1,3200,0,127,0,1};
    tracker.begin_scope(receipt);
    tracker.held.emplace();
    tracker.last_positive_raw_end=3200;
    tracker.statistics.fits=1;
    ++receipt.ticket;
    tracker.begin_scope(receipt);
    check(tracker.held && tracker.last_positive_raw_end==3200,"another ingress in the prepared context preserves original phase support");
    ++receipt.context_generation;
    tracker.begin_scope(receipt);
    check(!tracker.held && !tracker.last_positive_raw_end && tracker.statistics.fits==1,
        "same clock mapping in a new prepared context withdraws retained phase without discarding process counters");
}
struct CorrectedEvidenceFixture {
    struct ReceiverClock {
        std::uint64_t epoch=1;
        mutable unsigned samples=0;
        static r::ClockReading sample(const void* user) noexcept {
            const auto& clock=*static_cast<const ReceiverClock*>(user);
            ++clock.samples;return {100000000002,clock.epoch,7,0};
        }
    };
    const std::shared_ptr<ReceiverClock> receiver_clock=std::make_shared<ReceiverClock>();
    CohortFixture base{1456,41,2,corrected_evidence_preparation().policy,{ReceiverClock::sample,receiver_clock.get(),receiver_clock}};
    r::Analyzer analyzer;r::PublicationPatch patch;
    std::array<float,64> input{};PlaneLayout scalar_plane{0,{sizeof(float),0}};
    dataflow_runtime::StreamingPublicationReceipt outcome;
    static r::StageReceipt completion(void*,r::StreamingStage,std::uint64_t) noexcept {return {100000000000,7,0};}
    void bind_outcome() {
        const auto stamp=fixture::window();outcome.header={41,1007,1,2,15,dataflow_runtime::StreamingOutcomeDisposition::Issued,0,r::StreamingReason::None,0,0,1843};
        outcome.outer={stamp.epoch,stamp.producer_epoch,stamp.generation,stamp.graph_revision,stamp.sequence,stamp.source_sequence,4,1,1,42,0,0,31};
    }
    CorrectedEvidenceFixture() {
        r::Config config;config.feature_hop_samples=600;
        check(analyzer.prepare(config,r::TempoRefinementMode::RefineWhenNeeded,corrected_evidence_preparation()),"prepare real corrected core for collector boundary");
        r::Frame frame;frame.epoch=1;frame.sequence=5;frame.profile=2;frame.sample_rate_hz=36000;
        frame.t_obs=fixture::first_window[1];frame.features=std::span<const float>(input);frame.support_bounds=TimeBounds{frame.t_obs,frame.t_obs};
        r::AnalysisTimingInput timing{{41,base.ticket,6400,100000000000,127,0,1},{100000000000,7,0}};
        r::CompletionPort port{completion,nullptr};const auto accepted=analyzer.analyze_observation(frame,timing,port);
        check(accepted.accepted && accepted.analysis_version==1,"one real analytical acceptance precedes supplied publication");
        const r::PublicationInput publication{41,1007,1,2,15,{100000000000,1,7,0},r::PublicationBoundary::OwnerCohortLinearization};
        check(analyzer.publication(publication,patch) && patch.available,"produce kind2 Patch through G, not fabricated numeric rows");
        check(dataflow_runtime::detail::project_rhythm_output(analyzer.output(),base.projection.targets,&patch)==Status::ok,
            "shared production codec encodes real supplied kind2 Patch");
        bind_outcome();
    }
    dataflow_runtime::NumericPortFrameView event(unsigned port,bool available) {
        auto value=base.projection.event(port<12?0:port-12);
        if(port<12){
            NumericView view{&base.projection.legacy_contract,std::as_bytes(std::span(patch.legacy).subspan(port,1)),{&scalar_plane,1},{1,1}};
            value.contract=base.projection.legacy_contract;value.frame.payload=view;
        }
        value.identity.port=domain::PortId(port);
        const bool present=available && (port>=12 || (patch.legacy_present&(1u<<port)));
        value.status=present?Status::ok:Status::unavailable;value.frame.stamp.available=present;
        if(!present)std::get<NumericView>(value.frame.payload).storage={};return value;
    }
    void send(bool available=true,bool mismatch=false,bool omit_last=false) {
        const StreamingPublicationReceipt receipt{41,base.ticket,1007,100000000001,outcome};
        // p0 remains outstanding after all eight structured callbacks.
        for(unsigned port=1;port<20;++port){
            auto current=receipt;if(mismatch && port==18)++current.outcome->header.producer_invocation;
            observe_noalloc(base.evidence,event(port,available),current);
        }
        check(receiver_clock->samples==0,"do not sample the receiver clock while p0 is missing");
        if(!omit_last)observe_noalloc(base.evidence,event(0,available),receipt);
    }
};
QJsonObject receiver_acceptance(const QJsonObject& frame) {
    return frame.value("publication").toObject().value("replay_receiver_acceptance").toObject();
}
void check_forecast_slices(const QJsonObject& trace,const CorrectedEvidenceFixture& fixture) {
    const auto grid=trace.value("grid_estimate").toObject(),forecast=trace.value("forecast").toObject();
    check(grid.value("port").toInt()==12 && grid.value("row").toInt()==2 && grid.value("availability")=="available",
        "public joined Grid estimate remains in the same complete cohort");
    const auto grid_values=grid.value("values").toArray(),forecast_values=forecast.value("values").toArray();
    check(grid_values.size()==21 && forecast_values.size()==4 && forecast.value("port").toInt()==18,
        "copy the Grid estimate and the four forecast diagnostic fields");
    for(qsizetype index=0;index<grid_values.size();++index)
        check(grid_values.at(index).toDouble()==fixture.patch.estimates[42+index],"preserve every masked public Grid field");
    for(qsizetype index=0;index<forecast_values.size();++index)
        check(forecast_values.at(index).toString()==QString::number(qulonglong(fixture.patch.diagnostics[31+index])),
            "preserve exact UInt64 forecast disposition/reason/horizon values");
}
void check_tempo_dynamics_slice(const QJsonObject& trace,const CorrectedEvidenceFixture& fixture) {
    const auto dynamics=trace.value("tempo_dynamics").toObject();
    const auto values=dynamics.value("values").toArray();
    check(dynamics.value("port").toInt()==12 && dynamics.value("row").toInt()==3 && dynamics.value("availability")=="available" &&
        dynamics.value("columns")==trace.value("grid_estimate").toObject().value("columns") && values.size()==21,
        "TempoDynamics uses the same public Estimate columns and complete corrected cohort");
    for(qsizetype index=0;index<values.size();++index)
        check(values.at(index).toDouble()==fixture.patch.estimates[63+index],
            "preserve every masked public TempoDynamics value supplied by the corrected projection");
}
void corrected_collector_joins_actual20_and_copied_outcome() {
    CorrectedEvidenceFixture fixture;fixture.send();
    fixture.base.projection.storage.fill(std::byte{0x7f});
    const auto report=fixture.base.finish();
    check(fixture.base.evidence.complete(),"real G/codec kind2 accepted cohort is complete only after all20 and terminal");
    const auto frame=first_frame(report),projection=frame.value("projection").toObject();
    const auto header=frame.value("outcome").toObject().value("header").toObject();
    check(projection.value("complete_port_mask").toInt()==255 && projection.value("legacy_complete_port_mask").toInt()==4095,"collector retains all20 channels");
    check(header.value("analysis_version").toString()=="1" && header.value("producer_invocation").toString()=="1007","exact copied K remains distinct from huge root ticket");
    check(header.value("kernel_profile").toString()=="2" && header.value("key_presence_mask").toInt()==15,"full K is serialized without Double coercion");
    check(frame.value("publication").toObject().value("owner_linearization_ns").toString()=="100000000000","owner receipt is distinct from later callback entry");
    const auto accepted=receiver_acceptance(frame);
    check(fixture.receiver_clock->samples==1 && accepted.value("monotonic_ns")==QStringLiteral("100000000002") &&
        accepted.value("provider_epoch")==QStringLiteral("1") && accepted.value("mapping_ref")==QStringLiteral("1"),
        "sample the bound receiver clock only once after the complete owned join");
    check(accepted.value("prepared_context_generation")==QStringLiteral("41") && accepted.value("producer_invocation")==QStringLiteral("1007") &&
        accepted.value("analysis_version")==QStringLiteral("1") && accepted.value("kernel_profile")==QStringLiteral("2") &&
        accepted.value("ingress_ticket")==QStringLiteral("9007199254740993") && accepted.value("accepted_source_frontier_end")==QStringLiteral("6400"),
        "the receiver acceptance belongs to the exact K and admitted RAW frontier");
    check(projection.value("event_count").toInt()==0 && projection.value("available_port_mask").toInt()==255,"available empty event pair is not unavailable");
    const auto trace=frame.value("decision_trace").toObject();
    check_forecast_slices(trace,fixture);
    check_tempo_dynamics_slice(trace,fixture);
    const auto state=trace.value("state").toObject().value("values").toArray();
    const auto changes=trace.value("changes").toObject().value("rows").toArray();
    for(std::size_t index=0;index<fixture.patch.state.size();++index)
        check(state.at(qsizetype(index)).toDouble()==fixture.patch.state[index],
            "same-receipt kind2 State copies every actual mask/target/publication/visibility bound without recomputation");
    for(std::size_t index=0;index<fixture.patch.changes.size();++index)
        check(changes.at(qsizetype(index/9)).toArray().at(qsizetype(index%9)).toDouble()==fixture.patch.changes[index],
            "kind2 Changes preserves supplied current/previous point and confirmation values");
}
void corrected_collector_rejects_split_keys_and_keeps_unavailable_typed() {
    CorrectedEvidenceFixture mismatch;mismatch.send(true,true);const auto rejected=mismatch.base.finish();
    check(!mismatch.base.evidence.complete() && rejected.value("run").toObject().value("incomplete_reasons").toArray().contains("mismatched_cohort"),
        "p18 from a different copied streaming K cannot complete the cohort");
    check(mismatch.receiver_clock->samples==0,"a wrong-key p18 cannot create a timed receiver acceptance");
    CorrectedEvidenceFixture unavailable;unavailable.outcome.header.disposition=dataflow_runtime::StreamingOutcomeDisposition::IssuedUnavailable;
    unavailable.outcome.header.status_code=1;unavailable.outcome.header.streaming_reason=r::StreamingReason::ClockUnavailable;unavailable.outcome.header.flags=823;
    unavailable.send(false);const auto report=unavailable.base.finish();
    check(unavailable.base.evidence.complete(),"coherent20 typed unavailable is a complete explicit issued outcome");
    const auto frame=first_frame(report),projection=frame.value("projection").toObject();
    check(projection.value("available_port_mask").toInt()==0 && projection.value("legacy_available_port_mask").toInt()==0,"unavailable cannot acquire empty-available masks");
    check(frame.value("publication").toObject().value("owner_linearization_ns").isNull(),"unavailable payload does not fabricate an owner numeric receipt");
    check(receiver_acceptance(frame).value("monotonic_ns")==QStringLiteral("100000000002"),
        "transport acceptance of all unavailable ports does not require a qualified forecast or owner timestamp");
    const auto trace=frame.value("decision_trace").toObject();
    check(trace.value("grid_estimate").toObject().value("values").isNull() &&
        trace.value("tempo_dynamics").toObject().value("values").isNull() &&
        trace.value("forecast").toObject().value("values").isNull(),
        "typed unavailable has no Grid, TempoDynamics or forecast values");
}
void corrected_collector_does_not_time_partial_or_wrong_epoch() {
    CorrectedEvidenceFixture partial;partial.send(true,false,true);
    check(partial.base.finish().value("frames").toArray().isEmpty() && partial.receiver_clock->samples==0,
        "structured-only receipt cannot stand for a fully owned cohort");
    CorrectedEvidenceFixture wrong_epoch;wrong_epoch.receiver_clock->epoch=2;wrong_epoch.send();
    const auto report=wrong_epoch.base.finish();
    check(wrong_epoch.base.evidence.complete() && wrong_epoch.receiver_clock->samples==1 && receiver_acceptance(first_frame(report)).isEmpty(),
        "valid transport keeps its data when the independent receiver clock cannot be bound");
}
void pcm_phase_distinguishes_directional_rise_from_nested_alias() {
    std::array<double,361> exact{};
    for(std::size_t i=21;i<exact.size();i+=21)exact[i]=1;
    check(!r::energy_phase(exact,1./120.,1./60.,21./60.,.65),"exact nominal/half-period ties cannot qualify through rotation drift");
    std::array<double,425> shaped{};
    for(std::size_t i=26;i+2<shaped.size();i+=26){shaped[i-2]=1;shaped[i+2]=1;}
    const auto phase=r::energy_phase(shaped,1./120.,1./60.,26./60.,.65);
    check(phase && phase->positive_changes==32 && phase->coherence[1]>.8 &&
        phase->coherence[0]<.6 && phase->coherence[2]<.1,"same fixed rising energy supports only the proposed fundamental");
}
void pcm_phase_compares_all_actual_periods() {
    constexpr double first=1./120.,hop=1./60.;
    const std::array periods{25.4*hop,26.*hop};
    std::array<double,425> shaped{};
    for(std::size_t i=26;i+2<shaped.size();i+=26){shaped[i-2]=1;shaped[i+2]=1;}
    check(bool(r::energy_phase(shaped,first,hop,periods[0],.65)),"the first proposal can pass when assessed alone");
    const auto selected=r::select_energy_phase(shaped,periods,first,60,.65);
    check(selected && selected->proposal_index==1 && selected->phase.coherence[1]>.8,
        "the stronger actual phase wins independently of original rank");

    std::array<double,425> exact{};
    for(std::size_t i=26;i<exact.size();i+=26)exact[i]=1;
    const std::array near_periods{25.55*hop,periods[1]};
    check(r::energy_phase(exact,first,hop,near_periods[0],.65) && !r::energy_phase(exact,first,hop,near_periods[1],.65),
        "the exact rival ties its own half-period while the approximate period qualifies alone");
    check(!r::select_energy_phase(exact,near_periods,first,60,.65),
        "a distinct rival within half a PCM hop vetoes the weaker period even when tied with its own alias");
}
struct EnergyEvidenceFixture {
    StreamingEvidenceState state;
    NumericContract contract;
    const std::uint32_t mono_channel=0;
    std::uint64_t clock=7100000000;
    static r::ClockReading reading(const void* context) noexcept {
        return {*static_cast<const std::uint64_t*>(context),1,7,0};
    }
    EnergyEvidenceFixture() {
        state.settings.intended_source_samples=340736;
        state.settings.energy_phase=StreamingEnergyPhaseSettings{17,339968};
        state.settings.timing_kind=2;
        state.settings.timing_policy=corrected_evidence_preparation().policy;
        state.settings.receiver_clock={reading,&clock,{}};
        contract.clock={state.settings.source_clock_domain,{1,48000},48000};
        contract.dtype=DType::Float32;contract.shape.rank=Rank::Scalar;
        contract.channel_order={&mono_channel,1};
        check(state.local_ledger.prepare(2,1)==StreamingIngressStatus::Ok,"fixture uses bounded accepted RAW ledger");
    }
    void deliver(std::size_t index,std::uint64_t begin,std::uint64_t end,float rms) {
        const auto ticket=index+1;
        check(state.ledger->accept(1,ticket,std::int64_t(begin),end-begin,7000000000)==StreamingIngressStatus::Ok,"commit real-sized synthetic source receipt");
        const PlaneLayout plane{0,{sizeof(float),0}};
        const NumericView view{&contract,std::as_bytes(std::span(&rms,1)),{&plane,1},{1,1}};
        dataflow_runtime::NumericPortFrameView event;
        event.identity.node=17;event.frame={fixture::window(std::int64_t(index*800),800,{0,1}),view};
        state.energy_phase->observe(event,{1,ticket,ticket+1000,clock,{}},state);
        check(state.ledger->terminal(1,ticket)==StreamingIngressStatus::Ok,"retire RMS owner only after copying the scalar");
    }
    void fill(bool final_block=true) {
        state.energy_phase=std::make_unique<StreamingEnergyPhase>(state.settings);
        for(std::size_t i=0;i<424;++i){
            const auto mod=i%26;
            deliver(i,i*800,(i+1)*800,mod==24 || mod==2?1.f:0.f);
        }
        check(state.ledger->accept(1,900,339200,768,7000000000)==StreamingIngressStatus::Ok,"admit the earlier K's partial last RMS block");
        if(final_block)deliver(424,339968,340000,0.f);
        check(state.ledger->terminal(1,900)==StreamingIngressStatus::Ok,"retire that test RAW receipt once available");
    }
    QJsonObject assess(std::uint64_t trigger,std::uint64_t analysis,bool observed=true) {
        StreamingFrameRecord frame;
        frame.key[0]=1;frame.flags=HasReceiverAcceptance;frame.dependency[1]=trigger;
        frame.receiver_acceptance_ns=clock;frame.available_mask=2;frame.shapes[1]={1,9};
        StreamingTimingFrameRecord timing;timing.outcome.header.analysis_version=analysis;timing.outcome.header.producer_invocation=analysis+100;
        ++clock;
        state.energy_phase->assess(state,frame,timing,project_proposal(observed));
        return state.energy_phase->report();
    }
    static StreamingDecisionFrameRecord project_proposal(bool observed) {
        r::Output output;output.candidate_count=1;
        auto& candidate=output.candidates[0];
        candidate.bpm=float(60./(26./60.));candidate.period_s=26./60.;candidate.acf=.75f;
        if(observed)candidate.t_obs=7.;
        fixture::Projection projection{fixture_check};
        check(projection.project(output)==Status::ok,"encode the actual streaming p13 projection");
        const auto event=projection.event(1);
        StreamingPcmCohort copied;
        check(copied.begin(event,{1,123,456,789,{}}) && copied.copy(1,event),"retain p13 through the actual Float64 cohort copy");
        StreamingDecisionFrameRecord decision;
        std::copy_n(copied.payload.begin()+StreamingPcmCohort::offsets[1],9,decision.alternatives.begin());
        check(decision_float64(decision.alternatives[0])==(observed?1.:0.),"typed Float64 mask is exactly present or absent");
        return decision;
    }
};
QString raw_end(const QJsonObject& report) {
    return report.value("pcm_support").toObject().value("raw_end_exclusive").toString();
}
void pcm_phase_joins_only_the_current_received_frontier() {
    EnergyEvidenceFixture early;early.fill();
    const auto original=early.assess(339968,419);
    check(original.value("status")=="conditional_phase" && raw_end(original)=="339200","already ready last RMS block still exceeds the old K by 32 RAW samples");
    check(early.assess(340736,420)==original,"later eligible K cannot retrofit a one-shot advisory");
    EnergyEvidenceFixture later;later.state.settings.energy_phase->requested_raw_end=340736;later.fill();
    check(later.assess(339968,419).value("status")=="no_received_checkpoint","retain no advisory before the requested RAW threshold");
    const auto current=later.assess(340736,420);
    const auto key=current.value("checkpoint").toObject();
    check(current.value("status")=="conditional_phase" && raw_end(current)=="340000" && key.value("analysis_version")=="420","complete later K can own the next RMS block");
    check(key.value("result_ready_ns").toString().toULongLong()>key.value("receiver_acceptance_ns").toString().toULongLong(),"sample actual advisory completion separately from complete20 acceptance");
    EnergyEvidenceFixture stale;stale.fill();stale.clock=8700000000;
    check(stale.assess(340736,420).value("status")=="stale_support","provider still present after the actual positive PCM evidence expires");
    EnergyEvidenceFixture incomplete;incomplete.fill(false);
    check(incomplete.assess(340736,420).value("status")=="incomplete_pcm_support","a missing full RMS bin cannot be replaced with a held or guessed value");
    EnergyEvidenceFixture unobserved;unobserved.fill();
    check(unobserved.assess(340736,420,false).value("status")=="no_supported_phase","a real Float64 zero timestamp mask disallows the period");
}
void corrected_failure_trace_is_paid_and_never_fabricates_numeric_frames() {
    CorrectedEvidenceFixture fixture;auto receipt=fixture.outcome;
    receipt.header.disposition=dataflow_runtime::StreamingOutcomeDisposition::NoDeliveryMiss;
    receipt.header.streaming_reason=r::StreamingReason::Layout;receipt.header.status_code=2;receipt.header.flags=2617;
    const auto before=allocation_count();fixture.base.evidence.observe_failure(receipt);
    check(allocation_count()==before,"bounded failure receipt copy uses cold-prepared storage");
    const auto report=fixture.base.finish();
    check(!fixture.base.evidence.complete() && report.value("frames").toArray().isEmpty(),"failure is explicit incomplete execution, not a fake numeric cohort");
    const auto failures=report.value("failure_outcomes").toArray();check(failures.size()==1,"exact accepted failure is retained once");
    check(failures[0].toObject().value("header").toObject().value("analysis_version").toString()=="1","accepted RAW version remains observable after NoDelivery");
    check(fixture.base.evidence.ledger().active()==0,"aggregate terminal still retires the actual accepted root");
}
void mapping_report_distinguishes_known_zero_and_unknown_storage() {
    auto policy=corrected_evidence_preparation().policy;
    policy.mapping.provider_id=0;policy.mapping.mapping_ref=0;policy.mapping.flags=1;
    CohortFixture fixture(1456,1,1,policy);
    fixture.send(streaming_rhythm_test::cohort_output(),forward_ports);const auto report=fixture.finish();
    const auto binding=report.value("timing_binding").toObject();
    check(binding.value("provider_id").toString()=="0","present provider0 is retained exactly");
    check(binding.value("mapping_ref").isNull() && binding.value("monotonic_origin_ns").isNull(),"unknown IDs/ns are null, not canonical storedzero");
    check(binding.value("source_origin_sample").isNull() && binding.value("source_origin_s").isNull(),"absent source origin cannot be serialized as knownzero");
    check(binding.value("offset_error_s").isNull() && binding.value("coordinate_error_s").isNull(),"unknown error bounds are not implicit exact clocks");
}
void controlled_source_profile_reports_detector_views() {
    StreamingEvidenceSettings settings;
    settings.intended_source_samples=6400;settings.analyzer=42;settings.ingress_capacity=settings.frame_capacity=1;
    for(const bool controlled:{false,true}){
        StreamingPcmEvidence evidence;
        settings.controlled_c1=controlled;
        check(evidence.prepare(settings),"prepare observer before reporting its active source model");
        const auto profile=evidence.report({}).value("profile").toObject();
        check(profile.value("configured_onset_channels").toInt()==0,"no configured built-in Analyzer channels");
        check(profile.value("external_accents").toBool()==controlled &&
            profile.value("effective_onset_channels").toInt()==(controlled?2:1),"report the detector actually producing accents");
        check(controlled?profile.value("accent_source_model").toString()=="controlled-signatures.v1":
            !profile.contains("accent_source_model"),"controlled source identity is explicit and opt-in");
    }
}
}
int main() {
    streaming_auto_energy_requires_compatible_owner_authority();
    public_core_activates_declared_pcm_route();
    public_capture_pcm_uses_only_admitted_loopback();
    capture_queue_preserves_provider_padding();
    disabled_pcm_branch_keeps_working_capture_plan();
    explicit_capture_phase_gets_priority_over_auto();
    changing_capture_phase_preserves_independent_history();
    owner_energy_window_advances_only_with_available_raw_blocks();
    owner_btrack_requires_coherent_active_support();
    owner_selected_tempo_keeps_original_update_and_withdraws_on_zero();
    owner_selected_tempo_distinguishes_unavailable_input_from_zero_pcm();
    selected_tempo_receiver_enforces_original_expiry();
    owner_energy_hold_cannot_cross_prepared_contexts();
    pcm_phase_distinguishes_directional_rise_from_nested_alias();
    pcm_phase_compares_all_actual_periods();
    pcm_phase_joins_only_the_current_received_frontier();
    raw_rms_prepared_graph_rounds_only_after_a_complete_block();
    literal_streaming_window_timing();
    legacy_and_interval_conventions_stay_distinct();
    malformed_window_timing_is_unavailable();
    ledger_exact_identity_gap_frontier_and_storage();
    ledger_terminal_and_slot_reuse_are_context_bound();
    malformed_ingress_is_atomic();
    ledger_generation_cannot_wrap();
    streaming_composition_reuses_one_frontend_without_history();
    incompatible_streaming_append_is_atomic();
    cohort_exact_receipts_and_prepared_reserve();
    observer_objects_arrays_and_contained_cohort_are_not_double_charged();
    full_payload_fingerprint_detects_hidden_changes_and_ignores_arrival_order();
    completed_cohort_owns_values_before_borrowed_storage_changes();
    published_decision_trace_preserves_order_masks_support_and_ownership();
    ambiguous_octave_trace_never_invents_a_choice();
    state_and_changes_trace_owns_actual_masks_and_episode_order();
    canonical_fingerprint_ignores_padding_and_retired_capacity();
    unavailable_and_available_empty_are_distinct();
    incomplete_repeated_and_mismatched_cohorts_are_not_complete();
    full_stamp_and_clock_are_cohort_identity();
    bounded_record_overflow_and_multievent_do_not_truncate();
    unavailable_content_and_publication_keep_honest_nulls();
    raw_interval_and_corrected_content_failures_stay_separate();
    missing_dependency_never_uses_last_accepted_ticket();
    selected_error_status_cannot_look_like_successful_empty_output();
    known_selected_errors_keep_canonical_status_names();
    missing_producer_invocation_is_null_not_a_fabricated_zero_key();
    event_sequence_pair_requires_matching_status_availability_and_count();
    observer_replacement_requires_a_drained_context();
    observer_record_limit_is_a_prepared_boundary();
    feeder_failure_cannot_be_hidden_by_complete_counters();
    actual_descendant_lifetime_prevents_early_release_and_allows_retry();
    adapter_unknown_epoch_storage_is_not_a_restart();
    actual_recipe_binds_feature_clock_and_one_source_ledger_before_prepare();
    adapter_integer_origin_and_source_window_coverage_are_explicit();
    corrected_collector_joins_actual20_and_copied_outcome();
    corrected_collector_rejects_split_keys_and_keeps_unavailable_typed();
    corrected_collector_does_not_time_partial_or_wrong_epoch();
    corrected_failure_trace_is_paid_and_never_fabricates_numeric_frames();
    mapping_report_distinguishes_known_zero_and_unknown_storage();
    controlled_source_profile_reports_detector_views();
    std::puts("Streaming rhythm timing, bounded cohorts/ledger and actual descendant lifetime contracts passed");
}
