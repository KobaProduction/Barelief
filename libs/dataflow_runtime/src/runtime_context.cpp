#include "runtime_internal.h"
#include "history_execution.h"
#include "history_publication.h"
#include "streaming_rhythm_publication.h"
#include <algorithm>
#include <exception>
#include <new>
#include <stdexcept>

namespace dataflow_runtime {
using namespace detail;
using namespace domain;
using namespace signal_contracts;
RuntimeContext::RuntimeContext() : impl_(std::make_unique<Impl>()) {}
bool RuntimeContext::has_pending_tasks() const noexcept {
    return impl_ && impl_->tasks && (impl_->tasks->pending() || impl_->tasks->detached_history_read());
}
bool RuntimeContext::has_ready_completions() const noexcept {
    return impl_ && impl_->tasks && impl_->tasks->completions();
}
void RuntimeContext::release_read_barriers() noexcept {
    if(impl_ && impl_->tasks)impl_->tasks->release_reads();
}
SchedulerDiagnostics RuntimeContext::scheduler_diagnostics() const noexcept {
    return impl_ && impl_->tasks?impl_->tasks->diagnostics():SchedulerDiagnostics{};
}
std::uint64_t RuntimeContext::mutation_revision() const noexcept {return impl_?impl_->mutation_revision:0;}
RuntimeContext::~RuntimeContext() = default;
std::unique_ptr<RuntimeContext::Impl> RuntimeContext::copy_quiescent(const RuntimeContext& source) {
    if(source.has_pending_tasks()){
#if defined(__cpp_exceptions)
        throw std::logic_error("RuntimeContext copy requires a quiescent source");
#else
        std::terminate();
#endif
    }
    return source.impl_?std::make_unique<Impl>(*source.impl_):std::make_unique<Impl>();
}
namespace {
void rebind_copied_states(std::span<State> states) noexcept {
    for(auto& state:states){
        if(!state.numeric_stamp.stream_id.empty())state.numeric_stamp.stream_id={state.stream_storage.data(),state.numeric_stamp.stream_id.size()};
        if(state.extension)state.extension->rebind_outputs(state);
    }
}
}
RuntimeContext::RuntimeContext(const RuntimeContext& c)
    :impl_(copy_quiescent(c)) {
    rebind_copied_states(impl_->states);
    if(c.impl_ && c.impl_->tasks)invalidate_corrected_public(impl_->states);
    if(!c.impl_ || !c.impl_->tasks)return;
    impl_->tasks=c.impl_->tasks->clone_quiescent(impl_->state_storage);
    if(impl_->tasks)return;
#if defined(__cpp_exceptions)
    throw std::bad_alloc{};
#else
    std::terminate();
#endif
}
RuntimeContext &RuntimeContext::operator=(const RuntimeContext &c) {
    if(this!=&c){RuntimeContext copy(c);impl_.swap(copy.impl_);}
    return *this;
}
RuntimeContext::RuntimeContext(RuntimeContext &&) noexcept = default;
RuntimeContext &RuntimeContext::operator=(RuntimeContext &&) noexcept = default;
ReadyTaskQueue* RuntimeContext::ready_task_queue() noexcept {
    if(impl_ && impl_->tasks)return impl_->tasks->queue().get();
    return nullptr;
}
std::uint64_t RuntimeContext::dropped_ready_task_packets() const noexcept {
    if(impl_ && impl_->tasks)return impl_->tasks->diagnostics().dropped_packets;
    return 0;
}
std::uint64_t RuntimeContext::failed_ready_task_commits() const noexcept {
    if(impl_ && impl_->tasks)return impl_->tasks->failed_commits();
    return 0;
}
Status RuntimeContext::last_ready_task_commit_error() const noexcept {
    if(impl_ && impl_->tasks)return impl_->tasks->last_error();
    return Status::ok;
}
void RuntimeContext::set_numeric_failure_observer(NumericNodeFailureCallback callback,void* user) noexcept {
    if(impl_ && impl_->tasks)impl_->tasks->set_failure_observer(callback,user);
}
void RuntimeContext::set_ready_task_route_observer(ReadyTaskRouteTraceCallback callback,void* user) noexcept {
    if(impl_ && impl_->tasks)impl_->tasks->set_route_observer(callback,user);
}
void RuntimeContext::set_numeric_source_acceptance_observer(NumericSourceAcceptanceCallback callback,void* user) noexcept {
    if(impl_ && impl_->tasks)impl_->tasks->set_source_acceptance_observer(callback,user);
}
std::uint64_t RuntimeContext::numeric_publication_ingress(const graph_core::frames::PublicationToken& token) const noexcept {
    return impl_ && impl_->tasks?impl_->tasks->publication_ingress(token):0;
}
std::uint64_t RuntimeContext::numeric_publication_invocation(const graph_core::frames::PublicationToken& token) const noexcept {
    return impl_ && impl_->tasks?impl_->tasks->publication_invocation(token):0;
}
std::optional<StreamingPublicationReceipt> RuntimeContext::streaming_publication_receipt(const graph_core::frames::PublicationToken& token) const noexcept {
    return impl_ && impl_->tasks?impl_->tasks->streaming_publication_receipt(token):std::nullopt;
}
bool RuntimeContext::numeric_output_depends_on(PortIdentity output,NodeId source) const noexcept {
    return impl_ && impl_->tasks && impl_->tasks->output_depends_on(output,source);
}
void PreparedGraph::cancel_ready_tasks(RuntimeContext& context) const noexcept {
    if(context.impl_ && context.impl_->plan==this && context.impl_->tasks)context.impl_->tasks->cancel();
}
namespace {
void clear_ingress_state(const PlanNode& node,State& state) noexcept {
    const auto stamp=empty_history_stamp(state.numeric_stamp);
    clear_node_state(node,state);
    if(node.operation==ProcessingOperation::History)state.numeric_stamp=stamp;
}

const RoutingAlias* history_alias(std::span<const RoutingAlias> aliases,NodeId id) noexcept {
    for(const auto& alias:aliases)
        if(alias.node==id && alias.kind==NodeKind::Reroute)return &alias;
    return nullptr;
}
bool history_query_contract(const PreparedGraph& graph,const PlanNode& node,PortId port) noexcept {
    const auto direction=node.operation==ProcessingOperation::Sink?PortDirection::Input:PortDirection::Output;
    const auto contract=graph.port_contract(node.node.id,direction,port);
    const auto* numeric=contract?std::get_if<NumericContract>(&*contract):nullptr;
    return numeric && (numeric->shape.rank==Rank::Matrix || numeric->semantic==Semantic::History);
}
struct HistoryReadRequest {
    std::size_t node;
    PortId port;
    DataFrameView& output;
    std::uint64_t* filled;
    std::uint64_t* ordinal;
    graph_core::frames::HistoryStorageRevision* storage;

