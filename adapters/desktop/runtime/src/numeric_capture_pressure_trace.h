#pragma once
#include "numeric_capture_dispatch_witness.h"
#include "numeric_engine_execution.h"
#include <dataflow_runtime/pcm_packet_queue.h>
#include <graph_core/frame_runtime.h>
#include <QDebug>
#include <QDir>
#include <QStringList>
#include <QTemporaryFile>
#include <QTextStream>
#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace pipeline::numeric_engine_detail {
namespace frames = graph_core::frames;
// Pressure calls are serialized by the engine mutex, except the dedicated
// dispatch witness. The engine stops capture before destroying ingress.
class NumericCapturePressureTrace {
public:
    using RetryState=dataflow_runtime::SourceRetryState;
    struct CoreWitness {
        std::uint64_t sampled_ns=0,terminal=0,not_accepted=0;
        std::size_t active_ingress=0,ready=0,waiting_routes=0;
    };
    struct Witness {
        std::size_t queued_samples=0,queued_packets=0;
        std::uint64_t overflows=0,dropped=0;
        CoreWitness core;
    };
    struct Drain {
        std::uint64_t posted=0,entered=0,locked=0;
    };
    struct SubmitTime {
        std::uint64_t started=0,finished=0;
    };
    using QueueStats=dataflow_runtime::PcmPacketQueueStats;
    struct OriginKey {
        domain::NodeId node=-1;
        domain::PortId port=0;
        std::uint64_t epoch=0,revision=0,producer_epoch=0,generation=0;
        bool operator==(const OriginKey&) const noexcept=default;
    };
    struct OverflowTrigger {
        std::uint64_t at=0;
        std::optional<std::size_t> episode;
        unsigned holds=0;
    };
    using DownstreamNodes=std::array<domain::NodeId,2>;
    static std::unique_ptr<NumericCapturePressureTrace> prepare(QObject& owner) {
        auto directory=qEnvironmentVariable("BARELIEF_CAPTURE_PRESSURE_TRACE_DIR");
        if(directory.isEmpty())return {};
        const bool origin=qEnvironmentVariableIntValue("BARELIEF_CAPTURE_PRESSURE_ORIGIN")==1;
        auto trace=std::make_unique<NumericCapturePressureTrace>(std::move(directory),
            qEnvironmentVariableIntValue("BARELIEF_CAPTURE_PRESSURE_RECORDS")==1,origin,read_downstream_nodes(origin));
        if(origin && qEnvironmentVariableIntValue("BARELIEF_CAPTURE_PRESSURE_DISPATCH")==1)
            trace->dispatch_=std::make_unique<DispatchTrace>(owner);
        return trace;
    }
    explicit NumericCapturePressureTrace(QString directory,bool records,bool origin=false,DownstreamNodes downstream={-1,-1})
        :directory_(std::move(directory)),downstream_nodes_(downstream) {
        if(records)record_samples_.reserve(record_sample_limit);
        if(origin)origins_.reserve(origin_limit);
        if(origin && downstream_nodes_.front()>=0){
            downstream_samples_.reserve(downstream_sample_limit);
            downstream_episode_fences_.resize(rows_.size());
        }
    }
    ~NumericCapturePressureTrace() {
        if(dispatch_)dispatch_->witness.disconnect();
        write_csv();
        if(record_samples_.capacity())write_records_csv();
        if(origin_enabled())write_origins_csv();
        if(downstream_enabled())write_downstream_csv();
        if(dispatch_)write_dispatch_csv(*dispatch_);
    }
    bool origin_enabled() const noexcept {return origins_.capacity()!=0;}
    bool downstream_enabled() const noexcept {return downstream_samples_.capacity()!=0;}

