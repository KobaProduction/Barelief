#include "numeric_engine_ingress.h"
#include <graph_core/frame_contract.h>
#include <QMetaObject>
#include <algorithm>
#include <cstring>
#include <limits>
#include <cmath>
#include <utility>

namespace pipeline::numeric_engine_detail {
namespace {
QString external_status(domain::NodeId node,domain::PortId port) {
    return port?QStringLiteral("input:%1:%2").arg(node).arg(port):QStringLiteral("input:%1").arg(node);
}
dataflow_runtime::PcmPacketProvenance capture_provenance(AudioFrameOrigin origin) noexcept {
    using Provenance=dataflow_runtime::PcmPacketProvenance;
    switch(origin){
    case AudioFrameOrigin::CapturedSamples:return Provenance::Samples;
    case AudioFrameOrigin::ProviderPadding:return Provenance::ProviderPadding;
    case AudioFrameOrigin::UnverifiedCapture:return Provenance::UnverifiedCapture;
    }
    return Provenance::UnverifiedCapture;
}
}
SourceIngress::SourceIngress(ExecutionBoundary& boundary,DeliveryHub& hub,AudioSourceFactory source)
    :execution(boundary),delivery(hub),owner(boundary.owner),mutex(boundary.mutex),state(boundary.state),executor(boundary.executor),factory(std::move(source)) {
#if BARELIEF_DEV_TELEMETRY
    capture_pressure=NumericCapturePressureTrace::prepare(owner);
#endif
    if(!factory){native_capture_backend=true;factory=default_audio_source_factory();}
    clock_timer.setTimerType(Qt::PreciseTimer);
    QObject::connect(&clock_timer,&QTimer::timeout,&owner,[this]{advance_clocks();});clock_timer.start(1);
}
Status SourceIngress::process(domain::NodeId node,const frames::View& frame,domain::PortId port) {
    if(execution.admission_closed())return Status::would_block;
    return Status(executor.process_frame(node,port,frame,{state.graph_revision,state.epoch},delivery.callbacks()));
}
void SourceIngress::clear() {
    working_capture_bytes=0;inputs.clear();clocks.clear();external_inputs.clear();external_admission.clear();external_receipts.clear();++external_generation;
}
Status SourceIngress::emit_input(CaptureInput& input) {
        core::perf::Scope input_trace(core::perf::Stage::NumericInputProcess);
        if(input.sequence==UINT64_MAX){input.gap=true;input.filled=0;return Status::overflow;}
        const auto stamp=current_delivery(input.retry_stamp.value_or(input_stamp(input,input.ticks,input.filled,input.gap)));
        frames::NumericView numeric{input.contract,input.bytes,frames::PlaneLayouts(input.planes),{std::size_t(stamp.sample_count),1}};
#if BARELIEF_DEV_TELEMETRY
        const bool origin=capture_pressure && capture_pressure->origin_enabled();
        const auto started=input.pressure_episode || origin?steady_ns():0;
#endif
        const auto submitted=executor.submit_frame(input.node,input.port,{stamp,numeric},
            {state.graph_revision,state.epoch},delivery.callbacks(),input.admission());
#if BARELIEF_DEV_TELEMETRY
        if(capture_pressure)trace_capture_result(input,stamp,submitted,started);
#endif
        return finish_capture_submission(input,stamp,submitted);
    }
#if BARELIEF_DEV_TELEMETRY
void SourceIngress::trace_capture_result(CaptureInput& input,const frames::Stamp& stamp,const frames::Submission& submitted,
                                         std::uint64_t started) noexcept {
    const bool origin=capture_pressure->origin_enabled();
    const bool episode=input.pressure_episode || (!input.retry_stamp && submitted.admission==frames::Admission::NotAccepted);
    if(!origin && !episode)return;
    const NumericCapturePressureTrace::SubmitTime time{started,steady_ns()};
    if(episode)trace_capture_submission(input,stamp,submitted,time);
    if(origin)capture_pressure->origin_submit(capture_origin_key(input,stamp.producer_epoch,stamp.generation),
        stamp,submitted,time,input.packets.stats(),execution.admission_hold_mask());
}
NumericCapturePressureTrace::OriginKey SourceIngress::capture_origin_key(const CaptureInput& input,
    std::uint64_t producer,std::uint64_t generation) const noexcept {
    return {input.node,input.port,state.epoch,state.graph_revision,producer,generation};
}
Status SourceIngress::push_capture_packet(CaptureInput& input,std::span<const float> samples,const frames::Stamp& stamp,
    dataflow_runtime::PcmPacketProvenance provenance) noexcept {
    if(!capture_pressure || !capture_pressure->origin_enabled())return input.packets.push(samples,stamp,provenance);
    const auto key=capture_origin_key(input,stamp.producer_epoch,stamp.generation);
    const auto before=input.packets.stats();
    const auto holds=execution.admission_hold_mask();
    capture_pressure->origin_offer(key,stamp,before,holds);
    const auto status=input.packets.push(samples,stamp,provenance);
    if(status==Status::exhausted)trace_capture_overflow(input,key,stamp,before,holds);
    return status;
}
void SourceIngress::trace_capture_overflow(const CaptureInput& input,const NumericCapturePressureTrace::OriginKey& key,
    const frames::Stamp& stamp,const NumericCapturePressureTrace::QueueStats& before,unsigned holds) noexcept {
    const auto at=capture_pressure->origin_overflow(key,stamp,before,input.packets.stats(),holds);
    if(!at || !capture_pressure->downstream_enabled())return;
    auto head=input.retry_stamp;
    if(head)*head=current_delivery(*head);
    capture_pressure->downstream_overflow(key,stamp,{at,input.pressure_episode,holds},head,executor);
}
void SourceIngress::trace_capture_visit(const CaptureInput& input) noexcept {
    if(!capture_pressure || !capture_pressure->origin_enabled())return;
    if(!input.retry_stamp && !input.packets.stats().queued_samples)return;
    capture_pressure->origin_visit(capture_origin_key(input,input.producer_epoch,input.generation));
}
NumericCapturePressureTrace::Witness SourceIngress::capture_witness(const CaptureInput& input) const noexcept {
    const auto queue=input.packets.stats();
    return {queue.queued_samples,queue.queued_packets,queue.overflow_packets,queue.dropped_samples+input.dropped_samples,
        capture_pressure->core_witness(executor)};
}
void SourceIngress::trace_capture_submission(CaptureInput& input,const frames::Stamp& stamp,
                                             const frames::Submission& submitted,
                                             NumericCapturePressureTrace::SubmitTime time) noexcept {
    if(input.pressure_episode) {
        capture_pressure->submit(*input.pressure_episode,stamp,submitted,time,capture_witness(input));
        if(submitted.admission!=frames::Admission::NotAccepted)input.pressure_episode.reset();
    }else input.pressure_episode=capture_pressure->hold(input.node,input.port,stamp,submitted.status,time.finished,capture_witness(input));
}
void SourceIngress::abandon_capture_pressure(CaptureInput& input) noexcept {
    if(!input.pressure_episode)return;
    capture_pressure->abandon(*input.pressure_episode,capture_witness(input));
    input.pressure_episode.reset();
}
#endif
frames::Stamp SourceIngress::current_delivery(frames::Stamp stamp) const noexcept {
    // Compatible Apply keeps the source interval and changes its delivery identity.
    stamp.epoch=state.epoch;stamp.graph_revision=state.graph_revision;
    return stamp;
}
Status SourceIngress::finish_capture_submission(CaptureInput& input,const frames::Stamp& stamp,const frames::Submission& submitted) {
        // Hardware drop-new belongs at the capture queue boundary. This block
        // is already owned, so transient Core pressure keeps its exact head.
        if(submitted.admission==frames::Admission::NotAccepted){input.retry_stamp=stamp;return submitted.status;}
        // A descendant can reject its own computation after this PCM packet
        // was accepted and delivered to other branches. Its error is not a
        // capture gap: propagating it back here repeatedly resets resamplers
        // and rolling windows. The executor detects an actually skipped source
        // interval from its per-port acceptance stamp on the next packet.
        input.retry_stamp.reset();++input.sequence;input.filled=0;input.gap=submitted.admission!=frames::Admission::Accepted;
        if(input.gap)input.dropped_samples+=stamp.sample_count;
        return submitted.status;
    }
frames::Stamp SourceIngress::input_stamp(const CaptureInput& input,std::int64_t ticks,std::size_t samples,bool gap) const {
    frames::Stamp stamp;stamp.sequence=stamp.source_sequence=input.sequence+1;stamp.generation=input.generation;
    stamp.epoch=state.epoch;stamp.producer_epoch=input.producer_epoch;stamp.graph_revision=state.graph_revision;
    stamp.timestamp_ticks=stamp.sample_begin=ticks;stamp.sample_count=samples;
    stamp.has_sample_interval=true;stamp.discontinuity=gap;
    return stamp;
}
void SourceIngress::capture(domain::NodeId node,std::uint64_t fence,const AudioFrame& frame) {
        const bool finite=frame.samples.size()<=std::size_t{48000}*64 &&
            std::all_of(frame.samples.begin(),frame.samples.end(),[](float value){return std::isfinite(value);});
        const auto lock_start=(core::perf::enabled.load(std::memory_order_relaxed) || core::telemetry::enabled())?core::perf::now():0;
        std::lock_guard lock(mutex);
        if(lock_start)core::perf::duration(core::perf::Stage::NumericCaptureLock,core::perf::now()-lock_start);
        core::perf::Scope capture_trace(core::perf::Stage::NumericCaptureWork);
        if(capture_admitted(node,fence))process_admitted_capture(node,fence,frame,finite);
    }
void SourceIngress::process_admitted_capture(domain::NodeId node,std::uint64_t fence,const AudioFrame& frame,bool finite) {
    if(!finite){drop_capture(node,frame.frame_count);return;}
    const auto resumed_epoch=resumed_capture_epoch(node,frame);
    for(auto& input:inputs)if(input.node==node)process_capture_input(input,node,fence,frame,resumed_epoch);
    post_capture_drain();
}
void SourceIngress::post_capture_drain() noexcept {
    if(capture_drain_posted.exchange(true,std::memory_order_acq_rel))return;
#if BARELIEF_DEV_TELEMETRY
    const auto posted=capture_pressure?steady_ns():0;
    const bool queued=QMetaObject::invokeMethod(&owner,[this,posted]{run_capture_drain(posted,posted?steady_ns():0);},Qt::QueuedConnection);
    if(posted && queued)capture_pressure->origin_post(posted);
#else
    QMetaObject::invokeMethod(&owner,[this]{run_capture_drain(0,0);},Qt::QueuedConnection);
#endif
}
void SourceIngress::run_capture_drain(std::uint64_t posted,std::uint64_t entered) {
#if BARELIEF_DEV_TELEMETRY
    if(posted)capture_pressure->dispatch_callback_entry(posted,entered);
#endif
    std::lock_guard lock(mutex);capture_drain_posted.store(false,std::memory_order_release);
#if BARELIEF_DEV_TELEMETRY
    if(posted)capture_pressure->origin_enter(posted,entered,execution.admission_hold_mask());
#endif
    if(execution.admission_closed()){
#if BARELIEF_DEV_TELEMETRY
        if(posted)capture_pressure->closed_drain();
#endif
        return;
    }
    service_capture_drain(posted,entered);
    if(capture_pending())post_capture_drain();
}
void SourceIngress::service_capture_drain([[maybe_unused]] std::uint64_t posted,[[maybe_unused]] std::uint64_t entered) {
#if BARELIEF_DEV_TELEMETRY
    if(posted)capture_pressure->begin_drain({posted,entered,steady_ns()});
#endif
    drain_capture_turn();
#if BARELIEF_DEV_TELEMETRY
    if(posted)capture_pressure->end_drain();
#endif
}
void SourceIngress::resume_capture_after_ready() noexcept {
    if(execution.admission_closed() || capture_drain_posted.load(std::memory_order_relaxed))return;
    if(capture_pending())post_capture_drain();
}
void SourceIngress::drain_capture_turn() {
    if(inputs.empty())return;
#if BARELIEF_DEV_TELEMETRY
    if(capture_pressure)capture_pressure->origin_drain_turn();
#endif
    for(std::size_t count=0;count<std::min(std::size_t{8},inputs.size());++count){
        capture_cursor%=inputs.size();drain_capture_packets(inputs[capture_cursor]);++capture_cursor;
    }
}
bool SourceIngress::capture_pending() const noexcept {
    return std::any_of(inputs.begin(),inputs.end(),[this](const auto& input){
        return input.retry_stamp?capture_retry_ready(input):input.packets.stats().queued_samples!=0;
    });
}
bool SourceIngress::capture_retry_ready(const CaptureInput& input) const noexcept {
    const auto stamp=current_delivery(*input.retry_stamp);
#if BARELIEF_DEV_TELEMETRY
    if(input.pressure_episode){
        const auto reason=capture_pressure->probe(*input.pressure_episode,input.node,input.port,stamp,executor);
        return reason==dataflow_runtime::SourceRetryState::Ready;
    }
#endif
    return executor.source_retry_ready(input.node,input.port,stamp);
}
bool SourceIngress::capture_admitted(domain::NodeId node,std::uint64_t fence) const {
    const auto token=source_tokens.find(node);
    return token!=source_tokens.end() && fence==token->second && executor.running();
}
void SourceIngress::drop_capture(domain::NodeId node,std::size_t packet_samples) {
    // The next finite callback exposes the skipped interval. Earlier owned
    // audio and its admission stamp remain valid.
    for(auto& input:inputs)if(input.node==node)input.dropped_samples+=packet_samples;
}
std::uint64_t SourceIngress::resumed_capture_epoch(domain::NodeId node,const AudioFrame& frame) {
    for(const auto& input:inputs)if(input.node==node && input.sequence &&
        (input.synthetic || input.generation!=frame.generation))return state.epoch+(++capture_fence);
    return 0;
}
bool SourceIngress::capture_contract_matches(const CaptureInput& input,const AudioFrame& frame) const {
    return frame.sample_rate==input.contract.clock.sample_rate &&
        (input.select_native_lanes?(frame.channel_count>=input.source_lanes && frame.channel_count<=64):
                                   frame.channel_count==input.source_lanes) &&
        frame.frame_count && frame.frame_count<=192000/4 &&
        frame.samples.size()==frame.frame_count*frame.channel_count && frame.timestamp_ns>=0 &&
        frame.sample_position<=std::uint64_t(std::numeric_limits<std::int64_t>::max())-frame.frame_count;
}
void SourceIngress::reject_capture(CaptureInput& input,domain::NodeId node,std::uint64_t fence,const AudioFrame& frame) {
    if(!input.admission_failed) {
        input.admission_failed=true;
        const auto error=QStringLiteral("Audio capture contract mismatch: expected %1 Hz, %2 outputs; received %3 Hz, %4 lanes, %5 frames")
            .arg(input.contract.clock.sample_rate).arg(input.source_lanes).arg(frame.sample_rate)
            .arg(frame.channel_count).arg(frame.frame_count);
        QMetaObject::invokeMethod(&owner,[this,node,fence,error]{source_status(node,fence,false,error);},Qt::QueuedConnection);
    }
    input.dropped_samples+=frame.frame_count;
}
void SourceIngress::restore_capture_admission(CaptureInput& input,domain::NodeId node,std::uint64_t fence) {
    if(!input.admission_failed)return;
    input.admission_failed=false;
    QMetaObject::invokeMethod(&owner,[this,node,fence]{source_status(node,fence,true,{});},Qt::QueuedConnection);
}
void SourceIngress::process_capture_samples(CaptureInput& input,const AudioFrame& frame,bool capture_gap) {
    const auto* samples=frame.samples.data()+input.lane*frame.frame_count;
    enqueue_capture_packets(input,frame,samples,capture_gap);
}
void SourceIngress::update_capture_timeline(CaptureInput& input,const AudioFrame& frame,std::uint64_t resumed_epoch) {
    if(resumed_epoch)input.producer_epoch=resumed_epoch;
    input.generation=frame.generation;input.synthetic=false;input.last_frame_ns=steady_ns();
    input.clock_origin_ns=input.last_frame_ns;
    input.next_sample=frame.sample_position+frame.frame_count;input.clock_base_sample=input.next_sample;
}
void SourceIngress::process_capture_input(CaptureInput& input,domain::NodeId node,std::uint64_t fence,
                                          const AudioFrame& frame,std::uint64_t resumed_epoch) {
    if(!capture_contract_matches(input,frame)){reject_capture(input,node,fence,frame);return;}
    restore_capture_admission(input,node,fence);
    const bool interval_gap=input.last_frame_ns && !input.synthetic &&
        frame.generation==input.generation && frame.sample_position!=input.next_sample;
    const bool new_timeline=input.synthetic || frame.generation!=input.generation ||
        (resumed_epoch && resumed_epoch!=input.producer_epoch);
    if(new_timeline){
#if BARELIEF_DEV_TELEMETRY
        abandon_capture_pressure(input);
#endif
        input.dropped_samples+=input.filled;
        input.packets.clear();input.retry_stamp.reset();input.filled=0;input.gap=true;
    }
    update_capture_timeline(input,frame,resumed_epoch);
    process_capture_samples(input,frame,new_timeline || frame.discontinuity || interval_gap);
}
frames::Stamp SourceIngress::capture_packet_stamp(CaptureInput& input,const AudioFrame& frame,std::size_t offset,std::size_t count,bool capture_gap) {
        frames::Stamp packet;packet.sequence=++input.packet_sequence;packet.source_sequence=frame.sequence;
        packet.producer_epoch=input.producer_epoch;packet.generation=input.generation;
        packet.timestamp_ticks=packet.sample_begin=std::int64_t(frame.sample_position+offset);
        packet.sample_count=count;packet.has_sample_interval=true;packet.discontinuity=offset==0&&capture_gap;
    return packet;
}
void SourceIngress::enqueue_capture_packets(CaptureInput& input,const AudioFrame& frame,const float* samples,bool capture_gap) {
    const auto provenance=capture_provenance(frame.origin);
    for(std::size_t offset=0;offset<frame.frame_count;) {
        const auto count=std::min(input.block,frame.frame_count-offset);
        if(input.packet_sequence==UINT64_MAX){abandon_unstaged_capture(input);break;}
        const auto packet=capture_packet_stamp(input,frame,offset,count,capture_gap);
#if BARELIEF_DEV_TELEMETRY
        const auto pushed=push_capture_packet(input,{samples+offset,count},packet,provenance);
#else
        const auto pushed=input.packets.push({samples+offset,count},packet,provenance);
#endif
        if(pushed!=Status::ok && pushed!=Status::exhausted){
            reject_capture_packet(input,frame.frame_count-offset);
            break;
        }
        // The producer only fills bounded owning ingress. The coordinator's
        // clock turn admits a block per input; DSP never runs on capture delivery.
        offset+=count;
    }
}
void SourceIngress::reject_capture_packet(CaptureInput& input,std::size_t samples) {
    input.dropped_samples+=samples;
    if(!input.retry_stamp)input.dropped_samples+=input.filled;
    abandon_unstaged_capture(input);
}
void SourceIngress::abandon_unstaged_capture(CaptureInput& input) {
    if(input.retry_stamp)return;
    input.gap=true;
    input.filled=0;
}
void SourceIngress::append_capture_samples(CaptureInput& input,std::size_t written,const frames::Stamp& accepted,
    dataflow_runtime::PcmPacketProvenance provenance) {
        if(accepted.discontinuity)input.gap=true;
        if(!input.filled){
            if(input.source==AudioSourceKind::SystemOutput && input.provenance!=provenance)input.gap=true;
            input.ticks=accepted.sample_begin;input.provenance=provenance;
        }
        std::memcpy(input.bytes.data()+input.filled*sizeof(float),input.packet_scratch.data(),written*sizeof(float));
        input.filled+=written;
}
void SourceIngress::drain_capture_packets(CaptureInput& input) {
#if BARELIEF_DEV_TELEMETRY
    trace_capture_visit(input);
#endif
    if(input.retry_stamp){if(capture_retry_ready(input))emit_input(input);return;}
    const auto minimum=input.contract.shape.extents[0].minimum;
    gather_capture_samples(input,minimum);
    // The maximum reserves capacity; variable-size contracts do not require
    // another packet before available samples may enter the prepared graph.
    if(input.filled && input.filled>=minimum)emit_input(input);
}
void SourceIngress::gather_capture_samples(CaptureInput& input,std::size_t minimum) {
    while(input.filled<input.block && input.packets.stats().queued_samples){
        if(input.filled && (input.packets.front_discontinuity() || input.packets.front_provenance()!=input.provenance)){
            if(input.filled>=minimum)break;
            reject_capture_packet(input,0);
        }
        if(!append_queued_capture(input))break;
    }
}
bool SourceIngress::append_queued_capture(CaptureInput& input) {
    std::size_t written=0;
    frames::Stamp accepted;
    const auto provenance=input.packets.front_provenance();
    const auto popped=input.packets.pop(std::span(input.packet_scratch).first(input.block-input.filled),written,accepted);
    if(popped!=Status::ok){abandon_unstaged_capture(input);return false;}
    append_capture_samples(input,written,accepted,provenance);
    return true;
}
void SourceIngress::note_external(domain::NodeId node,const frames::View& frame,Status status,domain::PortId port) {
        const auto found=external_inputs.find({node,port});if(found==external_inputs.end())return;
        auto& input=found->second;
        // A real DATA head retained by the caller gets the next coordinator
        // turn before speculative zero catch-up takes the same credits again.
        if(status==Status::would_block && frame.stamp.available){input.yield_missing=true;return;}
        if(status!=Status::ok && status!=Status::unavailable)return;
        input.yield_missing=false;
        if(frame.stamp.available)note_available_external(node,input,frame);
        else note_missing_external(input,frame.stamp);
    }
void SourceIngress::note_missing_external(ExternalInput& input,const frames::Stamp& stamp) {
    input.stamp=stamp;
    input.stamp.stream_id={};
    input.missing=true;
    input.origin_ns=steady_ns();
    input.ordinal=0;
    input.stamp.discontinuity=true;
}
bool SourceIngress::adjust_external_interval(ExternalInput& input,const frames::Stamp& stamp) {
    if(!input.block || !stamp.has_sample_interval)return true;
    const auto delta=std::int64_t(stamp.sample_count)-std::int64_t(input.block);
    const auto add=[](std::int64_t& value,std::int64_t change) {
        if((change>0 && value>INT64_MAX-change) || (change<0 && value<INT64_MIN-change))return false;
        value+=change;return true;
    };
    const bool valid=add(input.stamp.sample_begin,delta) && add(input.stamp.timestamp_ticks,delta);
    input.stamp.sample_count=input.block;
    return valid;
}
void SourceIngress::reserve_external_head(ExternalHead& head,domain::NodeId node,domain::PortId port) {
    if(head.generation==external_generation && head.node==node && head.port==port)return;
    release_external_head(head);
    const auto found=external_admission.find(node);if(found==external_admission.end())return;
    auto& admission=found->second;
    head.generation=external_generation;head.node=node;head.port=port;head.previous=admission.last;
    if(admission.last)admission.last->next=&head;else admission.first=&head;
    admission.last=&head;
}
void SourceIngress::release_external_head(ExternalHead& head) {
    if(head.generation==external_generation){
        auto& admission=external_admission.find(head.node)->second;
        if(head.previous)head.previous->next=head.next;else admission.first=head.next;
        if(head.next)head.next->previous=head.previous;else admission.last=head.previous;
    }
    head.generation=0;head.previous=head.next=nullptr;
}
bool SourceIngress::external_head_pending(domain::NodeId node,domain::PortId port) const noexcept {
    const auto found=external_admission.find(node);if(found==external_admission.end())return false;
    for(auto* head=found->second.first;head;head=head->next)if(head->port==port)return true;
    return false;
}
static std::uint64_t missing_target(const SourceIngress::ExternalInput& input,std::uint64_t now) noexcept {
    if(!input.missing || input.failed || now<=input.origin_ns)return input.ordinal;
    const long double period=static_cast<long double>(input.cadence.numerator)*1000000000/input.cadence.denominator;
    return period>0?std::uint64_t(static_cast<long double>(now-input.origin_ns)/period):input.ordinal;
}
bool SourceIngress::external_admitted(domain::NodeId node,const ExternalHead* head) const {
    const auto found=external_admission.find(node);
    if(found==external_admission.end() || !found->second.first)return true;
    if(found->second.first!=head)return false;
    if(!found->second.clock_turn)return true;
    const auto now=steady_ns();
    for(auto lane=external_inputs.lower_bound({node,0});lane!=external_inputs.end() && lane->first.first==node;++lane)
        if(lane->second.ordinal<missing_target(lane->second,now))return false;
    return true;
}
bool SourceIngress::external_receipt_current(domain::NodeId node,domain::PortId port,std::uint64_t receipt) const noexcept {
    const auto found=external_receipts.find({node,port});
    return receipt && found!=external_receipts.end() && found->second==receipt;
}
void SourceIngress::note_external_admission(domain::NodeId node,domain::PortId port,const ExternalHead* head,bool available) {
    const auto receipt=external_receipts.find({node,port});
    if(receipt!=external_receipts.end())receipt->second=available?++next_external_receipt:0;
    if(!head)return;
    head->receipt=receipt==external_receipts.end()?0:receipt->second;
    const auto found=external_admission.find(node);
    if(found!=external_admission.end() && found->second.first==head)found->second.clock_turn=true;
}
void SourceIngress::note_available_external(domain::NodeId node,ExternalInput& input,const frames::View& frame) {
    input.failed=false;state.statuses.remove(external_status(node,input.port));
    input.stamp=frame.stamp;input.stamp.stream_id={};
    if(!adjust_external_interval(input,frame.stamp)) {
        input.failed=true;state.statuses[external_status(node,input.port)]={State::Failed,QStringLiteral("Source clock exhausted"),state.revision};
    }
    input.missing=false;input.initial=false;
}
void SourceIngress::advance_clocks() {
        core::perf::Scope clock_tick(core::perf::Stage::NumericClockTick);
        std::lock_guard lock(mutex);if(execution.admission_closed()||!executor.running())return;
        const auto now=steady_ns();
        // Reclaim queued PCM alongside clock work with one block per input.
        // Capture callbacks share this bounded drain after each accepted packet.
        drain_capture_turn();
        resume_capture_after_ready();
        advance_sample_clocks(now);
        advance_missing_inputs(now);
        advance_failed_sources(now);
    }
void SourceIngress::advance_sample_clocks(std::uint64_t now) {
    for(auto& [id,clock]:clocks)advance_sample_clock(id,clock,now);
}
frames::Stamp SourceIngress::clock_frame_stamp(ClockInput& clock) {
        frames::Stamp stamp;stamp.sequence=stamp.source_sequence=++clock.sequence;
        stamp.producer_epoch=clock.producer_epoch;stamp.epoch=state.epoch;stamp.graph_revision=state.graph_revision;
        stamp.timestamp_ticks=stamp.sample_begin=std::int64_t(clock.next_sample);stamp.sample_count=clock.block;
        stamp.has_sample_interval=true;stamp.discontinuity=clock.next_sample==0;
    return stamp;
}
bool SourceIngress::emit_clock_frame(domain::NodeId id,ClockInput& clock) {
        if(clock.next_sample>std::uint64_t(INT64_MAX)-clock.block || clock.sequence==UINT64_MAX) {
            clock.failed=true;state.statuses[QStringLiteral("clock:%1").arg(id)]={State::Failed,QStringLiteral("Synchronization timeline exhausted"),state.revision};return false;
        }
        const auto stamp=clock_frame_stamp(clock);
        const auto result=Status(executor.process_frame_clock(id,stamp,{state.graph_revision,state.epoch},delivery.callbacks()));
        if(result==Status::would_block){--clock.sequence;return false;}
        if(result!=Status::ok) {
            clock.failed=true;state.statuses[QStringLiteral("clock:%1").arg(id)]={State::Failed,failure(result),state.revision};return false;
        }
        state.statuses.remove(QStringLiteral("clock:%1").arg(id));clock.next_sample+=clock.block;
    return true;
}
void SourceIngress::advance_sample_clock(domain::NodeId id,ClockInput& clock,std::uint64_t now) {
    if(clock.failed)return;
    const auto elapsed=now-clock.origin_ns;
    const auto target=elapsed/1000000000*clock.rate+elapsed%1000000000*clock.rate/1000000000;
    std::size_t iterations=0;
    while(clock.next_sample<=target && clock.block<=target-clock.next_sample && iterations++<32) {
        if(!emit_clock_frame(id,clock))break;
    }
    clock.lag_samples=target>clock.next_sample?target-clock.next_sample:0;
    clock.max_lag_samples=std::max(clock.max_lag_samples,clock.lag_samples);
    if(iterations>32)++clock.catchup_limits;
}
void SourceIngress::advance_missing_inputs(std::uint64_t now) {
    auto first=external_inputs.begin();
    while(first!=external_inputs.end()){
        const auto node=first->first.first;
        auto end=first;while(end!=external_inputs.end() && end->first.first==node)++end;
        advance_missing_node(node,first,end,now);
        first=end;
    }
}
void SourceIngress::advance_missing_node(domain::NodeId node,ExternalIterator first,ExternalIterator end,std::uint64_t now) {
    auto& admission=external_admission.find(node)->second;
    const bool yielded=yield_missing_turn(first,end);
    const bool waiting=admission.first!=nullptr;
    if(waiting ? !admission.clock_turn : yielded)return;
    // Under transport pressure, give one due lane a credit and then restore
    // the oldest eligible owning head. The cursor rotates across all due lanes.
    auto start=external_inputs.lower_bound({node,admission.next_clock_port});
    if(start==end)start=first;
    advance_missing_lanes(node,admission,{first,end,start},now,waiting);
}
bool SourceIngress::yield_missing_turn(ExternalIterator first,ExternalIterator end) {
    bool yielded=false;
    for(auto lane=first;lane!=end;++lane)yielded|=std::exchange(lane->second.yield_missing,false);
    return yielded;
}
void SourceIngress::advance_missing_lanes(domain::NodeId node,ExternalAdmission& admission,
    ExternalLaneOrder order,std::uint64_t now,bool waiting) {
    auto lane=order.start;
    do {
        if(advance_missing_input(node,lane->second,now,waiting?1:32)){
            admission.next_clock_port=domain::PortId(lane->first.second+1);
            admission.clock_turn=false;
            if(waiting)return;
        }
        if(++lane==order.end)lane=order.first;
    }while(lane!=order.start);
}
bool SourceIngress::advance_missing_input(domain::NodeId node,ExternalInput& input,std::uint64_t now,std::size_t budget) {
    const auto before=input.ordinal,target=missing_target(input,now);
    while(input.ordinal<target && budget--){
        if(!emit_missing_frame(node,input))break;
    }
    return input.ordinal!=before && !input.failed;
}
static bool advance_stamp_value(std::int64_t& value,long double delta) {
    if(!std::isfinite(delta) || delta<0 || delta>=9223372036854775808.0L)return false;
    const auto increment=std::int64_t(delta);
    if(value>INT64_MAX-increment)return false;value+=increment;return true;
}
bool SourceIngress::advance_missing_stamp(domain::NodeId node,ExternalInput& input,std::uint64_t ordinal,frames::Stamp& stamp) {
    stamp.sequence+=ordinal;stamp.source_sequence=input.stamp.source_sequence;
    stamp.epoch=state.epoch;stamp.graph_revision=state.graph_revision;
    stamp.discontinuity=ordinal==1;stamp.available=true;
    const auto seconds=static_cast<long double>(ordinal)*input.cadence.numerator/input.cadence.denominator;
    const auto contract=frames::describe(input.contract);const auto& clock=std::get<frames::NumericContract>(contract).clock;
    if(!advance_stamp_value(stamp.timestamp_ticks,seconds*clock.tick_seconds.denominator/clock.tick_seconds.numerator) ||
        (stamp.has_sample_interval && (!advance_stamp_value(stamp.sample_begin,seconds*input.rate) ||
        stamp.sample_count>std::uint64_t(INT64_MAX) || stamp.sample_begin>INT64_MAX-std::int64_t(stamp.sample_count)))) {
        return record_missing_clock_failure(node,input,QStringLiteral("Source clock exhausted"));
    }
    return true;
}
bool SourceIngress::emit_missing_frame(domain::NodeId node,ExternalInput& input) {
    auto stamp=input.stamp;const auto ordinal=++input.ordinal;
    if(ordinal>UINT64_MAX-stamp.sequence)return record_missing_clock_failure(node,input,QStringLiteral("Source clock exhausted"));
    if(!advance_missing_stamp(node,input,ordinal,stamp))return false;
    const auto result=Status(executor.advance_missing_port_frame(node,input.port,stamp,{state.graph_revision,state.epoch},delivery.callbacks()));
    if(result==Status::would_block){--input.ordinal;return false;}
    if(result!=Status::ok)return record_missing_clock_failure(node,input,failure(result));
    ++input.zero_frames;
    return true;
}
bool SourceIngress::record_missing_clock_failure(domain::NodeId node,ExternalInput& input,QString error) {
    input.failed=true;
    state.statuses[external_status(node,input.port)]={State::Failed,std::move(error),state.revision};
    return false;
}
void SourceIngress::catch_up_failed_source(CaptureInput& input,std::uint64_t target) {
    if(input.retry_stamp || input.packets.stats().queued_samples)return;
    if(input.filled){input.dropped_samples+=input.filled;input.filled=0;input.gap=true;}
    for(std::size_t iterations=0;iterations<32 && input.next_sample<=target && input.block<=target-input.next_sample;++iterations) {
        if(!emit_failed_source_frame(input))break;
    }
}
void SourceIngress::advance_failed_sources(std::uint64_t now) {
        for(auto& input:inputs) {
            const auto source=source_states.find(input.node);
            const bool failed=source!=source_states.end() && source->second.state==State::Failed;
            if(failed)advance_failed_source(input,now);
        }
    }
bool SourceIngress::emit_failed_source_frame(CaptureInput& input) {
    if(input.next_sample>std::uint64_t(INT64_MAX)-input.block || input.sequence==UINT64_MAX) {
        state.statuses[external_status(input.node,input.port)]={State::Failed,QStringLiteral("Source clock exhausted"),state.revision};return false;
    }
    const auto stamp=input_stamp(input,std::int64_t(input.next_sample),input.block,input.gap||!input.synthetic);
    std::fill(input.bytes.begin(),input.bytes.end(),std::byte{});
    const frames::NumericView numeric{input.contract,input.bytes,frames::PlaneLayouts(input.planes),{input.block,1}};
    const auto status=process(input.node,{stamp,numeric},input.port);
    if(status==Status::would_block)return false;
    if(status!=Status::ok){state.statuses[external_status(input.node,input.port)]={State::Failed,failure(status),state.revision};return false;}
    ++input.sequence;input.next_sample+=input.block;input.synthetic=true;input.gap=false;
    return true;
}
void SourceIngress::advance_failed_source(CaptureInput& input,std::uint64_t now) {
            const auto rate=input.contract.clock.sample_rate;
            if(!input.clock_origin_ns)input.clock_origin_ns=now;
            const auto elapsed=now-input.clock_origin_ns;
            const auto due=elapsed/1000000000*rate+(elapsed%1000000000)*rate/1000000000;
            // A failing source advances its accepted local fallback grid, never claims
            // synchronization with the absent hardware clock.
            if(due>UINT64_MAX-input.clock_base_sample) {
                state.statuses[QStringLiteral("input:%1").arg(input.node)]={State::Failed,QStringLiteral("Source clock exhausted"),state.revision};return;
            }
            const auto target=input.clock_base_sample+due;
            catch_up_failed_source(input,target);
    }
void SourceIngress::stop_sources(){
        {std::lock_guard lock(mutex);source_tokens.clear();source_states.clear();}
        for(auto& [node,source]:sources)source.source->stop();sources.clear();
    }
void SourceIngress::update_capture_status() {
        ComponentStatus aggregate{State::Stopped,{},state.revision};
        if(capture_requested && !inputs.empty()) {
            aggregate.state=State::Running;
            for(const auto& input:inputs) {
                const auto found=source_states.find(input.node);
                if(found!=source_states.end() && found->second.state==State::Failed) {
                    aggregate.state=State::Failed;
                    if(!aggregate.error.isEmpty())aggregate.error+='\n';
                    aggregate.error+=QStringLiteral("%1: %2").arg(input.node).arg(found->second.error);
                } else if(aggregate.state!=State::Failed &&
                    (found==source_states.end() || found->second.state!=State::Running))aggregate.state=State::Starting;
            }
        }
        state.statuses[QStringLiteral("capture")]=std::move(aggregate);
    }
void SourceIngress::source_status(domain::NodeId node,std::uint64_t fence,bool running,const QString& error) {
        {std::lock_guard lock(mutex);const auto token=source_tokens.find(node);if(token==source_tokens.end() || token->second!=fence)return;
            const auto previous=source_states.find(node);
            const bool newly_failed=!running && (previous==source_states.end() || previous->second.state!=State::Failed);
            source_states[node]={running?State::Running:State::Failed,error,state.revision};
            update_capture_status();
            if(newly_failed)mark_source_inputs_failed(node);
        }
        if(snapshot_changed)snapshot_changed();
    }
void SourceIngress::mark_source_inputs_failed(domain::NodeId node) {
    for(auto& input:inputs)if(input.node==node) {
        // Keep the valid prefix ahead of the first fallback interval.
        if(!input.clock_origin_ns)input.clock_origin_ns=steady_ns();
    }
}
void SourceIngress::reconcile_sources() {
        const auto needed=needed_sources();
        reconcile_existing_sources(needed);
        start_needed_sources(needed);
        reproject_failed_sources();
        {std::lock_guard lock(mutex);update_capture_status();}
    }
SourceIngress::NeededSources SourceIngress::needed_sources() {
        NeededSources needed;
        {std::lock_guard lock(mutex);
            if(capture_requested)for(const auto& input:inputs)needed.emplace(input.node,std::pair{input.source,input.configuration});
            std::erase_if(source_tokens,[&](const auto& value){return !needed.contains(value.first);});
            std::erase_if(source_states,[&](const auto& value){return !needed.contains(value.first);});}
        return needed;
    }
bool SourceIngress::reconfigure_source(decltype(sources)::iterator it,const NeededSources& needed) {
        const auto next=needed.find(it->first);
        if(next==needed.end() || next->second.first!=it->second.kind ||
           !it->second.source->reconfigure_live(next->second.second))return false;
        {std::lock_guard lock(mutex);
            for(auto& input:inputs)if(input.node==it->first &&
                (!input.producer_epoch || input.source!=AudioSourceKind::TestSignal)) {
                input.producer_epoch=state.epoch+(++capture_fence);
                input.filled=0;input.gap=true;
            }
        }
        it->second.configuration=next->second.second;
        return true;
    }
void SourceIngress::reconcile_existing_sources(const NeededSources& needed) {
        for(auto it=sources.begin();it!=sources.end();) {
            const auto next=needed.find(it->first);
            if(next!=needed.end() && next->second.first==it->second.kind && next->second.second==it->second.configuration){++it;continue;}
            if(reconfigure_source(it,needed)){++it;continue;}
            {std::lock_guard lock(mutex);source_tokens.erase(it->first);source_states.erase(it->first);}
            it->second.source->stop();it=sources.erase(it);
        }
    }
std::uint64_t SourceIngress::start_source_fence(domain::NodeId node,bool available) {
        std::lock_guard lock(mutex);const auto fence=++capture_fence;source_tokens[node]=fence;
        if(available)source_states[node]={State::Starting,{},state.revision};
        for(auto& input:inputs)if(input.node==node){input.producer_epoch=state.epoch+fence;input.filled=0;}
        return fence;
    }
void SourceIngress::start_needed_sources(const NeededSources& needed) {
        for(const auto& [node,settings]:needed) {
            if(sources.contains(node))continue;
            start_source(node,settings.first,settings.second);
        }
    }
void SourceIngress::start_source(domain::NodeId node,AudioSourceKind kind,const QJsonObject& settings) {
            auto source=factory(kind);
            if(!source){const auto fence=start_source_fence(node,false);
                source_status(node,fence,false,QStringLiteral("Capture source unavailable"));return;}
            source->configure(settings);
            const auto fence=start_source_fence(node,true);
            source->set_audio_handler([this,node,fence](const AudioFrame& frame){capture(node,fence,frame);});
            source->set_status_handler([this,node,fence](bool running,QString error){
                QMetaObject::invokeMethod(&owner,[this,node,fence,running,error=std::move(error)]{
                    source_status(node,fence,running,error);},Qt::QueuedConnection);});
            source->set_lifecycle_handler([this,node,fence](bool ready,std::uint64_t,QString error){
                QMetaObject::invokeMethod(&owner,[this,node,fence,ready,error=std::move(error)]{
                    source_status(node,fence,ready,error);},Qt::QueuedConnection);});
            source->start();sources.emplace(node,ActiveSource{kind,settings,std::move(source)});
    }
void SourceIngress::reproject_failed_sources() {
        // A compatible Apply or newly admitted preview demand can expose a
        // retained failed source without reopening it or receiving a callback.
        struct FailedSource {domain::NodeId node;std::uint64_t fence;QString error;};
        std::vector<FailedSource> failed;
        {std::lock_guard lock(mutex);for(const auto& [node,status]:source_states)
            if(capture_requested&&status.state==State::Failed)if(const auto token=source_tokens.find(node);token!=source_tokens.end())
                failed.push_back({node,token->second,status.error});}
        for(const auto& source:failed)source_status(source.node,source.fence,false,source.error);
    }
}
