#include <dataflow_runtime/ready_tasks.h>
#include "runtime_internal.h"
#include "numeric_preparation.h"
#include "frame_access.h"
#include "preparation_support.h"
#include <algorithm>
#include <cassert>

namespace dataflow_runtime {
ReadyTaskQueue::ReadyTaskQueue(std::size_t slots,ReadyTaskExecutor& executor,std::size_t maximum_workers) noexcept
    :executor_(executor),capacity_(std::min(slots,maximum_slots)),maximum_workers_(std::min(capacity_,maximum_workers)) {}

std::size_t ReadyTaskQueue::available() const noexcept {return capacity_-pending_;}
bool ReadyTaskQueue::empty() const noexcept {return !pending_;}
std::optional<std::size_t> ReadyTaskQueue::next_slot() const noexcept {
    if(!available())return {};
    return (head_+pending_)%capacity_;
}

void ReadyTaskQueue::submit(std::size_t index,ReadyTaskIdentity identity,Work work,void* context,
                            std::shared_ptr<const void> lifetime) noexcept {
    assert(next_slot()==index && work);
    auto& slot=slots_[index];
    identity.stamp.stream_id={};
    slot.identity=identity;
    slot.work=work;
    slot.context=context;
    slot.lifetime=std::move(lifetime);
    ++pending_;
    executor_.trace(ReadyTaskEvent::Ready,identity);
    slot.phase.store(Phase::Ready,std::memory_order_release);
    executor_.ready(*this);
}

bool ReadyTaskQueue::run(Slot& slot) noexcept {
    auto expected=Phase::Ready;
    if(!slot.phase.compare_exchange_strong(expected,Phase::Running,std::memory_order_acq_rel))return false;
    executor_.trace(ReadyTaskEvent::Start,slot.identity);
    slot.work(slot.context);
    executor_.trace(ReadyTaskEvent::Finish,slot.identity);
    auto& executor=executor_;
    const auto previous=slot.phase.exchange(Phase::Complete,std::memory_order_acq_rel);
    if(previous==Phase::Retiring)retire(slot,Phase::Complete);
    else executor.completed();
    return true;
}

bool ReadyTaskQueue::run_next() noexcept {
    for(std::size_t index=0;index<capacity_;++index)if(run(slots_[index]))return true;
    return false;
}
bool ReadyTaskQueue::run_one() noexcept {
    const auto earlier=active_workers_.fetch_add(1,std::memory_order_acq_rel);
    const bool completed=earlier<maximum_workers_ && run_next();
    active_workers_.fetch_sub(1,std::memory_order_acq_rel);
    return completed;
}

std::optional<std::size_t> ReadyTaskQueue::next_completed() const noexcept {
    if(!pending_ || slots_[head_].phase.load(std::memory_order_acquire)!=Phase::Complete)return {};
    return head_;
}

const ReadyTaskIdentity& ReadyTaskQueue::identity(std::size_t index) const noexcept {
    return slots_[index].identity;
}

void ReadyTaskQueue::release(std::size_t index,bool publish) noexcept {
    assert(next_completed()==index);
    auto& slot=slots_[index];
    executor_.trace(publish?ReadyTaskEvent::Commit:ReadyTaskEvent::Discard,slot.identity);
    slot.work=nullptr;
    slot.context=nullptr;
    slot.lifetime.reset();
    slot.phase.store(Phase::Free,std::memory_order_release);
    head_=(head_+1)%capacity_;
    --pending_;
}

void ReadyTaskQueue::retire(Slot& slot,Phase current) noexcept {
    if(!slot.phase.compare_exchange_strong(current,Phase::Retired,std::memory_order_acq_rel))return;
    executor_.trace(ReadyTaskEvent::Discard,slot.identity);
    slot.lifetime.reset();
}
void ReadyTaskQueue::abandon() noexcept {
    for(std::size_t i=0;i<capacity_;++i) {
        auto& slot=slots_[i];
        retire(slot,Phase::Ready);
        auto running=Phase::Running;
        slot.phase.compare_exchange_strong(running,Phase::Retiring,std::memory_order_acq_rel);
        retire(slot,Phase::Complete);
    }
    pending_=0;
}

namespace detail {
RuntimeReadyWork::RuntimeReadyWork(std::shared_ptr<const PreparedGraph> prepared,std::size_t count)
    :plan(std::move(prepared)),slots(count){}

RuntimeReadyTasks::RuntimeReadyTasks(std::shared_ptr<const PreparedGraph> plan,std::size_t count,
                                    ReadyTaskExecutor& executor,std::size_t workers)
    :queue(std::make_shared<ReadyTaskQueue>(count,executor,workers)),
     work(std::make_shared<RuntimeReadyWork>(std::move(plan),count)){}
RuntimeReadyTasks::~RuntimeReadyTasks() {queue->abandon();}

void RuntimeReadyTask::evaluate(void* raw) noexcept {
    auto& task=*static_cast<RuntimeReadyTask*>(raw);
    if(task.status==Status::ok)
        task.status=task.state.extension->execute_retained(*task.node,task.state,*task.limits);
}

bool RuntimeReadyTasks::accepts_ingress(std::size_t source_index,PortId port,bool drop) noexcept {
    if(!source_matches(source_index,port) || queue->available()>=maximum_submissions)return true;
    if(drop){if(dropped_packets!=UINT64_MAX)++dropped_packets;discontinuity=true;}
    return false;
}

void RuntimeReadyTasks::accept_lineage(const FrameStamp& stamp,DeliveryStamp next) noexcept {
    if(have_lineage && (lineage.generation!=stamp.generation ||
       lineage.producer_epoch!=stamp.producer_epoch || lineage.epoch!=stamp.epoch ||
       lineage.graph_revision!=stamp.graph_revision || delivery.epoch!=next.epoch ||
       delivery.graph_revision!=next.graph_revision))++generation;
    lineage=stamp;
    lineage.stream_id={};
    delivery=next;
    have_lineage=true;
}

bool RuntimeReadyTasks::submit(const PlanNode& prepared,const DataFrameView& frame,
                              const FrameLimits& limits,DeliveryStamp stamp) noexcept {
    const auto next=queue->next_slot();
    if(!next)return false;
    auto& task=work->slots[*next];
    task.node=&prepared;
    task.limits=&limits;
    task.generation=generation;
    stamp_state(task.state,frame.stamp);
    task.status=task.state.extension->retain_for_offload(task.state,frame,limits);
    queue->submit(*next,{prepared.node.id,0,frame.stamp,stamp.graph_revision,stamp.epoch},
        RuntimeReadyTask::evaluate,&task,work);
    return true;
}

} // namespace detail

namespace {
std::size_t frames_per_call(const detail::PlanNode& node) noexcept {
    // FrameBuffer is the pilot's multi-emission path. Its upper bound includes
    // a frame becoming ready on the very first input sample of this packet.
    const auto* contract=std::get_if<signal_contracts::NumericContract>(&node.numeric_input);
    if(!contract || !node.frame_hop)return ReadyTaskQueue::maximum_slots+1;
    const auto samples=contract->shape.extents[0].maximum;
    const auto frames=samples/node.frame_hop+std::uint64_t(samples%node.frame_hop!=0);
    return std::size_t(std::min(frames,std::uint64_t(ReadyTaskQueue::maximum_slots+1)));
}

struct IngressBound {std::size_t source;PortId port;std::size_t submissions;};

class PilotIngress {
    using Node=detail::PlanNode;
    using Bound=std::optional<IngressBound>;
    static constexpr auto over_capacity=ReadyTaskQueue::maximum_slots+1;
    const std::span<const Node> nodes;
    std::vector<Bound> bounds;
public:
    explicit PilotIngress(std::span<const Node> prepared):nodes(prepared),bounds(prepared.size()){}
    Bound resolve(std::size_t selected) noexcept {
        for(std::size_t at=0;at<=selected;++at)bounds[at]=node_bound(at);
        return bounds[selected];
    }
private:
    Bound parent_bound(std::size_t at,std::size_t parent,PortId port) const noexcept {
        if(parent>=at)return {};
        const auto& upstream=nodes[parent];
        if(upstream.operation==domain::ProcessingOperation::Source && external_source(upstream.node.kind))
            return IngressBound{parent,port,1};
        return bounds[parent];
    }
    static bool external_source(domain::NodeKind kind) noexcept {
        using enum domain::NodeKind;
        return kind==AudioSource || kind==NetworkInput || kind==TestSignal;
    }
    static bool triggers(const Node& node,const Node::ScalarInput& input) noexcept {
        if(input.parent==detail::absent)return false;
        // Prepared FFT/polar geometry ports are held at Prepare. Only the
        // actual signal planes enter the paired operation at runtime.
        if(node.operation==domain::ProcessingOperation::Fourier)
            return input.port<(node.node.kind==domain::NodeKind::RealFourier?1u:2u);
        if(node.operation==domain::ProcessingOperation::ComplexPolar)return input.port<2;
        return true;
    }
    static bool same_ingress(const IngressBound& a,const IngressBound& b) noexcept {
        return a.source==b.source && a.port==b.port;
    }
    static bool merge(Bound& result,Bound next,bool same_polar_pair) noexcept {
        if(!next)return false;
        if(!result){result=next;return true;}
        if(!same_ingress(*result,*next))return false;
        result->submissions=same_polar_pair?std::max(result->submissions,next->submissions):
            std::min(over_capacity,result->submissions+next->submissions);
        return true;
    }
    Bound paired_bound(std::size_t at,const Node& node) const noexcept {
        Bound result;
        auto previous=detail::absent;
        for(const auto& input:node.endpoint_plan->inputs) {
            if(!triggers(node,input))continue;
            // The shared PCM RFFT publishes the real/imaginary planes of one
            // interval together, so their polar join submits one result.
            const bool same_polar_pair=node.operation==domain::ProcessingOperation::ComplexPolar &&
                previous==input.parent && nodes[previous].operation==domain::ProcessingOperation::Fourier;
            if(!merge(result,parent_bound(at,input.parent,input.parent_port),same_polar_pair))return {};
            previous=input.parent;
        }
        return result;
    }
    Bound product_bound(std::size_t at,const Node& node) const noexcept {
        const auto& inputs=node.endpoint_plan->inputs;
        if(node.product_frame_input>=inputs.size())return {};
        const auto& frame=inputs[node.product_frame_input];
        auto output=parent_bound(at,frame.parent,frame.parent_port);
        if(!output || !node.node.enabled)return output;
        const auto factor_release=product_factor_release(at,node,*output);
        if(!factor_release)return {};
        // Only the frame lane sets product_pending. A live factor may release
        // the one frame retained across a packet boundary, but adds no frames.
        if(*factor_release)output->submissions=std::min(over_capacity,output->submissions+1);
        return output;
    }
    std::optional<bool> product_factor_release(std::size_t at,const Node& node,const IngressBound& frame) const noexcept {
        const auto& inputs=node.endpoint_plan->inputs;
        bool can_release_prior_frame=false;
        for(std::size_t lane=0;lane<inputs.size();++lane) {
            const auto& factor=inputs[lane];
            if(lane==node.product_frame_input || factor.parent==detail::absent)continue;
            const auto origin=parent_bound(at,factor.parent,factor.parent_port);
            if(!origin || !same_ingress(frame,*origin))return {};
            can_release_prior_frame=true;
        }
        return can_release_prior_frame;
    }
    Bound node_bound(std::size_t at) const noexcept {
        const auto& node=nodes[at];
        const auto op=node.operation;
        if(op==domain::ProcessingOperation::ArrayProduct && node.endpoint_plan)return product_bound(at,node);
        if(domain::paired_processing(op) && node.endpoint_plan)return paired_bound(at,node);
        // Multi-lane routing and clock-driven nodes have no pilot proof yet.
        if(op==domain::ProcessingOperation::Mixer || op==domain::ProcessingOperation::ChannelComparison ||
           ((op==domain::ProcessingOperation::InputSelector || op==domain::ProcessingOperation::Switch) && node.endpoint_plan))
            return {};
        auto bound=parent_bound(at,node.parent,node.parent_port);
        if(bound && node.node.kind==domain::NodeKind::FrameBuffer)
            bound->submissions=std::min(over_capacity,bound->submissions*frames_per_call(node));
        return bound;
    }
};

bool isolated_branch(const domain::NumericProcessingGraph& graph,domain::NodeId selected) {
    std::vector<domain::NodeId> reachable{selected};
    for(std::size_t i=0;i<reachable.size();++i)
        for(const auto& edge:graph.edges)
            if(edge.from==reachable[i] && std::ranges::find(reachable,edge.to)==reachable.end())
                reachable.push_back(edge.to);
    return std::ranges::none_of(graph.edges,[&](const auto& edge){
        return edge.to!=selected && std::ranges::find(reachable,edge.to)!=reachable.end() &&
            std::ranges::find(reachable,edge.from)==reachable.end();
    });
}

bool charge_resource(std::size_t& retained,std::size_t unit,std::size_t count,std::size_t maximum) noexcept {
    std::size_t added=0;
    return detail::numeric_mul(unit,count,added) && detail::numeric_add(retained,added) && retained<=maximum;
}
bool charge_ready_instances(domain::ProcessingResources& total,domain::ProcessingResources cost,
    const domain::ProcessingResources& maximum,std::size_t slots) noexcept {
    constexpr auto bookkeeping=sizeof(ReadyTaskQueue)+sizeof(detail::RuntimeReadyTasks)+sizeof(detail::RuntimeReadyWork);
    return detail::numeric_add(cost.plan_bytes,sizeof(detail::RuntimeReadyTask)) &&
        charge_resource(total.plan_bytes,cost.plan_bytes,slots,maximum.plan_bytes) &&
        charge_resource(total.plan_bytes,bookkeeping,1,maximum.plan_bytes) &&
        charge_resource(total.payload_bytes,cost.payload_bytes,slots,maximum.payload_bytes) &&
        charge_resource(total.scratch_bytes,cost.scratch_bytes,slots,maximum.scratch_bytes);
}
bool charge_ready_peak(std::size_t& peak,const domain::ProcessingResources& added,std::size_t limit) noexcept {
    return charge_resource(peak,added.plan_bytes,1,limit) &&
        charge_resource(peak,added.payload_bytes,1,limit) && charge_resource(peak,added.scratch_bytes,1,limit);
}
void add_ready_memory(graph_core::MemoryRequirements& memory,const domain::ProcessingResources& added) noexcept {
    memory.state_bytes+=added.plan_bytes;
    memory.buffer_bytes+=added.payload_bytes;
    memory.scratch_bytes+=added.scratch_bytes;
}
bool ready_task_supported(const NumericRuntimeProfile& profile,const detail::State& state) noexcept {
    const auto slots=profile.ready_task_slots;
    return state.extension && state.extension->permits_offload() && slots && slots<=ReadyTaskQueue::maximum_slots &&
        profile.ready_task_workers && profile.ready_task_workers<=slots;
}
std::unique_ptr<detail::RuntimeReadyTasks> make_ready_tasks(const std::shared_ptr<const PreparedGraph>& plan,
    const NumericRuntimeProfile& profile,const detail::State& state,std::size_t selected,const IngressBound& bound) {
    auto ready=std::make_unique<detail::RuntimeReadyTasks>(plan,profile.ready_task_slots,*profile.ready_task_executor,profile.ready_task_workers);
    ready->node=selected;
    ready->source=bound.source;
    ready->source_port=bound.port;
    ready->maximum_submissions=bound.submissions;
    for(auto& task:ready->work->slots){task.state=state;task.state.extension->rebind_outputs(task.state);}
    return ready;
}
} // namespace

Status NumericPreparation::reserve_ready_resources(const detail::PlanNode& node,std::size_t slots) {
    domain::ResolvedProcessingNode resolved;
    if(!domain::resolve_processing_node(g.nodes[node.configured],profile.admission,resolved))return Status::invalid_argument;
    const auto caps=PreparedGraph::numeric_capabilities(profile);
    const auto cost=caps.query(caps.context,resolved,caps.profile).resources;
    auto charged=admission.resources;
    if(!charge_ready_instances(charged,cost,profile.resources.maximum,slots))return Status::exhausted;
    const domain::ProcessingResources added{charged.plan_bytes-admission.resources.plan_bytes,
        charged.payload_bytes-admission.resources.payload_bytes,charged.scratch_bytes-admission.resources.scratch_bytes};
    auto peak=admission.peak_bytes;
    if(!charge_ready_peak(peak,added,profile.resources.max_peak_bytes))return Status::exhausted;
    add_ready_memory(plan->impl_->memory,added);
    plan->impl_->numeric_admission=domain::ProcessingGraphAdmission{admission.node_count,charged,peak};
    return Status::ok;
}

Status NumericPreparation::prepare_ready_tasks() {
    if(!profile.ready_task_executor)return Status::ok;
    const auto selected=detail::index(plan->impl_->nodes,profile.ready_task_node);
    return selected==detail::absent?Status::ok:prepare_ready_task(selected);
}

Status NumericPreparation::prepare_ready_task(std::size_t selected) {
    const auto& nodes=plan->impl_->nodes;
    const auto& node=nodes[selected];
    const auto& state=c->impl_->states[selected];
    if(!ready_task_supported(profile,state) || !isolated_branch(g,node.node.id))return Status::incompatible_contract;
    const auto bound=PilotIngress(std::span(nodes).first(selected+1)).resolve(selected);
    if(!bound)return Status::incompatible_contract;
    if(bound->submissions>profile.ready_task_slots)return Status::exhausted;
    const auto result=reserve_ready_resources(node,profile.ready_task_slots);
    if(result!=Status::ok)return result;
    c->impl_->ready=make_ready_tasks(plan,profile,state,selected,*bound);
    return Status::ok;
}
} // namespace dataflow_runtime