    CoreWitness core_witness(const dataflow_runtime::GraphExecutor& executor) noexcept {
        const auto now=steady_ns();
        // Full scheduler diagnostics visit task records. Sample them at
        // bounded intervals and keep their timestamp separate from PCM state.
        if(!core_.sampled_ns || now-core_.sampled_ns>=250000000) {
            const auto stats=executor.scheduler_diagnostics();
            core_={now,stats.terminal,stats.not_accepted,stats.active_ingress,stats.ready,stats.waiting_result_routes};
        }
        return core_;
    }
    std::optional<std::size_t> hold(domain::NodeId node,domain::PortId port,const frames::Stamp& stamp,
                                    Status status,std::uint64_t finished,Witness witness) noexcept {
        const auto index=count_++;
        if(index>=rows_.size())return {};
        auto& row=rows_[index];
        row.node=node;row.port=port;row.epoch=stamp.epoch;row.revision=stamp.graph_revision;
        row.producer_epoch=stamp.producer_epoch;row.generation=stamp.generation;
        row.sequence=stamp.sequence;row.sample_begin=stamp.sample_begin;row.sample_count=stamp.sample_count;
        row.held_ns=finished;row.initial_status=int(status);row.initial=witness;
        row.closed_drains_at_hold=row.closed_drains_at_end=closed_drains_;
        return index;
    }
    RetryState probe(std::size_t index,domain::NodeId node,domain::PortId port,const frames::Stamp& stamp,
                     const dataflow_runtime::GraphExecutor& executor) noexcept {
        auto& row=rows_[index];
        const bool records=record_samples_.capacity()!=0;
        if(records && row.owner_samples<episode_sample_limit && record_samples_.size()<record_sample_limit)
            return probe_records(index,node,port,stamp,executor);
        const auto state=executor.source_retry_state(node,port,stamp);
        note_probe(row,state,steady_ns());
        observe_downstream_credit(index,stamp,state,executor);
        if(records && state==RetryState::TaskCredit){++row.owner_unsampled_probes;++owner_unsampled_probes_;}
        return state;
    }
    void submit(std::size_t index,const frames::Stamp& stamp,const frames::Submission& submitted,
                SubmitTime time,Witness witness) noexcept {
        auto& row=rows_[index];
        if(!row.first_submit_ns){row.first_submit_ns=time.started;row.first_drain=drain_;}
        ++row.resubmissions;
        row.last_submit_ns=time.started;row.last_submit_done_ns=time.finished;
        row.submit_epoch=stamp.epoch;row.submit_revision=stamp.graph_revision;
        row.last_status=int(submitted.status);row.final=witness;
        row.closed_drains_at_end=closed_drains_;
        row.outcome=submitted.admission==frames::Admission::Accepted?"accepted":
            submitted.admission==frames::Admission::Rejected?"rejected":"retained";
    }
    void abandon(std::size_t index,Witness witness) noexcept {
        auto& row=rows_[index];
        row.outcome="timeline_changed";row.abandoned_ns=steady_ns();
        row.closed_drains_at_end=closed_drains_;row.final=witness;
    }
    void begin_drain(Drain drain) noexcept {drain_=drain;}
    void end_drain() noexcept {drain_={};}
    void closed_drain() noexcept {++closed_drains_;}
    void origin_post(std::uint64_t posted) noexcept {
        if(origin_enabled())origin_owner_.posted=posted;
    }
    void dispatch_callback_entry(std::uint64_t posted,std::uint64_t entered) noexcept {
        if(dispatch_)dispatch_->witness.callback_entry(posted,entered);
    }
    void origin_enter(std::uint64_t posted,std::uint64_t entered,unsigned holds) noexcept {
        if(!origin_enabled())return;
        origin_owner_.entered={posted,entered,steady_ns()};
        origin_owner_.entered_holds=holds;
    }
    void origin_drain_turn() noexcept {
        if(!origin_enabled())return;
        if(drain_.locked)origin_open_drain(drain_.locked,"queued");
        else origin_open_drain(steady_ns(),"clock");
    }
    void origin_visit(const OriginKey& key) noexcept {
        if(auto* row=find_origin(key))row->last_visit=steady_ns();
    }
    void origin_offer(const OriginKey& key,const frames::Stamp& stamp,const QueueStats& queue,unsigned holds) noexcept {
        auto* row=origin_row(key);
        if(row && !row->offer.at)row->offer=origin_event(*row,stamp,steady_ns(),queue,holds);
    }
    std::uint64_t origin_overflow(const OriginKey& key,const frames::Stamp& stamp,const QueueStats& before,
                                 const QueueStats& after,unsigned holds) noexcept {
        auto* row=find_origin(key);
        if(!row || row->overflow.at)return 0;
        row->overflow=origin_event(*row,stamp,steady_ns(),before,holds);
        row->overflow.after=after;
        row->overflow.status=int(Status::exhausted);
        if(dispatch_)record_dispatch_overflow(key,row->overflow.at);
        return row->overflow.at;
    }
    void downstream_overflow(const OriginKey& key,const frames::Stamp& offered,OverflowTrigger trigger,
                             const std::optional<frames::Stamp>& head,const dataflow_runtime::GraphExecutor& executor) noexcept {
        DownstreamEvent event{key,"first_overflow",trigger.at,offered.sequence,trigger.episode,{},{},trigger.holds};
        if(head){
            event.head_sequence=head->sequence;
            event.reason=executor.source_retry_state(key.node,key.port,*head);
        }
        retain_downstream(event,executor);
    }
    void origin_submit(const OriginKey& key,const frames::Stamp& stamp,const frames::Submission& submitted,
                       SubmitTime time,const QueueStats& queue,unsigned holds) noexcept {
        auto* row=origin_row(key);
        if(!row)return;
        if(!row->submit.at)row->submit=origin_submission(*row,stamp,submitted,time,queue,holds);
        row->last_submit=time.started;
        if(submitted.admission!=frames::Admission::Accepted)return;
        if(!row->accept.at){
            row->accept=origin_submission(*row,stamp,submitted,time,queue,holds);
            row->accept.at=time.finished;
        }
        row->last_accept=time.finished;
    }

private:
    static constexpr std::size_t origin_limit=64,downstream_sample_limit=2*origin_limit;
    static DownstreamNodes read_downstream_nodes(bool origin) {
        const auto text=qEnvironmentVariable("BARELIEF_CAPTURE_PRESSURE_OWNER_NODES");
        if(text.isEmpty())return {-1,-1};
        const auto parts=text.split(',');
        if(origin && parts.size()==2){
            bool first_ok=false,second_ok=false;
            const auto first=parts[0].toInt(&first_ok),second=parts[1].toInt(&second_ok);
            if(first_ok && second_ok && first>=0 && second>=0 && first!=second)return {first,second};
        }
        qWarning()<<"Capture-pressure owner nodes require ORIGIN=1 and two distinct nonnegative IDs";
        return {-1,-1};
    }
    struct DownstreamEvent {
        OriginKey key;
        const char* kind;
        std::uint64_t at,sequence;
        std::optional<std::size_t> episode;
        std::optional<std::uint64_t> head_sequence;
        std::optional<RetryState> reason;
        std::optional<unsigned> holds;
    };
    struct DownstreamSample {
        DownstreamEvent event;
        std::array<std::optional<dataflow_runtime::SourceResultWitness>,2> witnesses;
    };
    struct OriginOwner {
        std::uint64_t posted=0,open_drain=0;
        Drain entered;
        unsigned entered_holds=0;
        const char* open_driver="none";
    };
    struct OriginEvent {
        std::uint64_t at=0,submit_done=0,sequence=0,sample_count=0,last_visit=0,last_submit=0,last_accept=0;
        std::int64_t sample_begin=0;
        unsigned holds=0;
        int status=-1;
        const char* admission="none";
        QueueStats before{},after{};
        OriginOwner owner;
    };
    struct OriginRow {
        OriginKey key;
        std::uint64_t last_visit=0,last_submit=0,last_accept=0;
        bool downstream_credit=false;
        OriginEvent offer,submit,accept,overflow;
    };
    struct DispatchSample {
        OriginKey key;
        std::uint64_t overflow_ns=0,pending_post_ns=0;
        bool attached=false;
        NumericCaptureDispatchWitness::Snapshot point;
    };
    struct DispatchTrace {
        explicit DispatchTrace(QObject& owner):witness(owner){samples.reserve(origin_limit);}
        NumericCaptureDispatchWitness witness;
        std::vector<DispatchSample> samples;
    };
    void record_dispatch_overflow(const OriginKey& key,std::uint64_t overflow) noexcept {
        auto& witness=dispatch_->witness;
        // Exactly one overflow is retained per origin row, whose capacity is fixed.
        dispatch_->samples.push_back({key,overflow,origin_owner_.posted,witness.attached(),witness.observe(overflow)});
    }
    static const char* dispatch_entry_relation(const DispatchSample& row) noexcept {
        using Quality=NumericCaptureDispatchWitness::Quality;
        if(row.point.quality!=Quality::Coherent)return "unknown";
        if(!row.pending_post_ns)return "no_post";
        if(!row.point.entry_post_ns)return "no_entry_observed";
        if(row.point.entry_post_ns==row.pending_post_ns)return "matching";
        return row.point.entry_post_ns<row.pending_post_ns?"earlier":"newer";
    }
    static void write_dispatch_sample(QTextStream& stream,const DispatchSample& row) {
        static constexpr std::array edges{"none","about_to_block","awake"};
        static constexpr std::array qualities{"coherent","empty","concurrent","crossed_trigger"};
        const auto& key=row.key;
        const auto& point=row.point;
        stream<<key.node<<','<<key.port<<','<<key.epoch<<','<<key.revision<<','<<key.producer_epoch<<','<<key.generation
              <<','<<row.overflow_ns<<','<<row.pending_post_ns<<','<<int(row.attached);
        stream<<','<<point.sampled_ns<<','<<qualities[std::size_t(point.quality)]<<','<<point.about_to_block_ns
              <<','<<point.awake_ns<<','<<edges[std::size_t(point.last_edge)];
        stream<<','<<point.entry_post_ns<<','<<point.entry_ns<<','<<dispatch_entry_relation(row)<<'\n';
    }
    void write_dispatch_csv(const DispatchTrace& dispatch) const {
        QTemporaryFile output(QDir(directory_).filePath("capture-dispatch-XXXXXX.csv"));
        if(!output.open()){qWarning()<<"Could not open capture-dispatch trace:"<<output.errorString();return;}
        QTextStream stream(&output);
        stream<<"node,port,epoch,revision,producer_epoch,generation,overflow_ns,last_post_ns,dispatcher_attached,"
            "sampled_ns,quality,about_to_block_ns,awake_ns,last_edge,entry_post_ns,entry_ns,entry_relation\n";
        for(const auto& row:dispatch.samples)write_dispatch_sample(stream,row);
        stream.flush();
        if(stream.status()!=QTextStream::Ok || !output.flush()){
            qWarning()<<"Could not write capture-dispatch trace:"<<output.errorString();return;
        }
        output.setAutoRemove(false);
        qInfo()<<"Capture-dispatch trace:"<<output.fileName()<<"overflows:"<<dispatch.samples.size()
               <<"dispatcher attached:"<<dispatch.witness.attached()<<"origin omitted lookups:"<<origin_omitted_lookups_;
    }
    void origin_open_drain(std::uint64_t time,const char* driver) noexcept {
        origin_owner_.open_drain=time;
        origin_owner_.open_driver=driver;
    }
    OriginRow* find_origin(const OriginKey& key) noexcept {
        const auto row=std::find_if(origins_.begin(),origins_.end(),[&](const auto& value){return value.key==key;});
        return row==origins_.end()?nullptr:&*row;
    }
    OriginRow* origin_row(const OriginKey& key) noexcept {
        if(auto* row=find_origin(key))return row;
        if(origins_.size()==origin_limit){++origin_omitted_lookups_;return nullptr;}
        auto& row=origins_.emplace_back();
        row.key=key;
        return &row;
    }
    OriginEvent origin_event(const OriginRow& row,const frames::Stamp& stamp,std::uint64_t time,
                             const QueueStats& queue,unsigned holds) const noexcept {
        OriginEvent event;
        event.at=time;event.sequence=stamp.sequence;event.sample_begin=stamp.sample_begin;event.sample_count=stamp.sample_count;
        event.holds=holds;event.before=event.after=queue;event.owner=origin_owner_;
        event.last_visit=row.last_visit;event.last_submit=row.last_submit;event.last_accept=row.last_accept;
        return event;
    }
    OriginEvent origin_submission(const OriginRow& row,const frames::Stamp& stamp,const frames::Submission& submitted,
                                  SubmitTime time,const QueueStats& queue,unsigned holds) const noexcept {
        auto event=origin_event(row,stamp,time.started,queue,holds);
        event.submit_done=time.finished;
        event.status=int(submitted.status);
        event.admission=submitted.admission==frames::Admission::Accepted?"accepted":
            submitted.admission==frames::Admission::Rejected?"rejected":"retained";
        return event;
    }
    static void write_origin_queue(QTextStream& stream,const QueueStats& queue) {
        stream<<','<<queue.queued_samples<<','<<queue.queued_packets<<','<<queue.overflow_packets<<','<<queue.dropped_samples;
    }
    static void write_origin_owner(QTextStream& stream,const OriginOwner& owner) {
        stream<<','<<owner.posted<<','<<owner.entered.posted<<','<<owner.entered.entered<<','<<owner.entered.locked
              <<','<<owner.entered_holds<<','<<owner.open_drain<<','<<owner.open_driver;
    }
    static void write_origin_event(QTextStream& stream,const OriginKey& key,const char* kind,const OriginEvent& event) {
        if(!event.at)return;
        stream<<kind<<','<<key.node<<','<<key.port<<','<<key.epoch<<','<<key.revision<<','<<key.producer_epoch<<','<<key.generation
              <<','<<event.at<<','<<event.submit_done<<','<<event.sequence<<','<<event.sample_begin<<','<<event.sample_count
              <<','<<event.holds<<','<<event.status<<','<<event.admission;
        write_origin_owner(stream,event.owner);
        stream<<','<<event.last_visit<<','<<event.last_submit<<','<<event.last_accept
              <<','<<event.before.capacity_samples<<','<<event.before.capacity_packets;
        write_origin_queue(stream,event.before);write_origin_queue(stream,event.after);
        stream<<'\n';
    }
    static void write_origin_rows(QTextStream& stream,const OriginRow& row) {
        write_origin_event(stream,row.key,"first_offer",row.offer);
        write_origin_event(stream,row.key,"first_submit",row.submit);
        write_origin_event(stream,row.key,"first_accept",row.accept);
        write_origin_event(stream,row.key,"first_overflow",row.overflow);
    }
    void write_origins_csv() const {
        QTemporaryFile output(QDir(directory_).filePath("capture-origin-XXXXXX.csv"));
        if(!output.open()){qWarning()<<"Could not open capture-origin trace:"<<output.errorString();return;}
        QTextStream stream(&output);
        // Admission bits: Command=1, Graph=2, Shutdown=8, ComputeUnavailable=16.
        // The post/entered/open clocks cover the engine; source visit/submit/accept use the row's fence.
        stream<<"event,node,port,epoch,revision,producer_epoch,generation,event_ns,submit_done_ns,sequence,sample_begin,sample_count,"
            "admission_hold_mask,status,admission,engine_last_post_ns,engine_last_entered_post_ns,engine_last_enter_ns,"
            "engine_last_lock_ns,engine_last_entered_hold_mask,engine_last_open_drain_ns,engine_last_open_driver,"
            "source_last_visit_ns,source_last_submit_ns,source_last_accept_ns,capacity_samples,capacity_packets,"
            "queued_samples_before,queued_packets_before,overflows_before,queue_dropped_before,"
            "queued_samples_after,queued_packets_after,overflows_after,queue_dropped_after\n";
        for(const auto& row:origins_)write_origin_rows(stream,row);
        stream.flush();
        if(stream.status()!=QTextStream::Ok || !output.flush()){
            qWarning()<<"Could not write capture-origin trace:"<<output.errorString();return;
        }
        output.setAutoRemove(false);
        qInfo()<<"Capture-origin trace:"<<output.fileName()<<"fences:"<<origins_.size()
               <<"omitted lookups:"<<origin_omitted_lookups_;
    }
    static constexpr std::size_t record_sample_limit=4096,episode_sample_limit=8;
    struct RecordSample {
        std::size_t episode=0;
        std::uint64_t time=0;
        dataflow_runtime::SourceResultWitness witness;
    };
    static constexpr std::array reason_names{
        "ready","inactive","invalid_source","servicing","history_fence","resume_barrier","terminal_credit","task_credit"
    };
    static_assert(reason_names.size()==std::size_t(RetryState::TaskCredit)+1);
    struct Row {
        domain::NodeId node=-1;
        domain::PortId port=0;
        std::uint64_t epoch=0,revision=0,producer_epoch=0,generation=0,sequence=0,sample_count=0;
        std::int64_t sample_begin=0;
        std::uint64_t held_ns=0,last_blocked_ns=0,first_ready_ns=0,first_submit_ns=0,last_submit_ns=0,last_submit_done_ns=0,abandoned_ns=0;
        std::uint64_t first_probe_ns=0,last_probe_ns=0,resubmissions=0,submit_epoch=0,submit_revision=0;
        std::uint64_t closed_drains_at_hold=0,closed_drains_at_end=0;
        int initial_status=0,last_status=0;
        const char* outcome="retained";
        Witness initial,final;
        Drain first_drain;
        RetryState last_state=RetryState::Ready;
        std::array<std::uint64_t,reason_names.size()> reason_probes{},reason_ns{};
        std::optional<std::size_t> last_record_sample;
        std::size_t owner_samples=0,owner_unsampled_probes=0;
    };
    static void note_probe(Row& row,RetryState state,std::uint64_t now) noexcept {
        // Attribute intervals to the preceding observation. Transitions
        // between probes are unknown.
        if(row.last_probe_ns)row.reason_ns[std::size_t(row.last_state)]+=now-row.last_probe_ns;
        else row.first_probe_ns=now;
        row.last_probe_ns=now;row.last_state=state;
        ++row.reason_probes[std::size_t(state)];
        if(state!=RetryState::Ready){row.last_blocked_ns=now;return;}
        if(!row.first_ready_ns)row.first_ready_ns=now;
    }
    void observe_downstream_credit(std::size_t index,const frames::Stamp& stamp,RetryState state,
                                   const dataflow_runtime::GraphExecutor& executor) noexcept {
        if(!downstream_enabled() || state!=RetryState::TaskCredit)return;
        auto& row=rows_[index];
        const std::array delivery{stamp.graph_revision,stamp.epoch};
        if(downstream_episode_fences_[index]==delivery)return;
        downstream_episode_fences_[index]=delivery;
        const OriginKey key{row.node,row.port,stamp.epoch,stamp.graph_revision,stamp.producer_epoch,stamp.generation};
        auto* origin=find_origin(key);
        if(!origin){++downstream_missing_origins_;return;}
        if(origin->downstream_credit)return;
        origin->downstream_credit=true;
        retain_downstream({key,"first_task_credit",row.last_probe_ns,stamp.sequence,index,stamp.sequence,state,{}},executor);
    }
    void retain_downstream(const DownstreamEvent& event,const dataflow_runtime::GraphExecutor& executor) noexcept {
        if(downstream_samples_.size()==downstream_sample_limit){++downstream_skipped_;return;}
        auto& sample=downstream_samples_.emplace_back(DownstreamSample{event,{}});
        for(std::size_t at=0;at<downstream_nodes_.size();++at)
            sample.witnesses[at]=executor.result_witness(downstream_nodes_[at]);
    }
    RetryState probe_records(std::size_t index,domain::NodeId node,domain::PortId port,const frames::Stamp& stamp,
                            const dataflow_runtime::GraphExecutor& executor) noexcept {
        auto& row=rows_[index];
        dataflow_runtime::SourceResultWitness witness;
        const auto state=executor.source_retry_state(node,port,stamp,&witness);
        const auto now=steady_ns();
        note_probe(row,state,now);
        if(state==RetryState::TaskCredit)retain_record_sample(index,now,witness);
        observe_downstream_credit(index,stamp,state,executor);
        return state;
    }
    void retain_record_sample(std::size_t index,std::uint64_t now,
                              const dataflow_runtime::SourceResultWitness& witness) noexcept {
        auto& row=rows_[index];
        if(row.last_record_sample && record_samples_[*row.last_record_sample].witness==witness)return;
        row.last_record_sample=record_samples_.size();++row.owner_samples;
        record_samples_.push_back({index,now,witness});
    }
    static void write_key(QTextStream& stream,std::size_t key) {
        if(key!=std::size_t(-1))stream<<key;
    }
    static const char* phase_name(dataflow_runtime::SourceResultPhase phase) noexcept {
        static constexpr std::array names{"free","pending","computing","finished","routing","retained"};
        return names[std::size_t(phase)];
    }
    static const char* work_name(dataflow_runtime::TaskWorkState work) noexcept {
        static constexpr std::array names{"none","waiting","ready","running","finished","cancelling","awaiting_ack"};
        return names[std::size_t(work)];
    }
    static void write_record(QTextStream& stream,domain::NodeId node,const dataflow_runtime::SourceResultRecord& record) {
        stream<<"record,"<<record.slot<<','<<record.slot<<','<<node<<','<<record.ingress_port<<",,"
              <<phase_name(record.phase)<<','<<work_name(record.work)<<','<<record.published<<','<<record.event<<','<<record.invocation<<',';
        write_key(stream,record.wait_key);
        stream<<','<<record.wait_node<<",,"<<record.readers<<','<<record.ring_readers<<",,"
              <<record.epoch<<','<<record.revision<<','<<record.producer_epoch<<','<<record.generation<<','<<record.sequence
              <<','<<record.timestamp_ticks<<','<<record.sample_begin<<','<<record.sample_count
              <<','<<record.has_sample_interval<<','<<record.discontinuity<<'\n';
    }
    static void write_link(QTextStream& stream,const dataflow_runtime::SourceResultLink& link) {
        static constexpr std::array kinds{"route_pending","route_causal_wait","route_result_wait","task_reader","projection_reader"};
        stream<<kinds[std::size_t(link.kind)]<<','<<link.owner_slot<<','<<link.slot<<','<<link.node<<',';
        if(link.port)stream<<*link.port;
        stream<<','<<link.lane<<',';
        if(link.kind==dataflow_runtime::SourceResultLinkKind::TaskReader)stream<<phase_name(link.phase);
        stream<<','<<work_name(link.work)<<",,,"<<link.invocation<<',';
        write_key(stream,link.wait_key);
        stream<<','<<link.wait_node<<',';
        write_key(stream,link.workspace_wait_key);
        stream<<",,,"<<link.ring_reader<<",,,,,,,,,,\n";
    }
    static void write_sample_prefix(QTextStream& stream,const Row& row,const RecordSample& sample) {
        const auto& witness=sample.witness;
        stream<<sample.episode<<','<<row.node<<','<<row.port<<','<<row.epoch<<','<<row.revision<<','<<row.sequence<<','
              <<sample.time<<','<<witness.occupied<<','<<std::min(witness.occupied,witness.records.size())<<','
              <<witness.links_used<<','<<witness.links_truncated<<','<<row.owner_unsampled_probes<<',';
    }
    void write_record_sample(QTextStream& stream,const RecordSample& sample) const {
        const auto& row=rows_[sample.episode];
        const auto& witness=sample.witness;
        for(std::size_t i=0;i<std::min(witness.occupied,witness.records.size());++i) {
            write_sample_prefix(stream,row,sample);write_record(stream,row.node,witness.records[i]);
        }
        for(std::size_t i=0;i<witness.links_used;++i) {
            write_sample_prefix(stream,row,sample);write_link(stream,witness.links[i]);
        }
    }
    static constexpr char record_columns[]="kind,owner_slot,subject_id,node,port,lane,phase,work_state,"
        "published,event,invocation,wait_key,wait_node,workspace_wait_key,readers,ring_readers,ring_reader,epoch,"
        "revision,producer_epoch,generation,sequence,timestamp_ticks,sample_begin,sample_count,has_sample_interval,discontinuity";
    static void write_downstream_retry(QTextStream& stream,const DownstreamEvent& event) {
        if(event.episode)stream<<*event.episode;
        stream<<',';
        if(event.head_sequence)stream<<*event.head_sequence;
        stream<<',';
        if(event.reason)stream<<reason_names[std::size_t(*event.reason)];
        stream<<',';
        if(event.holds)stream<<*event.holds;
    }
    static void write_downstream_prefix(QTextStream& stream,const DownstreamEvent& event,domain::NodeId node,
                                        const std::optional<dataflow_runtime::SourceResultWitness>& witness) {
        const auto& key=event.key;
        stream<<event.kind<<','<<event.at<<','<<key.node<<','<<key.port<<','<<key.epoch<<','<<key.revision
              <<','<<key.producer_epoch<<','<<key.generation<<','<<event.sequence<<',';
        write_downstream_retry(stream,event);
        stream<<','<<node<<','<<bool(witness)<<',';
        if(witness)stream<<witness->occupied<<','<<std::min(witness->occupied,witness->records.size())
                         <<','<<witness->links_used<<','<<witness->links_truncated;
        else stream<<",,,";
        stream<<',';
    }
    static void write_downstream_summary(QTextStream& stream) {
        stream<<"summary";
        for(const auto character:record_columns)if(character==',')stream<<',';
        stream<<'\n';
    }
    static void write_downstream_witness(QTextStream& stream,const DownstreamEvent& event,domain::NodeId node,
                                         const std::optional<dataflow_runtime::SourceResultWitness>& witness) {
        write_downstream_prefix(stream,event,node,witness);
        write_downstream_summary(stream);
        if(!witness)return;
        for(std::size_t i=0;i<std::min(witness->occupied,witness->records.size());++i){
            write_downstream_prefix(stream,event,node,witness);write_record(stream,node,witness->records[i]);
        }
        for(std::size_t i=0;i<witness->links_used;++i){
            write_downstream_prefix(stream,event,node,witness);write_link(stream,witness->links[i]);
        }
    }
    void write_downstream_rows(QTextStream& stream) const {
        stream<<"trigger,trigger_ns,source,source_port,source_epoch,source_revision,source_producer_epoch,source_generation,"
            "trigger_sequence,episode,head_sequence,retry_reason,admission_hold_mask,selected_node,witness_available,"
            "occupied,retained_records,retained_links,links_partial,"<<record_columns<<'\n';
        for(const auto& sample:downstream_samples_)
            for(std::size_t at=0;at<downstream_nodes_.size();++at)
                write_downstream_witness(stream,sample.event,downstream_nodes_[at],sample.witnesses[at]);
    }
    void write_downstream_csv() const {
        QTemporaryFile output(QDir(directory_).filePath("downstream-result-owners-XXXXXX.csv"));
        if(!output.open()){qWarning()<<"Could not open downstream-result trace:"<<output.errorString();return;}
        QTextStream stream(&output);
        write_downstream_rows(stream);
        stream.flush();
        if(stream.status()!=QTextStream::Ok || !output.flush()){
            qWarning()<<"Could not write downstream-result trace:"<<output.errorString();return;
        }
        output.setAutoRemove(false);
        qInfo()<<"Downstream-result trace:"<<output.fileName()<<"samples:"<<downstream_samples_.size()
               <<"sample limit:"<<downstream_sample_limit<<"limit skipped:"<<downstream_skipped_
               <<"credit probes without recorded origin:"<<downstream_missing_origins_
               <<"origin omitted lookups:"<<origin_omitted_lookups_;
    }
    void write_records_csv() const {
        QTemporaryFile output(QDir(directory_).filePath("source-result-owners-XXXXXX.csv"));
        if(!output.open()){qWarning()<<"Could not open source-result trace:"<<output.errorString();return;}
        QTextStream stream(&output);
        stream<<"episode,source,source_port,hold_epoch,hold_revision,hold_sequence,observed_ns,occupied,retained_records,"
            "retained_links,links_partial,limit_skipped_probes,"<<record_columns<<'\n';
        for(const auto& sample:record_samples_)write_record_sample(stream,sample);
        stream.flush();
        if(stream.status()!=QTextStream::Ok || !output.flush()){
            qWarning()<<"Could not write source-result trace:"<<output.errorString();return;
        }
        output.setAutoRemove(false);
        qInfo()<<"Source-result trace:"<<output.fileName()<<"samples:"<<record_samples_.size()
               <<"limit-skipped probes:"<<owner_unsampled_probes_;
    }
    static void write_witness(QTextStream& stream,const Witness& value) {
        stream<<','<<value.queued_samples<<','<<value.queued_packets<<','<<value.overflows<<','<<value.dropped
              <<','<<value.core.sampled_ns<<','<<value.core.active_ingress<<','<<value.core.ready
              <<','<<value.core.waiting_routes<<','<<value.core.terminal<<','<<value.core.not_accepted;
    }
    static void write_row(QTextStream& stream,const Row& row) {
        stream<<row.node<<','<<row.port<<','<<row.epoch<<','<<row.revision<<','<<row.producer_epoch<<','<<row.generation
              <<','<<row.sequence<<','<<row.sample_begin<<','<<row.sample_count<<','<<row.held_ns<<','<<row.last_blocked_ns
              <<','<<row.first_ready_ns<<','<<row.first_submit_ns<<','<<row.last_submit_ns<<','<<row.last_submit_done_ns
              <<','<<row.abandoned_ns<<','<<row.first_probe_ns<<','<<row.last_probe_ns
              <<','<<row.resubmissions<<','<<row.submit_epoch<<','<<row.submit_revision
              <<','<<row.initial_status<<','<<row.last_status<<','<<row.outcome<<','<<row.closed_drains_at_hold<<','<<row.closed_drains_at_end
              <<','<<row.first_drain.posted<<','<<row.first_drain.entered<<','<<row.first_drain.locked;
        write_witness(stream,row.initial);
        write_witness(stream,row.final);
        for(std::size_t reason=0;reason<reason_names.size();++reason)
            stream<<','<<row.reason_probes[reason]<<','<<row.reason_ns[reason];
        stream<<'\n';
    }
    std::size_t write_rows(QTextStream& stream) const {
        stream<<"node,port,epoch,revision,producer_epoch,generation,sequence,sample_begin,sample_count,"
            "held_ns,last_blocked_ns,first_ready_ns,first_submit_ns,last_submit_ns,last_submit_done_ns,abandoned_ns,"
            "first_probe_ns,last_probe_ns,resubmissions,submit_epoch,submit_revision,initial_status,last_status,outcome,closed_drains_at_hold,"
            "closed_drains_at_end,first_drain_posted_ns,first_drain_entered_ns,first_drain_locked_ns,"
            "hold_queued_samples,hold_queued_packets,hold_overflows,hold_dropped,hold_core_ns,hold_active_ingress,hold_ready,hold_waiting_routes,hold_terminal,hold_not_accepted,"
            "end_queued_samples,end_queued_packets,end_overflows,end_dropped,end_core_ns,end_active_ingress,end_ready,end_waiting_routes,end_terminal,end_not_accepted";
        for(const auto* reason:reason_names)stream<<','<<reason<<"_probes,"<<reason<<"_between_probes_ns";
        stream<<'\n';
        const auto retained=std::min(count_,rows_.size());
        for(std::size_t index=0;index<retained;++index)write_row(stream,rows_[index]);
        return retained;
    }
    void write_csv() const {
        QTemporaryFile output(QDir(directory_).filePath("capture-pressure-XXXXXX.csv"));
        if(!output.open()){qWarning()<<"Could not open capture-pressure trace:"<<output.errorString();return;}
        QTextStream stream(&output);
        const auto retained=write_rows(stream);
        stream.flush();
        if(stream.status()!=QTextStream::Ok || !output.flush()){
            qWarning()<<"Could not write capture-pressure trace:"<<output.errorString();return;
        }
        output.setAutoRemove(false);
        qInfo()<<"Capture-pressure trace:"<<output.fileName()<<"episodes:"<<retained<<"omitted:"<<count_-retained;
    }
    const QString directory_;
    DownstreamNodes downstream_nodes_;
    std::vector<DownstreamSample> downstream_samples_;
    std::vector<std::array<std::uint64_t,2>> downstream_episode_fences_;
    std::size_t downstream_skipped_=0,downstream_missing_origins_=0;
    std::array<Row,8192> rows_{};
    std::vector<RecordSample> record_samples_;
    std::vector<OriginRow> origins_;
    OriginOwner origin_owner_;
    std::unique_ptr<DispatchTrace> dispatch_;
    std::size_t origin_omitted_lookups_=0;
    std::size_t count_=0;
    std::size_t owner_unsampled_probes_=0;
    Drain drain_{};
    CoreWitness core_{};
    std::uint64_t closed_drains_=0;
};
}
