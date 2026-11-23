// SPDX-License-Identifier: AGPL-3.0-or-later
#include "comparison_run.h"
#include "comparison_capture.h"
#include "comparison_workers.h"
#include "comparison_export.h"
#include "comparison_input.h"
#include "comparison_config.h"
#include "fourier_profile.h"
#include "research_profile.h"
#include <desktop/numeric_project_document.h>
#include <dsp_graph_adapters/factory.h>
#include <QCommandLineParser>
#include <QCryptographicHash>
#include <QDebug>
#include <QJsonDocument>
#include <QFileInfo>
#include <QThread>
#include <QCoreApplication>
#include <QTextStream>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <set>
#include <tuple>
#include <limits>
#include <stdexcept>

namespace {
using namespace dataflow_runtime;
using namespace signal_contracts;
void require(bool value,const char* message) {if(!value)throw std::invalid_argument(message);}
std::uint64_t monotonic(void*) noexcept {
    return std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
double positive(const QCommandLineParser& parser,const char* key,double maximum) {
    bool valid=false;const auto value=parser.value(QLatin1String(key)).toDouble(&valid);
    require(valid && std::isfinite(value) && value>0 && value<=maximum,"Invalid comparison numeric option");return value;
}
std::uint32_t checked_count(double value,std::uint32_t maximum) {
    require(std::isfinite(value) && value>0 && value<=maximum && std::trunc(value)==value,"Comparison sample/count options require a positive integer within range");
    return static_cast<std::uint32_t>(value);
}
std::uint32_t discrete(const QCommandLineParser& parser,const char* key,std::uint32_t maximum) {
    return checked_count(positive(parser,key,maximum),maximum);
}
void validate(const ComparisonArguments& args) {
    require(!(args.catalog && args.capacity),"Catalog and capacity modes are mutually exclusive");
    require(args.tempogram_workers>0 && args.tempogram_workers<=comparison_maximum_threads,
        "Comparison threads must be 1..4");
    require(args.catalog || (!args.output.isEmpty() && (args.synthetic!=!args.input.isEmpty())),"Comparison requires exactly one synthetic or WAV input and a fresh output directory");
    require(rhythm_frontend::valid_profile(args.configuration.frontend),"Invalid comparison frontend profile");
    require(args.configuration.packet_samples>0 && args.configuration.packet_samples<=4096,"Comparison packet samples must be 1..4096");
    require(std::isfinite(args.maximum_seconds) && args.maximum_seconds>=0,"Invalid comparison maximum seconds");
    require(args.catalog || !QFileInfo::exists(args.output),"Comparison output must be a fresh destination");
    require(!args.controlled_overlap || (args.synthetic && !args.capacity && !args.catalog && args.tempogram_workers==2),
        "Controlled overlap is a synthetic measurement with two DSP threads");
}
struct Sample {
    domain::NodeId node=-1;
    std::uint64_t epoch=0,sequence=0,producer_epoch=0,generation=0,revision=0,source_sequence=0,self=0,inclusive=0;
    std::int64_t timestamp=0;
    std::uint64_t frame=std::numeric_limits<std::uint64_t>::max();
    std::uint64_t finish_nanoseconds=0;
};
bool same_invocation(const Sample& sample,domain::NodeId node,const FrameStamp& stamp) noexcept {
    return sample.node==node && sample.epoch==stamp.epoch && sample.revision==stamp.graph_revision &&
        sample.producer_epoch==stamp.producer_epoch && sample.generation==stamp.generation &&
        sample.sequence==stamp.sequence && sample.source_sequence==stamp.source_sequence &&
        sample.timestamp==stamp.timestamp_ticks;
}
QJsonObject sample_json(const Sample& sample,std::size_t ordinal) {
    return {{"epoch",qint64(sample.epoch)},{"sequence",qint64(ordinal)},{"stage_id",QString("node/%1").arg(sample.node)},
        {"scope","graph"},{"kind","self"},{"cost_us",double(sample.self)/1000.},
        {"inclusive_us",double(sample.inclusive)/1000.},{"publication_sequence",qint64(sample.sequence)},
        {"source_sequence",qint64(sample.source_sequence)},{"producer_epoch",qint64(sample.producer_epoch)},
        {"generation",qint64(sample.generation)},{"graph_revision",qint64(sample.revision)},{"timestamp_ticks",qint64(sample.timestamp)},
        {"finish_monotonic_nanoseconds",QString::number(qulonglong(sample.finish_nanoseconds))},
        {"analysis_sequence",sample.frame==std::numeric_limits<std::uint64_t>::max()?QJsonValue::Null:QJsonValue(qint64(sample.frame))},
        {"clock_scope",sample.frame==std::numeric_limits<std::uint64_t>::max()?"packet_or_control":"analysis_frame"}};
}
std::set<domain::NodeId> descendants(const domain::NumericProcessingGraph& graph,domain::NodeId marker) {
    std::set<domain::NodeId> result{marker};bool changed=true;
    while(changed){changed=false;for(const auto& edge:graph.edges)
        if(result.contains(edge.from) && result.insert(edge.to).second)changed=true;}
    return result;
}
std::set<domain::NodeId> shared_nodes(const rhythm_frontend::Ports& p) {
    const std::array ports{p.pcm,p.unwindowed_pcm,p.windowed_pcm,p.coefficients,p.sample_rate,p.fft_size,p.hop_samples,p.frame_rate,
        p.bin_hz,p.real,p.imaginary,p.dc,p.magnitude,p.power,p.phase,p.useful_real,p.useful_imaginary,p.useful_magnitude,
        p.useful_power,p.useful_phase,p.calibrated_amplitude,p.useful_calibrated_amplitude};
    std::set<domain::NodeId> result;for(const auto port:ports)result.insert(port.node);return result;
}
struct Charge {std::uint64_t self=0,invocations=0;};
using Charges=std::map<std::tuple<std::uint64_t,std::uint64_t,domain::NodeId>,Charge>;
struct Packet {double elapsed_us=0;std::size_t begin=0,count=0;bool accepted=false;};
QJsonObject routing_aliases(const domain::NumericProcessingGraph& graph) {
    domain::NumericProcessingGraph converted,lowered;std::vector<domain::RoutingAlias> aliases;
    const auto limits=offline_research_profile({}).admission;QJsonObject result;
    if(!domain::lower_dtype_edges(graph,limits,converted) || !domain::lower_routing_points(converted,limits,lowered,aliases))return result;
    for(const auto& alias:aliases)result.insert(QString::number(alias.node),QJsonObject{{"node",alias.source},{"port",alias.source_port},
        {"resolution","public domain dtype/routing lowering of the actual prepared source definition; no execution"}});
    return result;
}
QJsonObject worker_resources(const ComparisonWorkerStorage& worker,std::size_t count) {
    QJsonArray stacks;
    for(const auto bytes:std::span(worker.stack_reservations).first(count))
        stacks.append(bytes?QJsonValue(qint64(bytes)):QJsonValue::Null);
    return {{"additional_threads",qint64(count)},{"pool_object_bytes",qint64(worker.object_bytes)},
            {"per_worker_reserved_stack_bytes",stacks},{"charged_external_bytes",qint64(worker.charged_bytes)},
            {"stack_high_water_bytes",QJsonValue::Null},{"opaque_platform_thread_bytes",QJsonValue::Null}};
}
const char* phase_name(ReadyTaskEvent event) noexcept {
    switch(event){
    case ReadyTaskEvent::Ready:return "ready";
    case ReadyTaskEvent::Start:return "start";
    case ReadyTaskEvent::Finish:return "finish";
    case ReadyTaskEvent::Commit:return "commit";
    case ReadyTaskEvent::Discard:return "discard";
    case ReadyTaskEvent::FftEnter:return "fft_enter";
    case ReadyTaskEvent::FftExit:return "fft_exit";
    }
    return "unknown";
}
QJsonObject ready_trace_json(const ComparisonReadyTrace& item) {
    const auto& identity=item.identity;
    const auto& stamp=identity.stamp;
    return {{"phase",QString::fromLatin1(phase_name(item.event))},{"node",identity.node},{"port",identity.output_port},
        {"monotonic_nanoseconds",QString::number(qulonglong(item.nanoseconds))},
        {"graph_revision",qint64(identity.delivery_revision)},{"epoch",qint64(identity.delivery_epoch)},
        {"producer_epoch",qint64(stamp.producer_epoch)},{"generation",qint64(stamp.generation)},
        {"sequence",qint64(stamp.sequence)},{"source_sequence",qint64(stamp.source_sequence)},
        {"timestamp_ticks",qint64(stamp.timestamp_ticks)}};
}
QJsonObject overlap_json(const ComparisonOverlap& overlap) {
    return {{"task_sequence",qint64(overlap.sequence)},{"timed_out",overlap.timed_out},{"witnessed",overlap.witnessed()},
        {"first_row_completed_nanoseconds",QString::number(qulonglong(overlap.first_row_ns))},
        {"last_row_completed_nanoseconds",QString::number(qulonglong(overlap.last_row_ns))}};
}
struct ReadyLifetime {
    std::unique_ptr<ComparisonReadyExecutor> workers;
    std::unique_ptr<RuntimeContext> context;
    ~ReadyLifetime() {
        if(workers)workers->disarm_overlap();
        context.reset();
        if(workers)workers->stop();
    }
};
class Session {
    const full_comparison::Composition& composition_;
    std::shared_ptr<const PreparedGraph> plan_;
    ReadyLifetime ready_;
    std::unique_ptr<ComparisonCapture> capture_;
    NumericContract source_;
    std::vector<Sample> samples_;
    std::vector<Packet> packets_;
    std::size_t sample_count_=0,packet_count_=0,processed_=0;
    std::uint32_t source_rate_;
    bool sample_overflow_=false;
    bool capacity_=false;
    bool ingress_accepted_=false;
    Status first_status_=Status::ok;
    std::size_t retained_budget_=0;
    ComparisonWorkerStorage worker_storage_;
    quintptr analysis_thread_=reinterpret_cast<quintptr>(QThread::currentThreadId());
    std::set<domain::NodeId> analysis_nodes_,shared_nodes_;
    std::size_t ready_waits_=0;
    std::size_t ready_workers_=0;
    double elapsed_us_=0,drain_us_=0;
    static void output(void* user,const NumericPortFrameView& event) noexcept {
        auto& self=*static_cast<Session*>(user);const auto marker=self.composition_.analysis_frame;
        if(event.direction==domain::PortDirection::Output && event.identity.node==marker.node && event.identity.port==marker.port &&
            event.status==Status::ok && event.frame.stamp.available)self.capture_->begin_frame(event.frame.stamp);
        self.capture_->observe(event);
    }
    static void ready_output(void* user,const NumericPortFrameView& event) noexcept {
        auto& self=*static_cast<Session*>(user);
        self.capture_->observe(event,self.ready_observation(event.identity.node));
    }
    std::optional<std::size_t> ready_observation(domain::NodeId node) const noexcept {
        if(node!=composition_.ready_tempogram)return {};
        const auto* queue=ready_.context->ready_task_queue();
        const auto head=queue->next_completed();
        if(!head)return {};
        // Commit delivers every port before releasing the head. The retained
        // input is the actual operation invocation, including history time.
        const auto& stamp=queue->identity(*head).stamp;
        const auto samples=std::span(samples_).first(sample_count_);
        const auto found=std::find_if(samples.rbegin(),samples.rend(),[&](const auto& sample){
            return same_invocation(sample,node,stamp) && sample.frame!=std::numeric_limits<std::uint64_t>::max();
        });
        return found==samples.rend()?std::nullopt:std::optional{std::size_t(found->frame)};
    }
    static void measured(void* user,const NumericExecutionSample& event) noexcept {
        auto& self=*static_cast<Session*>(user);
        if(!self.capture_)return;
        if(event.analysis_frame && event.stamp.available)self.capture_->finish_frame(event.stamp,event.inclusive_nanoseconds);
        else if(event.analysis_frame)return;
        else self.record(event);
    }
    void record(const NumericExecutionSample& event) noexcept {
        if(sample_count_==samples_.size()){sample_overflow_=true;return;}
        const auto& s=event.stamp;
        const auto frame=analysis_nodes_.contains(event.node)?capture_->current_frame():std::nullopt;
        samples_[sample_count_++]={event.node,s.epoch,s.sequence,s.producer_epoch,s.generation,s.graph_revision,s.source_sequence,
            event.self_nanoseconds,event.inclusive_nanoseconds,s.timestamp_ticks,
            frame?std::uint64_t(*frame):std::numeric_limits<std::uint64_t>::max(),monotonic(nullptr)};
    }
    NumericRuntimeProfile profile(const domain::NumericProcessingGraph& graph) {
        auto result=offline_research_profile(research_fourier_backend(graph));
        require(numeric_operation_add_bytes(result.resources.retained_working_bytes,worker_storage_.charged_bytes),
            "Ready worker reservation exceeds the external admission range");
        if(ready_.workers){
            result.ready_task_node=composition_.ready_tempogram;
            result.ready_task_executor=ready_.workers.get();
            result.ready_task_slots=ReadyTaskQueue::maximum_slots;
            result.ready_task_workers=ready_workers_;
            if(!capacity_)result.ready_task_trace_fft_node=composition_.frontend.real.node;
            attach_overlap_observer(result);
        }
        result.monotonic_nanoseconds=capacity_?nullptr:monotonic;result.execution_sample=capacity_?nullptr:measured;result.execution_sample_user=this;
        result.analysis_frame_node=composition_.analysis_frame.node;return result;
    }
    void attach_overlap_observer(NumericRuntimeProfile& result) const {
        if(auto observer=ready_.workers->batch_observer())
            result.operation_factory=dsp_graph_adapters::observe_tempogram_batches(
                std::move(result.operation_factory),composition_.ready_tempogram,std::move(observer));
    }
    void prepare_workers(const ComparisonArguments& args,std::size_t maximum) {
        if(args.tempogram_workers==1)return;
        require(composition_.ready_tempogram>=0 && maximum<=SIZE_MAX/6,"Missing or oversized ready-task pilot");
        ready_workers_=args.tempogram_workers-1;
        ready_.workers=std::make_unique<ComparisonReadyExecutor>(args.tempogram_workers,capacity_?0:6*maximum,args.controlled_overlap);
        worker_storage_=ready_.workers->storage();
    }
    void prepare(const domain::NumericProcessingGraph& graph,const ComparisonArguments& args,std::size_t maximum) {
        prepare_workers(args,maximum);
        const auto runtime=profile(graph);
        require(PreparedGraph::prepare_numeric(graph,runtime,plan_,ready_.context)==Status::ok,"FullComparison graph preparation failed");
        require(!ready_.workers || ready_.context->ready_task_queue(),"Selected tempogram pilot is absent from the prepared graph");
        const auto source=plan_->port_contract(1,domain::PortDirection::Output,0);
        require(source && std::holds_alternative<NumericContract>(*source),"Missing FullComparison source contract");
        source_=std::get<NumericContract>(*source);
        validate_source(args);
        if(!capacity_)capture_=std::make_unique<ComparisonCapture>(composition_,*plan_,args.configuration.frontend,maximum,bool(ready_.workers));
        require(reserved_bytes(args.configuration.packet_samples)<=retained_budget_,"Known comparison capture/sample/packet reservation exceeds external retained admission budget");
    }
    FrameStamp stamp(std::size_t count) const noexcept {
        FrameStamp result;result.epoch=result.producer_epoch=result.generation=result.graph_revision=1;
        result.sequence=result.source_sequence=packet_count_+1;result.discontinuity=!processed_;
        result.timestamp_ticks=result.sample_begin=std::int64_t(processed_);result.sample_count=count;result.has_sample_interval=true;
        result.stream_id="comparison-native-pcm";return result;
    }
    void validate_source(const ComparisonArguments& args) const {
        require(source_.dtype==DType::Float32 && source_.shape.rank==Rank::Vector && source_.channel_order.size()==1,"Comparison ingress requires mono Float32 PCM");
        require(source_.shape.extents[0].maximum==args.configuration.packet_samples && source_.shape.extents[0].minimum<=1,"Comparison ingress packet contract differs from configured finite feeder");
        require(source_.clock.sample_rate==source_rate_ && source_.clock.tick_seconds==Ratio{1,source_rate_},"Comparison ingress clock differs from native sample counter");
    }
    void reserve_storage(const domain::NumericProcessingGraph& graph,const ComparisonArguments& args,std::size_t maximum,std::size_t maximum_packets) {
        retained_budget_=offline_research_profile({}).resources.retained_working_bytes;
        const auto count=capacity_?0:std::min(std::size_t(2097152),graph.nodes.size()*(maximum*2+10));
        require(maximum_packets<=retained_budget_/sizeof(Packet),"Packet timing reservation exceeds external admission budget");
        require(count*sizeof(Sample)<=retained_budget_-maximum_packets*sizeof(Packet),"Operation sample reservation exceeds external admission budget");
        samples_.resize(count);packets_.resize(maximum_packets);
        analysis_nodes_=descendants(graph,composition_.analysis_frame.node);analysis_nodes_.erase(composition_.analysis_frame.node);
        shared_nodes_=shared_nodes(composition_.frontend);prepare(graph,args,maximum);
    }
    NumericRuntimeCallbacks callbacks() noexcept {
        return capture_?NumericRuntimeCallbacks{output,nullptr,nullptr,this}:NumericRuntimeCallbacks{};
    }
    Status commit_ready() noexcept {
        const auto publication=capture_?NumericRuntimeCallbacks{ready_output,nullptr,nullptr,this}:NumericRuntimeCallbacks{};
        return plan_->commit_ready_tasks(*ready_.context,{1,1},publication);
    }
    void frontier(std::size_t samples) noexcept {
        if(capture_)capture_->set_frontier(double(samples)/source_rate_);
    }
    bool wait_after(std::uint64_t prior,std::chrono::steady_clock::time_point deadline) noexcept {
        ++ready_waits_;
        return ready_.workers->wait_after(prior,deadline);
    }
    Status complete_ready(Status status) noexcept {
        if(status!=Status::ok && first_status_==Status::ok)first_status_=status;
        return status;
    }
    Status feed_ready(const DataFrameView& input,std::size_t count,std::uint64_t before) noexcept {
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        for(;;){
            const auto prior=ready_.workers->completions();
            const auto pending=commit_ready();
            if(pending!=Status::ok)return pending;
            frontier(processed_+count);
            const auto status=plan_->process_numeric_ports(1,input,*ready_.context,{1,1},callbacks());
            if(status!=Status::would_block || source_calls()>before)return status;
            frontier(processed_);
            if(!wait_after(prior,deadline))return Status::would_block;
        }
    }
public:
    Session(const full_comparison::Composition& composition,const domain::NumericProcessingGraph& graph,
            const ComparisonArguments& args,std::size_t maximum,std::size_t maximum_packets):composition_(composition),source_rate_(args.configuration.source_rate),capacity_(args.capacity) {
        reserve_storage(graph,args,maximum,maximum_packets);
    }
    Status feed(std::span<const float> backing,std::size_t count) noexcept {
        ingress_accepted_=false;
        if(packet_count_==packets_.size()){first_status_=Status::buffer_too_small;return first_status_;}
        const auto before=source_calls();
        const auto first_frame=capture_?capture_->frames():0;
        const PlaneLayout plane{0,{sizeof(float),0}};
        const NumericView view{&source_,std::as_bytes(backing),{&plane,1},{count,1}};
        const auto started=monotonic(nullptr);
        const DataFrameView input{stamp(count),view};
        if(!ready_.workers)frontier(processed_+count);
        const auto status=ready_.workers?feed_ready(input,count,before):plan_->process_numeric_ports(1,input,*ready_.context,{1,1},callbacks());
        return finish_packet(status,started,before,count,first_frame);
    }
    Status drain_queue() noexcept {
        if(!ready_.workers)return Status::ok;
        frontier(processed_);
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        auto* queue=ready_.context->ready_task_queue();
        while(!queue->empty()){
            const auto prior=ready_.workers->completions();
            const auto status=commit_ready();
            if(status!=Status::ok || queue->empty())return complete_ready(status);
            if(!wait_after(prior,deadline))return complete_ready(Status::would_block);
        }
        return Status::ok;
    }
    Status drain() noexcept {
        const auto started=monotonic(nullptr);
        const auto status=drain_queue();
        drain_us_=double(monotonic(nullptr)-started)/1000.;
        return status;
    }
    void measured_elapsed(std::uint64_t elapsed) noexcept {elapsed_us_=double(elapsed)/1000.;}
    Status finish_packet(Status status,std::uint64_t started,std::uint64_t before,std::size_t count,std::size_t first_frame) noexcept {
        accept_packet(status,double(monotonic(nullptr)-started)/1000.,before,count);
        if(capture_ && ingress_accepted_ && status!=Status::ok)capture_->mark_packet_error(first_frame);
        return status;
    }
    void accept_packet(Status status,double elapsed,std::uint64_t before,std::size_t count) noexcept {
        ingress_accepted_=source_calls()>before;
        if(status!=Status::ok && first_status_==Status::ok)first_status_=status;
        packets_[packet_count_++]={elapsed,processed_,count,ingress_accepted_};
        if(ingress_accepted_)processed_+=count;
    }
    std::uint64_t source_calls() const noexcept {
        const auto stats=plan_->node_stats(1,*ready_.context);return stats?stats->calls:0;
    }
    bool ingress_accepted() const noexcept {return ingress_accepted_;}
    bool complete() const noexcept {return first_status_==Status::ok && !sample_overflow_ && !errors() &&
        ready_complete() && (capture_?capture_->complete():processed_>0);}
    bool ready_complete() const noexcept {
        return !ready_.workers || (ready_.context->ready_task_queue()->empty() && !ready_.workers->overflow() &&
            (!ready_.workers->batch_observer() || ready_.workers->overlap().witnessed()));
    }
    std::size_t processed() const noexcept {return processed_;}
    std::size_t frames() const noexcept {
        if(capture_)return capture_->frames();
        const auto stats=plan_->node_stats(composition_.frontend.real.node,*ready_.context);return stats?std::size_t(stats->calls):0;
    }
    std::uint64_t errors() const noexcept {
        std::uint64_t result=0;const auto* graph=plan_->numeric_definition();if(!graph)return 0;
        for(const auto& node:graph->nodes){const auto stats=plan_->node_stats(node.id,*ready_.context);if(stats)result+=stats->errors;}
        return result;
    }
    std::size_t reserved_bytes(std::size_t packet_size) const noexcept {
        return samples_.capacity()*sizeof(Sample)+packets_.capacity()*sizeof(Packet)+packet_size*sizeof(float)+
            (capture_?capture_->reserved_bytes():0);
    }
    QJsonArray timings() const {
        auto result=capture_->frame_timings();
        Charges charges;
        for(std::size_t i=0;i<sample_count_;++i){const auto& sample=samples_[i];
            if(sample.frame==std::numeric_limits<std::uint64_t>::max() || !sample.epoch)continue;
            auto& charge=charges[{sample.epoch,sample.frame,sample.node}];charge.self+=sample.self;++charge.invocations;}
        for(const auto& [key,charge]:charges){const auto [epoch,frame,node]=key;
            result.append(QJsonObject{{"epoch",qint64(epoch)},{"sequence",qint64(frame)},{"stage_id",QString("node/%1").arg(node)},
                {"scope",shared_nodes_.contains(node)?"shared_frontend":"graph"},{"kind","self"},
                {"cost_us",double(charge.self)/1000.},{"physical_invocations",qint64(charge.invocations)}});}
        return result;
    }
    QJsonArray invocations() const {
        QJsonArray result;for(std::size_t i=0;i<sample_count_;++i)result.append(sample_json(samples_[i],i));return result;
    }
    QJsonArray ready_trace() const {
        QJsonArray result;
        if(ready_.workers)for(const auto& item:ready_.workers->events())result.append(ready_trace_json(item));
        return result;
    }
    QJsonValue overlap_report(bool enabled) const {
        return enabled?QJsonValue(overlap_json(ready_.workers->overlap())):QJsonValue::Null;
    }
    QJsonArray packet_timings() const {
        QJsonArray result;
        for(std::size_t i=0;i<packet_count_;++i){const auto& p=packets_[i];result.append(QJsonObject{{"epoch",1},{"packet_sequence",qint64(i+1)},
            {"sample_begin",qint64(p.begin)},{"sample_count",qint64(p.count)},{"accepted_sample_count",qint64(p.accepted?p.count:0)},
            {"t_available_s",double(p.begin+(p.accepted?p.count:0))/source_rate_},{"attempted_sample_end_s",double(p.begin+p.count)/source_rate_},
            {"ingress_accepted",p.accepted},{"elapsed_us",p.elapsed_us},{"scope","entire PCM ingress call"}});}
        return result;
    }
    QJsonObject packet_distribution() const {
        std::vector<double> costs;costs.reserve(packet_count_);
        for(std::size_t i=0;i<packet_count_;++i)costs.push_back(packets_[i].elapsed_us);
        return comparison_distribution(costs);
    }
    QJsonObject resources() const {
        const auto admission=plan_->numeric_admission();const auto memory=plan_->memory_requirements();
        QJsonObject result{{"state_bytes",qint64(memory.state_bytes)},{"buffer_bytes",qint64(memory.buffer_bytes)},
            {"scratch_bytes",qint64(memory.scratch_bytes)},
            {"per_buffer_coverage","explicit runtime storage only; aliases deduplicated; opaque kernels/backends/container allocator overhead are excluded"},
            {"opaque_kernel_backend_bytes",QJsonValue::Null},{"allocator_overhead_bytes",QJsonValue::Null},
            {"stack_high_water_bytes",QJsonValue::Null},{"stack_high_water_reason","unsupported; admission.stack_bytes is a conservative bound, not a measured high-water mark"},
            {"serialization_peak_bytes",QJsonValue::Null},{"pinned_consumer_peak_bytes",QJsonValue::Null},
            {"transient_coverage","serialization temporaries and pinned consumer peaks are not fully inspected"}};
        result.insert("external_retained_admission_bytes",qint64(retained_budget_+worker_storage_.charged_bytes));
        result.insert("tempogram_executor",worker_resources(worker_storage_,ready_workers_));
        result.insert("known_external_vector_reservation_bytes",qint64(reserved_bytes(composition_.configuration.packet_samples)));
        if(admission){const auto& r=admission->resources;result.insert("admission",QJsonObject{{"plan_bytes",qint64(r.plan_bytes)},
            {"payload_bytes",qint64(r.payload_bytes)},{"scratch_bytes",qint64(r.scratch_bytes)},
            {"stack_bytes",qint64(r.stack_bytes)},{"peak_bytes",qint64(admission->peak_bytes)}});}
        return result;
    }
    QJsonArray stage_ledger() const {
        QJsonArray result;const auto* graph=plan_->numeric_definition();
        if(!graph)return result;
        const auto consumers=comparison_consumers(*graph,composition_),aliases=routing_aliases(*graph);
        for(const auto& node:graph->nodes)result.append(stage_row(node,consumers.value(QString::number(node.id)).toObject(),aliases.value(QString::number(node.id))));
        return result;
    }
    QJsonObject stage_row(const domain::ConfiguredProcessingNode& node,QJsonObject stage,const QJsonValue& alias) const {
        const auto stats=plan_->node_stats(node.id,*ready_.context);
        stage.insert("node",node.id);stage.insert("kind",QString::fromStdString(node.kind));stage.insert("prepared_physical_stage",bool(stats));
        stage.insert("physical_operation",bool(stats));stage.insert("logical_routing_alias",node.kind=="Reroute" && !stats);
        if(node.kind=="Reroute" && !stats)stage.insert("logical_alias_target",alias.isUndefined()?QJsonValue::Null:alias);
        if(node.id==composition_.frontend.real.node)stage.insert("backend",backends().value("pcm_rfft"));
        if(stats)stage.insert("measured",QJsonObject{{"calls",qint64(stats->calls)},{"produced",qint64(stats->produced)},
            {"errors",qint64(stats->errors)},{"self_nanoseconds",capacity_?QJsonValue::Null:QJsonValue(qint64(stats->self_nanoseconds))},
            {"maximum_self_nanoseconds",capacity_?QJsonValue::Null:QJsonValue(qint64(stats->max_self_nanoseconds))}});
        return stage;
    }
    QJsonObject telemetry() const {
        auto result=capture_?capture_->telemetry():QJsonObject{{"analysis_frames",qint64(frames())},
            {"frame_cpu_us",QJsonValue::Null},{"frame_cpu_reason","per-operation/frame timing disabled in compute-capacity mode"}};
        result.insert("packet_elapsed_us",packet_distribution());
        result.insert("operation_samples",qint64(sample_count_));result.insert("operation_capture_overflow",sample_overflow_);
        result.insert("node_errors",qint64(errors()));
        result.insert("execution_context",QJsonObject{{"process_id",qint64(QCoreApplication::applicationPid())},
            {"analysis_thread_id",QString::number(qulonglong(analysis_thread_))},
            {"thread_id_provider","QThread::currentThreadId; platform identifier captured on the synchronous Session/feed owner"}});
        result.insert("shared_pcm_rfft_node",composition_.frontend.real.node);
        result.insert("ready_task_node",ready_.workers?QJsonValue(composition_.ready_tempogram):QJsonValue::Null);
        result.insert("ready_task_waits",qint64(ready_waits_));
        result.insert("ready_task_eof_drain_us",drain_us_);
        result.insert("processing_elapsed_us",elapsed_us_);
        result.insert("dropped_ready_task_packets",qint64(ready_.context->dropped_ready_task_packets()));
        result.insert("failed_ready_task_commits",qint64(ready_.context->failed_ready_task_commits()));
        result.insert("physical_stage_ledger",stage_ledger());
        result.insert("frame_cpu_scope",capacity_?"not collected in compute-capacity mode":"complete FrameBuffer frame publication, all data/control siblings and synchronous descendants; excludes source resampling and framing assembly/copy; inclusive costs are nonadditive");
        result.insert("packet_elapsed_scope","entire PreparedGraph PCM ingress including serialized commits and offline backpressure waits before acceptance");return result;
    }
    QJsonArray streams(const ComparisonArguments& args) const {return capture_?capture_->streams(args.family,args.variant):QJsonArray{};}
    QJsonArray buffers() const {return comparison_prepared_buffers(*plan_,*ready_.context);}
    QJsonObject backends() const {
        const auto* graph=plan_->numeric_definition();return graph?comparison_backends(*graph,composition_):QJsonObject{};
    }
};
QByteArray encoded(const domain::NumericProcessingGraph& graph) {
    QByteArray result;require(bool(desktop::encode_numeric_graph(graph,result)),"Cannot encode FullComparison graph");return result;
}
QJsonObject measurement(const ComparisonArguments& args,const ComparisonInput& input,const Session& session,const QByteArray& graph) {
    const auto configuration=comparison_configuration(args);
    auto profile=comparison_profile(args,session.backends());
    profile.insert("controlled_overlap",args.controlled_overlap);
    const auto identity=QCryptographicHash::hash(graph+QJsonDocument(configuration).toJson(QJsonDocument::Compact)+
        QJsonDocument(profile).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex();
    return {{"schema","rhythm-measurements.v1"},{"run_id",QString::fromLatin1(identity)+"/"+args.track_id},
        {"track_id",args.track_id},{"input_sha256",QString::fromLatin1(input.hash())},
        {"input_sha256_basis",input.synthetic()?"little endian Float32 mono generated PCM":"original WAV file bytes"},
        {"configuration_id",QString::fromLatin1(identity)},{"configuration",configuration},{"profile",profile},
        {"processing_graph_sha256",QString::fromLatin1(QCryptographicHash::hash(graph,QCryptographicHash::Sha256).toHex())},
        {"processed_extents",QJsonArray{QJsonObject{{"epoch",1},{"start_s",0.},{"end_s",double(session.processed())/input.sample_rate()},
            {"intended_end_s",double(input.intended_length())/input.sample_rate()}}}},
        {"streams",session.streams(args)},{"timings",session.timings()},{"operation_invocations",session.invocations()},{"prepared_buffers",session.buffers()},
        {"packet_timings",session.packet_timings()},{"ready_task_trace",session.ready_trace()},
        {"controlled_overlap",session.overlap_report(args.controlled_overlap)},
        {"resources",session.resources()},{"telemetry",session.telemetry()},{"complete",session.complete()}};
}
QJsonObject capacity_report(const ComparisonArguments& args,const ComparisonInput& input,const Session& session,const QByteArray& graph) {
    return {{"schema","rhythm-capacity.v1"},{"track_id",args.track_id},{"input_sha256",QString::fromLatin1(input.hash())},
        {"configuration",comparison_configuration(args)},{"profile",comparison_profile(args,session.backends())},
        {"processing_graph_sha256",QString::fromLatin1(QCryptographicHash::hash(graph,QCryptographicHash::Sha256).toHex())},
        {"processed_extents",QJsonArray{QJsonObject{{"epoch",1},{"start_s",0.},{"end_s",double(session.processed())/input.sample_rate()},
            {"intended_end_s",double(input.intended_length())/input.sample_rate()}}}},
        {"packet_timings",session.packet_timings()},{"resources",session.resources()},{"prepared_buffers",session.buffers()},
        {"telemetry",session.telemetry()},{"complete",session.complete()},
        {"observation_policy","output collection and per-operation clocks disabled; every graph method still computes; no quality observations"}};
}
Status process(Session& session,ComparisonInput& input,std::size_t packet_size) {
    std::vector<float> packet(packet_size);Status first=Status::ok;
    for(std::size_t count=input.read(packet);count;count=input.read(packet)){
        const auto status=session.feed(packet,count);
        if(status!=Status::ok && first==Status::ok)first=status;
        if(!session.ingress_accepted())return status==Status::ok?Status::invalid_argument:status;
    }
    const auto drained=session.drain();
    return first==Status::ok?drained:first;
}
full_comparison::Config configuration(const QCommandLineParser& parser) {
    full_comparison::Config result;auto& p=result.frontend;
    p.sample_rate=discrete(parser,"analysis-fs",192000);p.fft_size=discrete(parser,"analysis-fft",32768);
    const auto hop=double(p.sample_rate)/positive(parser,"analysis-rate",1000);
    require(parser.isSet("analysis-hop") || std::abs(hop-std::round(hop))<1e-9,"Analysis rate requires an integral hop; use explicit --analysis-hop");
    p.hop_samples=parser.isSet("analysis-hop")?discrete(parser,"analysis-hop",32768):checked_count(std::round(hop),32768);
    p.grid_refresh_seconds=positive(parser,"grid-refresh",120);result.packet_samples=discrete(parser,"packet-samples",4096);return result;
}
int execute(const ComparisonArguments& args,ComparisonInput& input,full_comparison::Composition& composition) {
    const auto graph=composition.graph.finish();
    const auto maximum=std::size_t(std::ceil(double(input.length())*args.configuration.frontend.sample_rate/input.sample_rate()/args.configuration.frontend.hop_samples))+16;
    Session session(composition,graph,args,maximum,std::size_t(input.length()/args.configuration.packet_samples)+1);
    const auto started=monotonic(nullptr);
    const auto status=process(session,input,args.configuration.packet_samples);
    session.measured_elapsed(monotonic(nullptr)-started);
    const auto bytes=encoded(graph);auto report=args.capacity?capacity_report(args,input,session,bytes):measurement(args,input,session,bytes);
    report.insert("processing_status",int(status));report.insert("catalog",comparison_catalog(composition));save_comparison_artifacts(args,graph,report);
    qInfo().noquote()<<QJsonDocument(session.telemetry()).toJson(QJsonDocument::Compact);
    return status==Status::ok && session.complete()?0:3;
}
}

void add_comparison_options(QCommandLineParser& parser) {
    parser.addOption({"full-comparison","Run every classical family on one shared PCM frontend and export actual measurements"});
    parser.addOption({"comparison-catalog","Print the complete typed common-method catalog without processing input"});
    parser.addOption({"comparison-capacity","Measure complete packet CPU capacity with all methods active and per-operation/output collection disabled"});
    parser.addOption({"comparison-config","Strict versioned configuration for common method controls","path"});
    parser.addOption({"comparison-threads","Total DSP threads including the dispatcher (1..4); 1 uses sequential execution","count","1"});
    parser.addOption({"comparison-controlled-overlap","Diagnostic only: synchronize one worker batch around the actual next shared FFT; requires synthetic two-thread measurement"});
    parser.addOption({"comparison-family","Mark one family selected; every catalog member continues executing","family"});
    parser.addOption({"comparison-variant","Mark one variant selected; every catalog member continues executing","variant"});
    parser.addOption({"comparison-track-id","External corpus track identity","id","changing-eight-tones"});
    parser.addOption({"comparison-max-seconds","Bound decoded WAV processing; 0 processes the entire input","seconds","0"});
    parser.addOption({"analysis-rate","Requested analysis Hz (must divide analysis Fs unless --analysis-hop is given)","Hz","60"});
    parser.addOption({"analysis-fs","Shared analysis sample rate","Hz","36000"});
    parser.addOption({"analysis-hop","Explicit shared analysis hop in samples","samples"});
    parser.addOption({"analysis-fft","Shared analysis FFT/window size","samples","4096"});
    parser.addOption({"grid-refresh","Physical snapshot refresh period","seconds","0.2"});
}
namespace {
void comparison_modes(const QCommandLineParser& parser,ComparisonArguments& result) {
    result.synthetic=parser.isSet("synthetic");result.catalog=parser.isSet("comparison-catalog");
    result.capacity=parser.isSet("comparison-capacity");
    result.controlled_overlap=parser.isSet("comparison-controlled-overlap");
}
}
ComparisonArguments comparison_arguments(const QCommandLineParser& parser) {
    ComparisonArguments result;result.input=parser.value("input");result.output=parser.value("output");
    comparison_modes(parser,result);
    result.tempogram_workers=discrete(parser,"comparison-threads",comparison_maximum_threads);
    result.track_id=parser.value("comparison-track-id");result.family=parser.value("comparison-family");result.variant=parser.value("comparison-variant");
    result.synthetic_seconds=positive(parser,"duration",120000)/1000.;
    bool valid=false;result.maximum_seconds=parser.value("comparison-max-seconds").toDouble(&valid);
    require(valid,"Invalid comparison maximum seconds");
    result.configuration=configuration(parser);
    if(parser.isSet("comparison-config"))apply_comparison_config(parser.value("comparison-config"),result.configuration);
    validate(result);return result;
}
int run_comparison(const ComparisonArguments& requested) {
    validate(requested);auto args=requested;
    if(args.catalog){QTextStream(stdout)<<QJsonDocument(comparison_catalog(full_comparison::make(args.configuration))).toJson();return 0;}
    ComparisonInput input(args.input,args.synthetic_seconds,args.maximum_seconds);args.configuration.source_rate=input.sample_rate();
    auto composition=full_comparison::make(args.configuration);return execute(args,input,composition);
}
int run_comparison(const ComparisonArguments& requested,full_comparison::Composition composition) {
    auto args=requested;args.configuration=composition.configuration;validate(args);
    require(!args.catalog,"Explicit composition entry point requires a finite input run");
    ComparisonInput input(args.input,args.synthetic_seconds,args.maximum_seconds);
    require(input.sample_rate()==args.configuration.source_rate,"Explicit composition native rate differs from decoded PCM");
    return execute(args,input,composition);
}