    Status read(std::span<const PlanNode> nodes,std::span<const State> states,GraphTasks* tasks,
        bool latest,bool ordered) const noexcept {
        if(latest && tasks)return tasks->query_latest_history(node,port,output,filled,ordinal,storage);
        if(ordered && tasks)return tasks->query_history(node,port,output,filled,ordinal,storage);
        return query_history_publication(nodes,states,node,port,output,filled,ordinal,storage);
    }
};
bool history_descendant(std::span<const PlanNode> nodes,std::size_t at,std::size_t source) noexcept {
    if(nodes[at].operation!=ProcessingOperation::History)return false;
    while(nodes[at].parent!=absent && at!=source)at=nodes[at].parent;
    return at==source;
}
void clear_source_dependents(std::span<const PlanNode> nodes,std::span<State> states,std::size_t root,std::vector<NodeId>& changed) {
    for(std::size_t i=0;i<nodes.size();++i)if(nodes[i].clock==root || history_descendant(nodes,i,root)){
        clear_ingress_state(nodes[i],states[i]);changed.push_back(nodes[i].node.id);
    }
}
void rebase_producer_stamps(std::span<State> states,std::uint64_t previous,std::uint64_t next,std::uint64_t generation) noexcept {
    for(auto& state:states)if(state.numeric_marker && state.numeric_stamp.producer_epoch==previous){
        state.numeric_stamp.producer_epoch=next;state.numeric_stamp.generation=generation;
    }
}
}
Status PreparedGraph::history(NodeId id,std::uint16_t port,const RuntimeContext& context,DataFrameView& output,std::uint64_t* filled,std::uint64_t* ordinal) const noexcept {
    return history_impl(id,port,context,output,filled,ordinal,HistoryRead::Ordered);
}
Status PreparedGraph::history_impl(NodeId id,PortId port,const RuntimeContext& context,DataFrameView& output,
    std::uint64_t* filled,std::uint64_t* ordinal,HistoryRead mode,graph_core::frames::HistoryStorageRevision* storage) const noexcept {
    if(!context.impl_ || context.impl_->plan!=this)return Status::invalid_argument;
    if(const auto* alias=history_alias(impl_->routing_aliases,id)){
        if(port)return Status::invalid_argument;
        return alias->source<0?Status::unavailable:history_impl(alias->source,alias->source_port,context,output,filled,ordinal,mode,storage);
    }
    const auto at=index(impl_->nodes,id);if(at==absent)return Status::invalid_argument;
    if(!history_query_contract(*this,impl_->nodes[at],port))return Status::incompatible_contract;
    // Owner-serialized inline reads can inspect multiple quiescent endpoints.
    // Only work that can still write requires the bounded asynchronous fence.
    const bool asynchronous=impl_->numeric_profile.ready_task_executor || context.has_pending_tasks();
    const HistoryReadRequest request{at,port,output,filled,ordinal,storage};
    return request.read(impl_->nodes,context.impl_->states,context.impl_->tasks.get(),
        mode==HistoryRead::LatestCommitted,mode==HistoryRead::Ordered && asynchronous);
}
std::vector<NodeId> PreparedGraph::clear_ingress(NodeId id,RuntimeContext& context) const {
    std::vector<NodeId> changed;clear_ingress(id,context,changed);return changed;
}
Status PreparedGraph::clear_ingress(NodeId id,RuntimeContext& context,std::vector<NodeId>& changed) const {
    if(!context.impl_ || context.impl_->plan!=this)return Status::invalid_argument;
    const auto root=index(impl_->nodes,id);if(root==absent || impl_->nodes[root].operation!=ProcessingOperation::Source)return Status::invalid_argument;
    if(context.has_pending_tasks())return Status::would_block;
    if(context.impl_->mutation_revision==UINT64_MAX)return Status::exhausted;
    context.release_read_barriers();
    clear_source_dependents(impl_->nodes,context.impl_->states,root,changed);
    ++context.impl_->mutation_revision;
    if(context.impl_->tasks)context.impl_->tasks->synchronize_admission();
    return Status::ok;
}
Status PreparedGraph::reset_history(NodeId id,RuntimeContext& context) const noexcept {
    if(!context.impl_ || context.impl_->plan!=this)return Status::invalid_argument;
    const auto at=index(impl_->nodes,id);if(at==absent || impl_->nodes[at].operation!=ProcessingOperation::History)return Status::invalid_argument;
    if(context.has_pending_tasks())return Status::would_block;
    if(context.impl_->mutation_revision==UINT64_MAX)return Status::exhausted;
    if(!history_state_usable(context.impl_->states[at]))return Status::exhausted;
    context.release_read_barriers();
    clear_node_state(impl_->nodes[at],context.impl_->states[at]);
    ++context.impl_->mutation_revision;return Status::ok;
}
bool PreparedGraph::marker_current(NodeId id,const FrameStamp& stamp,const RuntimeContext& context) const noexcept {
    if(!context.impl_ || context.impl_->plan!=this)return false;
    const auto at=index(impl_->nodes,id);if(at==absent)return false;
    if(context.impl_->tasks && context.impl_->tasks->node_busy(at))return false;
    const auto& state=context.impl_->states[at];
    return state.numeric_marker&&stamp.producer_epoch==state.numeric_stamp.producer_epoch&&stamp.generation==state.numeric_stamp.generation;
}
Status PreparedGraph::rebase_local_producers(RuntimeContext& context,std::uint64_t previous,std::uint64_t next,std::uint64_t generation) const noexcept {
    if(!context.impl_ || context.impl_->plan!=this)return Status::invalid_argument;
    if(context.has_pending_tasks())return Status::would_block;
    if(context.impl_->mutation_revision==UINT64_MAX)return Status::exhausted;
    context.release_read_barriers();
    rebase_producer_stamps(context.impl_->states,previous,next,generation);
    ++context.impl_->mutation_revision;
    if(context.impl_->tasks)context.impl_->tasks->synchronize_admission();
    return Status::ok;
}
namespace {
class StateRefresh {
    const std::span<const PlanNode> nodes,prior_nodes;
    const std::span<State> states;
    const std::span<const State> prior_states;
    const NumericProcessingGraph& graph;
    const bool same_interval;
    struct Frame {const PlanNode& node;const PlanNode& prior;State& next;const State& before;std::size_t prior_index;};
    static NodeId producer_id(std::span<const PlanNode> nodes,std::size_t parent) noexcept {return parent==absent?NodeId(-1):nodes[parent].node.id;}
    static PortId endpoint_port(const PlanNode& node,std::size_t slot) noexcept {
        return node.scalar_view()?node.endpoint_plan->inputs[slot].port:PortId(slot);
    }
    static std::uint64_t successor_generation(std::uint64_t before) noexcept {
        return before==UINT64_MAX?before:before+1;
    }
    static void reset_publications(const Frame& frame) noexcept {
        for(std::size_t slot=0;slot<frame.next.history_sources.size();++slot){
            const auto old=history_port_slot(frame.prior,endpoint_port(frame.node,slot));
            if(old>=frame.before.history_sources.size())continue;
            frame.next.history_generations[slot]=successor_generation(frame.before.history_generations[old]);
            frame.next.history_versions[slot]=frame.before.history_versions[old];
            frame.next.history_sources[slot]={};
        }
    }
    static void copy_publication(const Frame& frame,std::size_t slot,std::size_t old) noexcept {
        auto& next=frame.next;const auto& before=frame.before;
        next.history_sources[slot]=before.history_sources[old];
        next.history_generations[slot]=before.history_generations[old];next.history_versions[slot]=before.history_versions[old];
        const auto count=before.history_stream_sizes[old],planes=before.history_sources[old].plane_count;
        if(count>next.history_streams[slot].size() || planes>next.history_planes[slot].size()){
            next.history_sources[slot].known=false;return;
        }
        next.history_stream_sizes[slot]=count;next.history_sources[slot].stamp.stream_id={};
        std::copy_n(before.history_streams[old].begin(),count,next.history_streams[slot].begin());
        std::copy_n(before.history_planes[old].begin(),planes,next.history_planes[slot].begin());
    }
    static void copy_publications(const Frame& frame) noexcept {
        for(std::size_t slot=0;slot<frame.next.history_sources.size();++slot){
            const auto old=history_port_slot(frame.prior,endpoint_port(frame.node,slot));
            if(old<frame.before.history_sources.size())copy_publication(frame,slot,old);
        }
    }
    static void copy_source_histories(const Frame& frame) noexcept {
        for(std::size_t port=0;port<frame.next.source_histories.size() && port<frame.before.source_histories.size();++port){
            auto previous_owner=frame.next.source_histories[port].ingress_owner;
            frame.next.source_histories[port]=frame.before.source_histories[port];
        }
    }
    void reset_frame(const Frame& frame) const noexcept {
        reset_publications(frame);
        if(frame.node.clock_reset)return;
        frame.next.output_sequence=frame.before.output_sequence;
    }
    void copy_identity(const Frame& frame) const noexcept {
        auto& next=frame.next;const auto& before=frame.before;
        next.frames=before.frames;next.oldest=before.oldest;next.row_ordinal=before.row_ordinal;
        next.history_origin=before.history_origin;next.history_origin_port=before.history_origin_port;next.history_origin_valid=before.history_origin_valid;
        next.numeric_marker=before.numeric_marker;stamp_state(next,before.numeric_stamp);next.last_sequence=before.last_sequence;
        next.retired=before.retired;next.retired_count=before.retired_count;next.retired_next=before.retired_next;
    }
    void copy_schedule(const Frame& frame) const noexcept {
        auto& next=frame.next;const auto& before=frame.before;
        next.progress=before.progress;next.remainder=before.remainder;next.hop=before.hop;next.output_sequence=before.output_sequence;
        next.pending_discontinuity=before.pending_discontinuity;next.stats=before.stats;
        if(next.route_state.size()==before.route_state.size())std::copy(before.route_state.begin(),before.route_state.end(),next.route_state.begin());
        if(next.source_stamps.size()==before.source_stamps.size()){
            std::copy(before.source_stamps.begin(),before.source_stamps.end(),next.source_stamps.begin());std::copy(before.source_markers.begin(),before.source_markers.end(),next.source_markers.begin());
        }
    }
    void copy_generator(const Frame& frame) const noexcept {
        if(frame.node.node.kind!=NodeKind::SignalGenerator)return;
        auto& oscillator=*std::get<OscillatorKernel>(frame.next.kernel).value;oscillator=*std::get<OscillatorKernel>(frame.before.kernel).value;
        (void)oscillator.update(std::get<SignalGeneratorProcessingParameters>(graph.nodes[frame.node.configured].parameters).oscillators);
    }
    bool copy_kernels(const Frame& frame) const {
        if(frame.next.extension && (!frame.before.extension ||
           (frame.next.extension->copy_state_from(*frame.before.extension)!=Status::ok &&
            frame.next.extension->clone_compatible_state_from(*frame.before.extension)!=Status::ok)))return false;
        copy_generator(frame);
        if(frame.node.operation==ProcessingOperation::MusicTransform && !std::get<PreparedOperationKernel>(frame.next.kernel).copy_state_from(std::get<PreparedOperationKernel>(frame.before.kernel)))return false;
        if(frame.node.node.kind==NodeKind::PcmResampler && !std::get<ResamplerKernel>(frame.next.kernel).operation().copy_state_from(std::get<ResamplerKernel>(frame.before.kernel).operation()))return false;
        if(frame.node.selector_changed){frame.next.pending_discontinuity=true;
            if(frame.node.operation==ProcessingOperation::InputSelector && frame.node.endpoint_plan)std::fill(frame.next.source_markers.begin(),frame.next.source_markers.end(),false);}
        return true;
    }
    bool mixer_input_matches(const PlanNode::ScalarInput& next,const PlanNode::ScalarInput& before) const noexcept {
        return next.parent_port==before.parent_port && producer_id(nodes,next.parent)==producer_id(prior_nodes,before.parent) && producer_id(nodes,next.clock)==producer_id(prior_nodes,before.clock) && (next.parent==absent || !nodes[next.parent].clock_reset);
    }
    static void copy_queue_markers(MixerQueue& next,const MixerQueue& before) noexcept {
        next.last_input=before.last_input;next.last_input.stream_id={};next.input_marker=before.input_marker;
        next.boundary=before.boundary;next.boundary.stream_id={};next.boundary_marker=before.boundary_marker;
        next.count=std::min(next.samples.size(),before.count);next.head=0;next.dropped=before.dropped;next.underrun=before.underrun;next.discontinuity=before.discontinuity;
        next.aligned_start_watermark=before.aligned_start_watermark;next.aligned_start_valid=before.aligned_start_valid;
    }
    static void copy_queue_stamps(MixerQueue& next,const MixerQueue& before) noexcept {
        next.stamps=before.stamps;next.stamp_head=before.stamp_head;next.stamp_count=before.stamp_count;
        for(std::size_t slot=0;slot<2;++slot)if(next.coordinates[slot].size()==before.coordinates[slot].size())std::copy(before.coordinates[slot].begin(),before.coordinates[slot].end(),next.coordinates[slot].begin());
    }
    static void copy_queue_samples(MixerQueue& next,const MixerQueue& before) noexcept {
        for(std::size_t index=0;index<next.count;++index){
            const auto slot=(before.head+before.count-next.count+index)%before.samples.size();next.samples[index]=before.samples[slot];
            if(!next.aligned.empty() && !before.aligned.empty())next.aligned[index]=before.aligned[slot];
            if(!next.provenance.empty())next.provenance[index]=before.provenance[slot];
        }
    }
    void copy_mixer_lane(const Frame& frame,std::size_t lane) const noexcept {
        auto& next=frame.next.mixer_queues[lane];const auto& incoming=frame.node.endpoint_plan->inputs[lane];const auto& old_inputs=frame.prior.endpoint_plan->inputs;
        const auto found=std::find_if(old_inputs.begin(),old_inputs.end(),[&](const auto& input){return input.port==incoming.port;});
        if(found==old_inputs.end() || !mixer_input_matches(incoming,*found)){next.discontinuity=true;return;}
        const auto& before=frame.before.mixer_queues[std::size_t(found-old_inputs.begin())];copy_queue_markers(next,before);copy_queue_stamps(next,before);copy_queue_samples(next,before);
    }
    void copy_mixer(const Frame& frame) const noexcept {
        if((frame.node.operation!=ProcessingOperation::Mixer && frame.node.operation!=ProcessingOperation::ChannelComparison) || frame.next.mixer_queues.size()!=frame.before.mixer_queues.size())return;
        for(std::size_t lane=0;lane<frame.next.mixer_queues.size();++lane)copy_mixer_lane(frame,lane);
    }
    void resize_mask(const Frame& frame,std::size_t slot,std::size_t old) const noexcept {
        if(old>=frame.before.history_sources.size())return;
        auto& next=frame.next.route_masks[slot];const auto& before=frame.before.route_masks[old];
        const auto& retained=frame.before.history_sources[old];
        const auto capacity=next.size()/2,prior_capacity=before.size()/2,kept=std::min(std::size_t(retained.filled),capacity);
        if(!retained.known || !prior_capacity || retained.capacity!=prior_capacity || retained.actual[0]<kept)return;
        for(std::size_t row=0;row<kept;++row){
            const auto from=(retained.oldest+retained.actual[0]-kept+row)%prior_capacity,to=capacity-kept+row;
            next[to]=next[to+capacity]=before[from];
        }
    }
    void copy_masks(const Frame& frame) const noexcept {
        auto& next=frame.next;const auto& before=frame.before;
        for(std::size_t slot=0;slot<next.route_masks.size();++slot){
            const auto old=history_port_slot(frame.prior,endpoint_port(frame.node,slot));
            if(old>=before.route_masks.size())continue;
            if(next.route_masks[slot].size()==before.route_masks[old].size())std::copy(before.route_masks[old].begin(),before.route_masks[old].end(),next.route_masks[slot].begin());
            else if(!next.route_masks[slot].empty())resize_mask(frame,slot,old);
        }
    }
    void copy_ingress(const Frame& frame) const noexcept {
        auto previous_owner=frame.next.ingress_owner;frame.next.ingress_owner=frame.before.ingress_owner;frame.next.owned_ingress=frame.before.owned_ingress;
        copy_source_histories(frame);copy_masks(frame);
    }
    void copy_window(const Frame& frame) const noexcept {
        auto& next=frame.next;const auto& before=frame.before;
        if(next.pcm.size()==before.pcm.size())std::copy(before.pcm.begin(),before.pcm.end(),next.pcm.begin());
        if(next.pcm16.size()==before.pcm16.size())std::copy(before.pcm16.begin(),before.pcm16.end(),next.pcm16.begin());
        if(frame.node.operation==ProcessingOperation::Mixer && !same_interval){next.progress=next.hop=0;next.remainder=0;next.pending_discontinuity=true;}
    }
    static bool needs_history_resize(const Frame& frame) noexcept {
        return (frame.node.operation==ProcessingOperation::History || (frame.node.operation==ProcessingOperation::Converter && !frame.node.identity_bypass && frame.before.history_origin_valid)) && !frame.next.numeric_outputs.empty() && std::get<NumericContract>(frame.node.numeric_outputs[0]).semantic==Semantic::History && frame.next.numeric_outputs[0].actual[0]!=frame.before.numeric_outputs[0].actual[0];
    }
    static void copy_history_row(const NumericView& source,MutableNumericView& target,DType dtype,
                                 std::size_t plane,std::size_t from,std::size_t to,std::size_t columns) noexcept {
        for(std::size_t column=0;column<columns;++column) {
            std::uint64_t bits=0;
            const bool vector=source.contract->shape.rank==Rank::Vector;
            (void)load_bits(source,{plane,from,vector?0:column},dtype,bits);
            (void)store_bits(target,{plane,to,vector?0:column},dtype,bits);
        }
    }
    static void resize_history_values(const Frame& frame,std::size_t kept) noexcept {
        auto& next=frame.next.numeric_outputs[0];const auto& before=frame.before.numeric_outputs[0];const auto& contract=std::get<NumericContract>(frame.node.numeric_outputs[0]);
        const auto& old_contract=std::get<NumericContract>(frame.prior.numeric_outputs[0]);
        NumericView source{&old_contract,before.storage(),before.planes,{frame.before.frames,before.actual[1]},{before.actual[0],frame.before.oldest,{}},{}};
        MutableNumericView target{&contract,next.storage(),next.planes,next.actual,{next.actual[0],0,{}},{}};
        for(std::size_t plane=0;plane<next.planes.size();++plane)
            for(std::size_t row=0;row<kept;++row)
                copy_history_row(source,target,contract.dtype,plane,frame.before.frames-kept+row,next.actual[0]-kept+row,next.actual[1]);
    }
    static void resize_history_coordinates(const Frame& frame,std::size_t kept) noexcept {
        auto& next=frame.next.numeric_outputs[0];const auto& before=frame.before.numeric_outputs[0];
        if(!next.coordinates[0].empty())for(std::size_t row=0;row<kept;++row){
            const auto physical=(frame.before.oldest+frame.before.frames-kept+row)%before.actual[0],to=next.actual[0]-kept+row;
            std::copy_n(before.coordinates[0].begin()+physical*8,8,next.coordinates[0].begin()+to*8);std::copy_n(before.coordinates[0].begin()+physical*8,8,next.coordinates[0].begin()+(to+next.actual[0])*8);
        }
        if(next.coordinates[1].size()==before.coordinates[1].size())std::copy(before.coordinates[1].begin(),before.coordinates[1].end(),next.coordinates[1].begin());
    }
    static void resize_history_progress(const Frame& frame,std::size_t kept) noexcept {
        frame.next.frames=frame.next.numeric_outputs[0].actual[0];frame.next.oldest=0;frame.next.progress=kept;
        if(frame.node.operation!=ProcessingOperation::History)return;
        auto& count=frame.next.numeric_outputs[1];const auto& contract=std::get<NumericContract>(frame.node.numeric_outputs[1]);
        MutableNumericView output{&contract,count.storage(),count.planes,count.actual,{},{}};(void)store_element(output,{0,0,0},std::uint64_t(kept));
    }
    static void resize_history(const Frame& frame) noexcept {
        const auto kept=std::min(frame.before.progress,frame.next.numeric_outputs[0].actual[0]);
        resize_history_values(frame,kept);resize_history_coordinates(frame,kept);resize_history_progress(frame,kept);
    }
    static void copy_output(const Frame& frame,std::size_t port) noexcept {
        auto& next=frame.next.numeric_outputs[port];const auto& before=frame.before.numeric_outputs[port];
        if(next.storage().size()!=before.storage().size())return;
        std::copy(before.storage().begin(),before.storage().end(),next.storage().begin());
        if(frame.next.extension)next.actual=before.actual;
        // MIDI coordinates belong to the new prepared range/tuning.
        for(std::size_t axis=0;axis<2;++axis)if(!(frame.node.node.kind==NodeKind::MusicalSpectrogram && port==3 && axis==0) && next.coordinates[axis].size()==before.coordinates[axis].size())std::copy(before.coordinates[axis].begin(),before.coordinates[axis].end(),next.coordinates[axis].begin());
    }
    static void copy_outputs(const Frame& frame) noexcept {
        if(needs_history_resize(frame)){resize_history(frame);return;}
        // New immutable banks retain coefficients from the new declaration.
        if(frame.node.node.kind==NodeKind::WindowFunction || frame.node.operation==ProcessingOperation::ArrayFill)return;
        for(std::size_t port=0;port<frame.next.numeric_outputs.size() && port<frame.before.numeric_outputs.size();++port)copy_output(frame,port);
    }
    static bool changed_output_storage(const Frame& frame,std::size_t slot,std::size_t old) noexcept {
        if(slot>=frame.next.numeric_outputs.size() || old>=frame.before.numeric_outputs.size())return false;
        const auto& next=frame.next.numeric_outputs[slot];const auto& before=frame.before.numeric_outputs[old];
        return next.storage().size()!=before.storage().size() || next.actual!=before.actual ||
            next.coordinates[0].size()!=before.coordinates[0].size() || next.coordinates[1].size()!=before.coordinates[1].size();
    }
    static bool changed_mask_storage(const Frame& frame,std::size_t slot,std::size_t old) noexcept {
        return slot<frame.next.route_masks.size() && old<frame.before.route_masks.size() &&
            frame.next.route_masks[slot].size()!=frame.before.route_masks[old].size();
    }
    static void advance_changed_generations(const Frame& frame) noexcept {
        for(std::size_t slot=0;slot<frame.next.history_sources.size();++slot){
            const auto old=history_port_slot(frame.prior,endpoint_port(frame.node,slot));
            if(old>=frame.before.history_sources.size())continue;
            if(changed_output_storage(frame,slot,old) || changed_mask_storage(frame,slot,old))
                frame.next.history_generations[slot]=successor_generation(frame.before.history_generations[old]);
        }
    }
    static NumericView resized_history_view(const Frame& frame) noexcept {
        const auto& state=frame.next;const auto& buffer=state.numeric_outputs[0];
        const auto& contract=std::get<NumericContract>(frame.node.numeric_outputs[0]);
        NumericView result{&contract,buffer.storage(),buffer.planes,{state.frames,buffer.actual[1]},
            {buffer.actual[0],state.oldest,{}},{}};
        for(std::size_t axis=0;axis<2;++axis)if(!buffer.coordinates[axis].empty()){
            const auto offset=axis?0:state.oldest*8;
            result.coordinates.axes[axis]={buffer.coordinates[axis].data()+offset,result.actual[axis]*8};
        }
        select_filled_history(frame.node,state,result);return result;
    }
    static void renew_history_publication(const Frame& frame) noexcept {
        const bool resized=needs_history_resize(frame);
        if(frame.next.history_sources.empty() || (!resized && frame.node.history_filled_only==frame.prior.history_filled_only))return;
        auto& state=frame.next;auto prior=state.history_sources[0];if(!prior.known)return;
        const auto value=resized_history_view(frame);const DataFrameView output{prior.stamp,value};
        prior.filled=state.progress;prior.row_ordinal=state.row_ordinal;
        auto publication=capture_history_publication(frame.node,state,0,output,output,prior,prior.delivery,prior.causal_ticket);
        const std::string_view stream{state.history_streams[0].data(),state.history_stream_sizes[0]};
        if(commit_history_publication(frame.node,state,0,publication,stream,value.planes,resized)!=Status::ok)state.history_sources[0]={};
    }
    static bool reads_local_history(const Frame& sink,const Frame& owner) noexcept {
        if(owner.node.operation!=ProcessingOperation::History || !needs_history_resize(owner) ||
           owner.next.history_sources.empty() || !owner.next.history_sources[0].known || sink.before.history_sources.empty())return false;
        const auto& before=sink.before.history_sources[0];
        return before.known && before.stamp.available && before.storage==PortIdentity{owner.prior.node.id,0} &&
            before.storage_generation==history_owner_generation(owner.prior,owner.before,0) &&
            before.storage_version==history_owner_version(owner.prior,owner.before,0);
    }
    void refresh_resized_sink(const Frame& sink,const Frame& owner) const noexcept {
        auto value=resized_history_view(owner);
        const auto& prior=sink.before.history_sources[0];
        if(prior.mask==PortIdentity{sink.prior.node.id,0} && !sink.next.route_masks.empty() && !sink.next.route_masks[0].empty()) {
            std::fill(sink.next.route_masks[0].begin(),sink.next.route_masks[0].end(),std::byte{0});
            resize_mask(sink,0,0);
            value.ring.silence_mask=std::span<const std::byte>(sink.next.route_masks[0]).subspan(value.ring.oldest,value.ring.capacity);
        }
        const DataFrameView out{prior.stamp,value};
        auto publication=capture_history_publication(sink.node,sink.next,0,out,out,owner.next.history_sources[0],prior.delivery,prior.causal_ticket);
        const std::string_view stream{sink.before.history_streams[0].data(),sink.before.history_stream_sizes[0]};
        if(commit_history_publication(sink.node,sink.next,0,publication,stream,value.planes)!=Status::ok)sink.next.history_sources[0]={};
    }
    void rebind_direct_history_sink(const Frame& sink) const noexcept {
        if(sink.node.operation!=ProcessingOperation::Sink || sink.node.reset || !sink.node.node.enabled || !sink.prior.node.enabled ||
           sink.node.parent==absent || sink.prior.parent==absent || sink.node.parent_port || sink.prior.parent_port ||
           sink.next.history_sources.empty())return;
        const auto next=sink.node.parent,before=sink.prior.parent;
        if(nodes[next].node.id!=prior_nodes[before].node.id)return;
        const Frame owner{nodes[next],prior_nodes[before],states[next],prior_states[before],before};
        if(reads_local_history(sink,owner))refresh_resized_sink(sink,owner);
    }
    void restore_frame_outputs(const Frame& frame) const {
        copy_ingress(frame);copy_window(frame);copy_publications(frame);copy_outputs(frame);
        advance_changed_generations(frame);renew_history_publication(frame);
        if(frame.next.extension)frame.next.extension->rebind_outputs(frame.next);
    }
    void copy_frame(const Frame& frame) const {
        if(frame.node.reset){reset_frame(frame);return;}
        copy_identity(frame);copy_schedule(frame);copy_mixer(frame);
        if(!copy_kernels(frame)){clear_node_state(frame.node,frame.next);reset_publications(frame);return;}
        restore_frame_outputs(frame);
    }
public:
    StateRefresh(std::span<const PlanNode> prepared,std::span<State> context,const NumericProcessingGraph& definition,Ratio interval,std::span<const PlanNode> prior,std::span<const State> before,Ratio prior_interval) noexcept
        :nodes(prepared),prior_nodes(prior),states(context),prior_states(before),graph(definition),same_interval(interval==prior_interval){}
    void copy() const {
        for(std::size_t at=0;at<nodes.size();++at){const auto old=index(prior_nodes,nodes[at].node.id);if(old!=absent)copy_frame({nodes[at],prior_nodes[old],states[at],prior_states[old],old});}
        for(std::size_t at=0;at<nodes.size();++at){const auto old=index(prior_nodes,nodes[at].node.id);if(old!=absent)rebind_direct_history_sink({nodes[at],prior_nodes[old],states[at],prior_states[old],old});}
    }
};
}
void PreparedGraph::refresh_state(RuntimeContext& context,const PreparedGraph& previous,const RuntimeContext& old_context) const {
    if(!impl_->numeric_graph || !previous.impl_->numeric_graph || old_context.impl_->plan!=&previous)return;
    StateRefresh{impl_->nodes,context.impl_->states,*impl_->numeric_graph,impl_->numeric_source_graph->execution_interval,previous.impl_->nodes,old_context.impl_->states,previous.impl_->numeric_source_graph->execution_interval}.copy();
    // Retained state can still refer to already issued tickets. Both initial
    // preparation and final cutover refresh use the predecessor's frontier.
    if(context.impl_->tasks && old_context.impl_->tasks)
        context.impl_->tasks->continue_tickets_from(*old_context.impl_->tasks);
}
std::vector<NodeId> PreparedGraph::reset_nodes() const {
    std::vector<NodeId> result;
    for (const auto &n : impl_->nodes)
        if (n.reset)
            result.push_back(n.node.id);
    return result;
}

} // namespace dataflow_runtime
