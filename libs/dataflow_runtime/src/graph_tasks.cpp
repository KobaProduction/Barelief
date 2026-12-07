#include "graph_tasks.h"
#include "streaming_alternate_grid.h"
#include "streaming_selected_tempo.h"
#include "preparation_support.h"
#include "frame_access.h"
#include "port_delivery.h"
#include "ingress_acceptance.h"
#include "history_publication.h"
#include "mixer_execution.h"
#include "signal_time.h"
#include "streaming_rhythm_publication.h"
#include <dataflow_runtime/execution_capability.h>
#include <algorithm>
#include <cassert>
#include <functional>
#include <utility>

namespace dataflow_runtime::detail {
namespace {
bool same_incarnation(const FrameStamp& left,const FrameStamp& right) noexcept {
    return left.producer_epoch==right.producer_epoch && left.generation==right.generation &&
        left.epoch==right.epoch && left.graph_revision==right.graph_revision;
}
constexpr std::size_t compute_workspaces=2;
std::optional<std::int64_t> sample_end(const FrameStamp& stamp) noexcept {
    if(!stamp.available || !stamp.has_sample_interval || stamp.sample_count>std::uint64_t(INT64_MAX) ||
       stamp.sample_begin>INT64_MAX-std::int64_t(stamp.sample_count))return {};
    return stamp.sample_begin+std::int64_t(stamp.sample_count);
}
std::size_t emissions(const PlanNode& node) noexcept {
    if(node.node.kind!=NodeKind::FrameBuffer)return 1;
    const auto* input=std::get_if<NumericContract>(&node.numeric_input);
    if(!input || !node.frame_hop)return 0;
    const auto samples=std::size_t(input->shape.extents[0].maximum);
    return std::max(std::size_t{1},samples/node.frame_hop+std::size_t(samples%node.frame_hop!=0));
}
std::size_t clock_emissions(const PlanNode& node,const NumericProcessingGraph& graph,const NumericRuntimeProfile& profile) noexcept {
    if(node.node.kind==NodeKind::SignalGenerator)return 1;
    if(node.operation!=ProcessingOperation::Mixer || aligned_operation(node,graph))return 0;
    return spectral_vector(std::get<NumericContract>(node.numeric_outputs[0]))?profile.max_windows_per_ingress:1;
}
std::size_t aligned_emissions(const PlanNode& node,std::size_t limit) noexcept {
    std::size_t packet=0;
    for(const auto& input:node.endpoint_plan->inputs) {
        const auto extent=std::get<NumericContract>(input.contract).shape.extents[0].maximum;
        packet=std::max(packet,std::size_t(extent));
    }
    const bool comparison=node.operation==ProcessingOperation::ChannelComparison;
    const auto& contract=std::get<NumericContract>(node.numeric_outputs[0]);
    const auto width=std::max(std::size_t{1},comparison?std::size_t(node.hop_base):std::size_t(contract.shape.extents[0].minimum));
    // Before accepting one lane, any remaining common prefix is shorter
    // than an output window, unless the configured emission cap was reached.
    const auto windows=std::min(limit,packet/width+std::size_t(packet%width!=0));
    return comparison?windows+3:std::max(std::size_t{1},windows);
}
bool shares_bytes(std::span<const std::byte> left,std::span<const std::byte> right) noexcept {
    const std::less<const std::byte*> before;
    return !left.empty() && !right.empty() && before(left.data(),right.data()+right.size()) &&
        before(right.data(),left.data()+left.size());
}
bool shares_stream(std::string_view left,std::string_view right) noexcept {
    return shares_bytes(std::as_bytes(std::span(left)),std::as_bytes(std::span(right)));
}
bool shares_numeric(const NumericView& value,const NumericView& input) noexcept {
    return (value.contract && value.contract==input.contract) || shares_bytes(value.storage,input.storage) ||
        shares_bytes(std::as_bytes(value.planes),std::as_bytes(input.planes)) ||
        shares_bytes(value.ring.silence_mask,input.ring.silence_mask) ||
        shares_bytes(value.coordinates.axes[0],input.coordinates.axes[0]) ||
        shares_bytes(value.coordinates.axes[1],input.coordinates.axes[1]);
}
bool borrows_input(const DataFrameView& frame,const DataFrameView& input) noexcept {
    if(shares_stream(frame.stamp.stream_id,input.stamp.stream_id))return true;
    if(const auto* value=std::get_if<NumericView>(&frame.payload)) {
        const auto* source=std::get_if<NumericView>(&input.payload);
        return source && shares_numeric(*value,*source);
    }
    const auto* value=std::get_if<StructuredView>(&frame.payload);
    const auto* source=std::get_if<StructuredView>(&input.payload);
    return value && source && ((value->contract && value->contract==source->contract) || shares_bytes(value->bytes,source->bytes));
}
void collect_history(void* raw,const NumericHistoryRowView& event) noexcept {
    auto& task=*static_cast<GraphTask*>(raw);
    if(task.history_count==task.histories.size()){task.status=Status::exhausted;return;}
    const auto slot=history_port_slot(task.nodes[task.node],event.endpoint.identity.port);
    const auto status=task.histories[task.history_count].assign(event,slot);
    if(status!=Status::ok){task.status=status;return;}
    task.callbacks_borrow_input|=borrows_input(task.histories[task.history_count++].event.endpoint.frame,task.input);
}
void retain_sink_scalar(GraphTask& task,std::size_t index,NumericView& numeric) noexcept {
    task.sink_planes[index]={0,{0,0}};
    MutableNumericView copy{numeric.contract,task.sink_values[index],std::span(&task.sink_planes[index],1),{1,1},{},{}};
    std::uint64_t bits=0;
    task.status=load_bits(numeric,{},numeric.contract->dtype,bits);
    if(task.status==Status::ok)task.status=store_bits(copy,{},numeric.contract->dtype,bits);
    numeric=copy.view();
}
void record_sink_history(GraphTask& task,std::size_t index,const NumericPortFrameView& event) noexcept {
    auto& state=task.working_state?*task.working_state:task.states[task.node];
    task.sink_histories[index]=capture_history_publication(task.nodes[task.node],state,event.identity.port,task.sinks[index].frame,
        task.input,task.input_history,task.delivery,task.causal_ticket);
}
void collect_sink(void* raw,const NumericPortFrameView& event) noexcept {
    auto& task=*static_cast<GraphTask*>(raw);
    if(task.sink_count==task.sinks.size()){task.status=Status::exhausted;return;}
    const auto index=task.sink_count++;
    auto& captured=task.sinks[index];captured=event;
    auto* numeric=std::get_if<NumericView>(&captured.frame.payload);
    if(numeric && !captured.frame.stamp.available)*numeric=without_numeric_payload(*numeric);
    record_sink_history(task,index,event);
    if(captured.frame.stamp.available && numeric && numeric->contract && numeric->contract->shape.rank==Rank::Scalar)
        retain_sink_scalar(task,index,*numeric);
    task.callbacks_borrow_input|=borrows_input(captured.frame,task.input);
}
void collect_sample(void* raw,const NumericExecutionSample& event) noexcept {
    auto& task=*static_cast<GraphTask*>(raw);
    if(task.sample_count==task.samples.size()){task.status=Status::exhausted;return;}
    task.samples[task.sample_count++]=event;
    task.callbacks_borrow_input|=shares_stream(event.stamp.stream_id,task.input.stamp.stream_id);
}
Status validate_source_packet(const DataFrameView& input,const DataContract& expected,const FrameLimits& limits) noexcept {
    const auto actual=std::visit([](const auto& value)->std::optional<DataContract> {return value.contract?std::optional<DataContract>{*value.contract}:std::nullopt;},input.payload);
    if(!actual || !same_physical_contract(*actual,expected))return Status::incompatible_contract;
    const auto valid=validate_ingress_payload(input,limits);if(valid!=Status::ok)return valid;
    const auto* numeric=std::get_if<NumericView>(&input.payload);
    if(numeric && numeric->contract->shape.rank==Rank::Vector && numeric->contract->shape.axes[0]==Axis::Sample &&
       input.stamp.available && input.stamp.has_sample_interval && input.stamp.sample_count!=numeric->actual[0])return Status::incompatible_contract;
    return Status::ok;
}
bool same_frame_spans(const NumericView& left,const NumericView& right) noexcept {
    return left.storage.data()==right.storage.data() && left.storage.size()==right.storage.size() &&
        left.planes.data()==right.planes.data() && left.planes.size()==right.planes.size() &&
        std::ranges::equal(left.coordinates.axes,right.coordinates.axes,[](auto a,auto b){return a.data()==b.data() && a.size()==b.size();});
}
bool forwards_dense_input(const DataFrameView& output,const DataFrameView& input) noexcept {
    const auto* value=std::get_if<NumericView>(&output.payload);const auto* source=std::get_if<NumericView>(&input.payload);
    return value && source && !value->ring.capacity && output.stamp.available && !value->storage.empty() && same_frame_spans(*value,*source);
}
void disconnected_input(const PlanNode& node,const State& state,DataFrameView& frame) noexcept {
    frame.payload=zero_value(node.numeric_input,state.numeric_zero);
    if(node.clock==absent || node.operation==ProcessingOperation::InputSelector)frame.stamp.available=false;
    if(frame.stamp.available)return;
    if(auto* numeric=std::get_if<NumericView>(&frame.payload)) {
        *numeric=without_numeric_payload(*numeric);
    }else std::get<StructuredView>(frame.payload).bytes={};
}
}

namespace {
Status assign_history_endpoint(GraphTaskHistory& record,const NumericHistoryRowView& value) noexcept {
    const auto stream=value.endpoint.frame.stamp.stream_id;
    if(stream.size()>record.endpoint_stream.size())return Status::exhausted;
    std::ranges::copy(stream,record.endpoint_stream.begin());
    record.event.endpoint.frame.stamp.stream_id={record.endpoint_stream.data(),stream.size()};
    return Status::ok;
}
Status assign_compact_row_metadata(GraphTaskHistory& record,const NumericGatherRowInfo& source) noexcept {
    if(source.time_coordinate.size()>record.time_coordinate.size() || source.selected_mask.size()>record.selected_mask.size())
        return Status::exhausted;
    std::ranges::copy(source.time_coordinate,record.time_coordinate.begin());
    std::ranges::copy(source.selected_mask,record.selected_mask.begin());
    auto& row=record.event.compact.row;
    row.time_coordinate=std::span<const std::byte>(record.time_coordinate).first(source.time_coordinate.size());
    row.selected_mask=std::span<const std::byte>(record.selected_mask).first(source.selected_mask.size());
    return Status::ok;
}
}
Status GraphTaskHistory::assign(const NumericHistoryRowView& value,std::size_t slot) noexcept {
    event=value;
    const auto endpoint=assign_history_endpoint(*this,value);if(endpoint!=Status::ok)return endpoint;
    return assign_compact(value,slot);
}
Status GraphTaskHistory::assign_compact(const NumericHistoryRowView& value,std::size_t slot) noexcept {
    const auto* numeric=std::get_if<NumericView>(&value.compact.frame.payload);
    if(!numeric || !numeric->contract) {
        event.compact={};
        return value.event==NumericHistoryEventKind::Row?Status::incompatible_contract:Status::ok;
    }
    if(numeric->ring.capacity)return Status::incompatible_contract;
    if(slot>=compact.size() || !compact[slot])return Status::exhausted;
    const auto status=compact[slot]->capture(value.compact.frame);if(status!=Status::ok)return status;
    event.compact.frame=compact[slot]->view();
    return assign_compact_row_metadata(*this,value.compact.row);
}

Status GraphTask::capture(std::size_t producer,PortId port,const DataFrameView& frame,Status result) noexcept {
    for(std::size_t at=0;at<outputs.size();++at) {
        if(outputs[at].producer!=producer || outputs[at].port!=port || used_outputs[at])continue;
        // A forwarded dense view stays in an ingress or parent task record.
        // The existing parent lease outlives this task and its descendants.
        const auto captured=outputs[at].frame.capture(frame,forwards_dense_input(frame,input));if(captured!=Status::ok)return captured;
        register_output_alias(outputs[at]);
        auto& state=producer==node && working_state?*working_state:states[producer];
        outputs[at].history=capture_history_publication(nodes[producer],state,port,frame,input,input_history,delivery,causal_ticket);
        outputs[at].status=result;used_outputs[at]=1;output_order[output_count++]=at;
        return Status::ok;
    }
    return Status::exhausted;
}
void GraphTask::register_output_alias(GraphTaskOutput& output) noexcept {
    output.input_alias=borrows_input(output.frame.view(),input);
    output.pending_routes=output.alias_readers=0;output.publication_done=false;
    if(output.input_alias)++aliased_outputs;
}

void GraphTask::bind_causal(const FrameStamp& stamp) noexcept {
    assert(stamp.stream_id.size()<=clock_stream.size());
    causal_frame=stamp;
    if(stamp.stream_id.data()!=clock_stream.data())
        std::copy(stamp.stream_id.begin(),stamp.stream_id.end(),clock_stream.begin());
    causal_frame.stream_id={clock_stream.data(),stamp.stream_id.size()};
}
bool GraphTask::sink_borrows_input(std::size_t index) const noexcept {
    return parent!=absent && borrows_input(sinks[index].frame,input);
}
NumericRuntimeCallbacks GraphTask::collectors() noexcept {return {nullptr,sinks.empty()?nullptr:collect_sink,histories.empty()?nullptr:collect_history,this};}
TaskResult GraphTask::compute(void* raw) noexcept {return execute_graph_task(*static_cast<GraphTask*>(raw));}

bool GraphTasks::staged(std::size_t node) const noexcept {
    const auto& capability=nodes_[node].execution;
    return nodes_[node].operation==ProcessingOperation::NumericExtension && capability.independent_invocations && capability.workspace==ExecutionWorkspace::PerInvocation &&
        (capability.work==ExecutionClass::Pure || capability.work==ExecutionClass::IndependentWindow);
}
Status GraphTasks::prepare_staged_costs(const NumericProcessingGraph& graph) {
    staged_costs_.resize(nodes_.size());
    const auto capabilities=PreparedGraph::numeric_capabilities(profile_);
    for(std::size_t node=0;node<nodes_.size();++node)if(staged(node)) {
        ResolvedProcessingNode resolved;
        if(!resolve_processing_node(graph.nodes[nodes_[node].configured],profile_.admission,resolved))return Status::invalid_argument;
        const auto support=capabilities.query(capabilities.context,resolved,capabilities.profile);
        if(!support.supported)return Status::incompatible_contract;
        staged_costs_[node]=support.resources;
    }
    return Status::ok;
}

void GraphTasks::remember_source(std::size_t node,PortId port,const FrameStamp& stamp) noexcept {
    const auto& prior=accepted_[node][port];
    const bool changed=!accepted_valid_[node][port] || !same_incarnation(prior,stamp);
    if(accepted_valid_[node][port] && accepted_[node][port].producer_epoch!=stamp.producer_epoch) {
        remember_retired_epoch(node,port,accepted_[node][port].producer_epoch);
    }
    accepted_[node][port]=stamp;accepted_[node][port].stream_id={};accepted_valid_[node][port]=1;
    sample_ends_[node][port]=sample_end(stamp);
    if(changed)wake_lineage(node);
}
void GraphTasks::remember_missing_samples(std::size_t node,PortId port,const FrameStamp& event) noexcept {
    const auto& contract=std::get<NumericContract>(nodes_[node].numeric_outputs[port]);
    auto stamp=event;
    stamp.available=!contract.clock.domain.empty() && contract.clock.sample_rate &&
        std::ranges::none_of(contract.coordinates,[](const auto& axis){return axis.mode==CoordinateMode::ExplicitFloat64LE;});
    sample_ends_[node][port]=sample_end(stamp);
}
void GraphTasks::remember_retired_epoch(std::size_t node,PortId port,std::uint64_t epoch) noexcept {
    auto& count=retired_counts_[node][port];auto& next=retired_next_[node][port];auto& retired=retired_epochs_[node][port];
    if(std::find(retired.begin(),retired.begin()+count,epoch)!=retired.begin()+count)return;
    retired[next]=epoch;next=(next+1)%retired.size();count=std::min(count+1,retired.size());
}

bool GraphTasks::lineage_current(const GraphTask& invocation) const noexcept {
    const auto& root=ingress_roots_[invocation.root];
    if(profile_.streaming_sample_pcm_energy && nodes_[invocation.node].node.id==profile_.streaming_sample_pcm_energy->analyzer_node &&
        !work_->streaming_pcm_energy->capture_current(root.captured))return false;
    const auto node=root.node;
    const bool known=root.clock_lineage?clock_valid_[node]!=0:accepted_valid_[node][root.ingress_port]!=0;
    if(root.lineage_known!=known)return false;
    if(!known)return true;
    const auto& current=root.clock_lineage?clocks_[node]:accepted_[node][root.ingress_port];
    return same_incarnation(current,root.lineage);
}
bool GraphTasks::delivery_current(const GraphTask& task) const noexcept {
    return task.delivery.graph_revision==current_.graph_revision && task.delivery.epoch==current_.epoch;
}

void GraphTasks::synchronize_admission() noexcept {
    for(std::size_t node=0;node<nodes_.size();++node)synchronize_node(node);
}
void GraphTasks::continue_tickets_from(const GraphTasks& previous) noexcept {
    event_=std::max(event_,previous.event_);
    window_=std::max(window_,previous.window_);
    invocation_=std::max(invocation_,previous.invocation_);
}
void GraphTasks::synchronize_node(std::size_t node) noexcept {
        const auto& state=(*work_->states)[node];
        const auto count=std::min(accepted_[node].size(),state.source_stamps.size());
        for(std::size_t port=0;port<count;++port) {
            accepted_[node][port]=state.source_stamps[port];accepted_[node][port].stream_id={};
            accepted_valid_[node][port]=state.source_markers[port]?1:0;
            synchronize_source_port(node,PortId(port));
        }
        if(nodes_[node].operation==ProcessingOperation::Clock) {retired_epochs_[node][0]=state.retired;retired_counts_[node][0]=state.retired_count;retired_next_[node][0]=state.retired_next;}
        clocks_[node]=state.numeric_stamp;clocks_[node].stream_id={};clock_valid_[node]=state.numeric_marker?1:0;
}
void GraphTasks::synchronize_source_port(std::size_t node,PortId port) noexcept {
    const auto& state=(*work_->states)[node];if(port>=state.source_histories.size())return;
    const auto& source=state.source_histories[port];
    history_[node][port]=source.provider;
    sample_ends_[node][port]=source.local_stamp?sample_end(*source.local_stamp):std::nullopt;
    retired_epochs_[node][port]=source.retired;retired_counts_[node][port]=source.retired_count;retired_next_[node][port]=source.retired_next;
}

GraphTasks::GraphTasks(std::shared_ptr<const PreparedGraph> plan,std::shared_ptr<std::vector<State>> states,
    std::span<const PlanNode> nodes,const NumericProcessingGraph& graph,const NumericRuntimeProfile& profile,
    std::span<const RoutingAlias> aliases,std::size_t budget)
    :work_(std::make_shared<Work>()),nodes_(nodes),profile_(profile),graph_(graph),aliases_(aliases),budget_(budget),records_(profile.result_slots_per_node) {
    prepare_clock_tables(nodes.size());
    work_->plan=std::move(plan);work_->states=std::move(states);
    if(profile_.streaming_rhythm_timing)streaming_context_generation_=profile_.streaming_rhythm_timing->prepared_context_generation;
    prepare_admission_tables();
    preparation_status_=prepare_scheduler();
}
void GraphTasks::prepare_clock_tables(std::size_t nodes) {
    retired_epochs_.resize(nodes);retired_counts_.resize(nodes);retired_next_.resize(nodes);clocks_.resize(nodes);
    clock_gaps_.resize(nodes,0);clock_valid_.resize(nodes,0);gaps_.resize(nodes);
}
void GraphTasks::prepare_admission_tables() {
    weights_.resize(nodes_.size(),1);accepted_.resize(nodes_.size());sample_ends_.resize(nodes_.size());
    history_.resize(nodes_.size());accepted_valid_.resize(nodes_.size());
}
Status GraphTasks::prepare_scheduler() {
    if(!valid_scheduler_storage())return Status::incompatible_contract;
    const auto rhythm=prepare_streaming_owner_bindings();
    if(rhythm!=Status::ok)return rhythm;
    const auto admitted=prepare_scheduler_admission();
    if(admitted!=Status::ok)return admitted;
    const auto status=prepare_storage(graph_,aliases_,budget_);
    record_storage_capacity();
    return status;
}
Status GraphTasks::prepare_scheduler_admission() {
    if(profile_.ready_task_executor && profile_.ready_task_slots<std::min(profile_.ready_task_workers,nodes_.size()))return Status::exhausted;
    adapter_=profile_.ready_task_executor?profile_.ready_task_executor:&inline_adapter_;
    prepare_writer_strands();
    prepare_ingress_registry();
    return allocate_scheduler();
}
Status GraphTasks::prepare_streaming_owner_bindings() {
    const auto& binding=profile_.streaming_pcm_energy;
    if(binding && binding->policy!=dsp_kernels::rhythm::BeatPhaseUpdate::OneShot &&
       !compatible_continuous_pcm_energy_binding(graph_,*binding,profile_.streaming_rhythm_timing.get()))
        return Status::incompatible_contract;
    const auto energy=prepare_streaming_pcm_energy_binding();
    if(energy!=Status::ok)return energy;
    const auto grid=prepare_streaming_alternate_grid_binding();
    return grid==Status::ok?prepare_streaming_selected_tempo_binding():grid;
}
Status GraphTasks::prepare_streaming_pcm_energy_binding() {
    if(const auto& live=profile_.streaming_sample_pcm_energy;live)
        return profile_.captured_loopback_phase && !profile_.streaming_rhythm_timing?
            allocate_streaming_pcm_energy(*live):Status::incompatible_contract;
    if(!profile_.streaming_pcm_energy)return Status::ok;
    const auto& binding=*profile_.streaming_pcm_energy;
    const auto rms=index(nodes_,binding.rms_node),analyzer=index(nodes_,binding.analyzer_node),raw=index(nodes_,binding.raw_node);
    if(!binding.requested_raw_end || rms>=nodes_.size() || analyzer>=nodes_.size() || raw>=nodes_.size() ||
        binding.raw_port>=nodes_[raw].numeric_outputs.size() ||
        binding.rms_port>=nodes_[rms].numeric_outputs.size() || !corrected_streaming((*work_->states)[analyzer]) ||
        !profile_.streaming_rhythm_timing || !StreamingPcmEnergy::valid_clock(*profile_.streaming_rhythm_timing))
        return Status::incompatible_contract;
    const auto* output=std::get_if<signal_contracts::NumericContract>(&nodes_[rms].numeric_outputs[binding.rms_port]);
    const auto* source=std::get_if<signal_contracts::NumericContract>(&nodes_[raw].numeric_outputs[binding.raw_port]);
    if(!output || !source || !StreamingPcmEnergy::valid_contract(*output) ||
        !StreamingPcmEnergy::matches_clock(source->clock,output->clock))return Status::incompatible_contract;
    return allocate_streaming_pcm_energy(binding);
}
Status GraphTasks::allocate_streaming_pcm_energy(const StreamingPcmEnergyBinding& binding) {
    const auto storage=profile_.streaming_sample_pcm_energy?StreamingPcmEnergy::Storage::SampleRelative:StreamingPcmEnergy::Storage::Timed;
    if(StreamingPcmEnergy::storage_bytes(storage)>budget_)return Status::exhausted;
    work_->streaming_pcm_energy=std::make_unique<StreamingPcmEnergy>(binding,storage);
    return Status::ok;
}
Status GraphTasks::prepare_streaming_alternate_grid_binding() {
    if(!profile_.streaming_alternate_grid)return Status::ok;
    if(!compatible_alternate_grid_route(graph_,profile_))return Status::incompatible_contract;
    if(sizeof(StreamingAlternateGrid)>budget_)return Status::exhausted;
    work_->streaming_alternate_grid=std::make_unique<StreamingAlternateGrid>(*profile_.streaming_alternate_grid,
        profile_.streaming_pcm_energy->analyzer_node);
    return Status::ok;
}
Status GraphTasks::prepare_streaming_selected_tempo_binding() {
    if(!profile_.streaming_selected_tempo)return Status::ok;
    if(!compatible_selected_tempo_route(graph_,profile_))return Status::incompatible_contract;
    if(sizeof(StreamingSelectedTempo)>budget_)return Status::exhausted;
    work_->streaming_selected_tempo=std::make_unique<StreamingSelectedTempo>(*profile_.streaming_selected_tempo,
        profile_.streaming_pcm_energy->analyzer_node);
    return Status::ok;
}
bool GraphTasks::valid_scheduler_storage() const noexcept {
    constexpr auto maximum=ReadyTaskQueue::maximum_slots;
    const auto source_slots=profile_.source_terminal_slots.value_or(records_);
    if(records_<compute_workspaces || records_>maximum || !source_slots ||
        source_slots>maximum || profile_.projection_slots>maximum)return false;
    return nodes_.size()<=(SIZE_MAX-maximum)/records_ && nodes_.size()<=SIZE_MAX/source_slots;
}
Status GraphTasks::allocate_scheduler() {
    const auto records=nodes_.size()*records_,capacity=std::max(std::size_t{1},records)+profile_.projection_slots;
    const auto memberships=scheduler_memberships();
    if(memberships<capacity)return Status::overflow;
    auto reserved=TaskScheduler::reservation_bytes(capacity,strand_count(),0,profile_.ready_task_slots,memberships);
    std::size_t terminal_bytes=0;
    if(!numeric_mul(ingress_slots_,sizeof(NumericTerminalEvent)+sizeof(GraphIngress),terminal_bytes) || !numeric_add(reserved,terminal_bytes) ||
       !numeric_add(reserved,owned_bytes()) || reserved>budget_)return Status::exhausted;
    terminals_.resize(ingress_slots_);
    ingress_roots_.resize(ingress_slots_);
    scheduler_=std::make_unique<TaskScheduler>(capacity,strand_count(),0,
        *adapter_,profile_.ready_task_executor?profile_.ready_task_workers:1,profile_.ready_task_slots,memberships);
    return scheduler_->valid()?Status::ok:Status::incompatible_contract;
}
std::size_t GraphTasks::scheduler_memberships() const noexcept {
    std::size_t count=std::max(std::size_t{1},nodes_.size()*records_)+profile_.projection_slots;
    for(std::size_t node=0;node<nodes_.size();++node) {
        if(staged(node))continue;
        std::size_t extra=0;
        if(!numeric_mul(records_,strand_capacities(node,0,graph_)[3],extra) || !numeric_add(count,extra))return 0;
    }
    return count;
}
void GraphTasks::record_storage_capacity() noexcept {
    prepared_bytes_=owned_bytes();stats_.task_capacity=work_->tasks.size();
    stats_.result_record_capacity=work_->tasks.size();
    stats_.workspace_capacity=nodes_.size()+profile_.projection_slots;
    for(std::size_t node=0;node<nodes_.size();++node)if(staged(node))++stats_.workspace_capacity;
    stats_.ingress_capacity=ingress_slots_;
}
std::unique_ptr<GraphTasks> GraphTasks::clone_quiescent(std::shared_ptr<std::vector<State>> states) const {
    if(pending() || detached_history_read())return {};
    auto copy=std::make_unique<GraphTasks>(work_->plan,std::move(states),nodes_,graph_,profile_,aliases_,budget_);
    if(copy->preparation_status()!=Status::ok)return {};
    copy->continue_tickets_from(*this);
    copy->streaming_context_generation_.reset();
    copy->synchronize_admission();
    return copy;
}
void GraphTasks::prepare_writer_strands() {
    writer_strands_.resize(nodes_.size());
    for(std::size_t at=0;at<nodes_.size();++at) {
        auto& endpoints=writer_strands_[at];endpoints.resize(history_port_count(nodes_[at]));
        for(auto& strand:endpoints)strand=nodes_.size()*3+writer_count_++;
    }
    read_.pins.reserve(writer_count_);
    read_reachability_.resize(writer_count_,0);
}
std::size_t GraphTasks::writer_strand(std::size_t node,PortId port) const noexcept {
    if(node>=nodes_.size())return absent;
    const auto slot=history_port_slot(nodes_[node],port);
    return slot<writer_strands_[node].size()?writer_strands_[node][slot]:absent;
}
Status GraphTasks::prepare_storage(const NumericProcessingGraph& graph,std::span<const RoutingAlias> aliases,std::size_t budget) {
    auto status=prepare_geometry(graph,budget);if(status!=Status::ok)return status;
    status=preflight(graph,budget);if(status!=Status::ok)return status;
    status=prepare_work(graph,aliases);if(status!=Status::ok)return status;
    prepare_boundaries();return prepare_dispatch_events();
}
Status GraphTasks::prepare_geometry(const NumericProcessingGraph& graph,std::size_t budget) {
    auto status=prepare_reachability(budget);if(status!=Status::ok)return status;
    status=prepare_staged_costs(graph);if(status!=Status::ok)return status;
    status=prepare_routes(budget);if(status!=Status::ok)return status;
    return prepare_order();
}
GraphTasks::DispatchEvents::DispatchEvents(std::size_t records,std::size_t routes,std::size_t nodes,
    std::size_t keys,std::size_t sources,std::size_t projections)
    :tasks(records,keys),edges(routes,keys),edge_space(routes,keys),roots(records,nodes),
     projection_actions(projections,ProjectionWait+projections),projection_ports(projections,projections),
     projection_endpoints(projections),
     edge_parent(routes),ancestor_rows(nodes+1),ancestors(sources),clock_publishers(nodes,absent) {
    for(std::size_t slot=0;slot<projections;++slot)projection_actions.push(FreeProjection,slot);
}
std::size_t GraphTasks::DispatchEvents::owned_bytes() const noexcept {
    return sizeof(*this)+tasks.owned_bytes()+edges.owned_bytes()+edge_space.owned_bytes()+roots.owned_bytes()+
        projection_actions.owned_bytes()+projection_ports.owned_bytes()+projection_endpoints.capacity()*sizeof(Endpoint)+
        (edge_parent.capacity()+ancestor_rows.capacity()+ancestors.capacity()+clock_publishers.capacity())*sizeof(std::size_t);
}
std::size_t GraphTasks::DispatchEvents::edge_id(const GraphTask& task,const GraphTaskOutput& output,std::size_t route) const noexcept {
    return task.edge_begin+std::size_t(output.route_progress.data()-task.route_deliveries.data())+route;
}
std::size_t GraphTasks::task_key(std::size_t slot) const noexcept {return DispatchQueues+slot;}
std::size_t GraphTasks::space_key(std::size_t node) const noexcept {return task_key(nodes_.size()*records_)+node;}
std::size_t GraphTasks::workspace_key(std::size_t node) const noexcept {return space_key(nodes_.size())+node;}
std::size_t GraphTasks::strand_key(std::size_t strand) const noexcept {return workspace_key(nodes_.size())+strand;}
std::size_t GraphTasks::strand_count() const noexcept {
    return std::max(std::size_t{1},nodes_.size()*3+writer_count_+profile_.projection_slots);
}
std::size_t GraphTasks::ancestor_count() const noexcept {
    return nodes_.size()+std::ranges::count(reachable_,static_cast<unsigned char>(1));
}
bool GraphTasks::add_dispatch_bytes(std::size_t& bytes,std::size_t edges,std::size_t ancestors) const noexcept {
    std::size_t part=0;
    const auto add=[&](std::size_t count,std::size_t item) {
        return numeric_mul(count,item,part) && numeric_add(bytes,part);
    };
    return add(1,sizeof(DispatchEvents)+sizeof(std::size_t)) &&
        add(ProjectionWait,SchedulerIndex::key_bytes) &&
        add(profile_.projection_slots,2*(SchedulerIndex::key_bytes+SchedulerIndex::slot_bytes)+sizeof(DispatchEvents::Endpoint)) &&
        add(nodes_.size()*records_,2*SchedulerIndex::slot_bytes) &&
        add(strand_key(strand_count()),3*SchedulerIndex::key_bytes) &&
        add(edges,2*SchedulerIndex::slot_bytes+sizeof(std::size_t)) &&
        add(nodes_.size(),SchedulerIndex::key_bytes+2*sizeof(std::size_t)) &&
        add(ancestors,sizeof(std::size_t));
}
Status GraphTasks::prepare_dispatch_events() {
    std::size_t edges=0;
    for(const auto& task:work_->tasks)if(!numeric_add(edges,task.route_deliveries.size()))return Status::overflow;
    const auto ancestors=ancestor_count();
    auto bytes=owned_bytes();
    if(!add_dispatch_bytes(bytes,edges,ancestors) || bytes>budget_)return Status::exhausted;
    events_=std::make_unique<DispatchEvents>(work_->tasks.size(),edges,nodes_.size(),strand_key(strand_count()),ancestors,profile_.projection_slots);
    build_dispatch_indices();
    scheduler_->observe_strand_release([](void* owner,std::size_t strand) noexcept {
        auto& graph=*static_cast<GraphTasks*>(owner);
        graph.wake(graph.strand_key(strand));graph.wake(SchedulerCredit);
    },this);
    return Status::ok;
}
void GraphTasks::build_edge_index() noexcept {
    std::size_t edge=0;
    for(auto& task:work_->tasks) {
        task.edge_begin=edge;
        std::fill_n(events_->edge_parent.begin()+edge,task.route_deliveries.size(),task.slot);
        edge+=task.route_deliveries.size();
    }
}
void GraphTasks::build_dispatch_indices() noexcept {
    build_edge_index();
    std::size_t offset=0;
    for(std::size_t node=0;node<nodes_.size();++node) {
        events_->ancestor_rows[node]=offset;
        for(std::size_t source=0;source<nodes_.size();++source)
            if(source==node || reaches(source,node))events_->ancestors[offset++]=source;
        events_->clock_publishers[node]=index(nodes_,graph_.nodes[nodes_[node].configured].clock_node);
    }
    events_->ancestor_rows.back()=offset;
}
Status GraphTasks::prepare_reachability(std::size_t budget) {
    std::size_t cells=0;
    if(!numeric_mul(nodes_.size(),nodes_.size(),cells))return Status::overflow;
    const auto baseline=owned_bytes();
    if(baseline>budget || cells>budget-baseline)return Status::exhausted;
    reachable_.assign(cells,0);return Status::ok;
}

bool GraphTasks::estimate_task(std::size_t at,const NumericProcessingGraph& graph,std::size_t& bytes) const noexcept {
    bytes=sizeof(GraphTask)+profile_.admission.frame.max_string_bytes;
    if(corrected_streaming((*work_->states)[at]) && !numeric_add(bytes,sizeof(StreamingPublicationReceipt)))return false;
    if(!numeric_add(bytes,source_retention_bytes(at)))return false;
    std::size_t output_count=0;
    if(!estimate_outputs(at,bytes,output_count) || !estimate_clock_outputs(at,graph,bytes,output_count))return false;
    if(output_count>(SIZE_MAX-2)/2)return false;
    return estimate_callbacks(at,output_count,graph,bytes);
}
bool GraphTasks::estimate_working_state(std::size_t at,std::size_t& bytes) const noexcept {
    const auto& cost=staged_costs_[at];
    std::size_t metadata_bytes=0;
    return numeric_add(bytes,cost.plan_bytes) && numeric_add(bytes,cost.payload_bytes) &&
        numeric_add(bytes,cost.scratch_bytes) && numeric_add(bytes,sizeof(State)+256) &&
        history_metadata_bytes(nodes_[at],profile_.admission.frame,metadata_bytes) && numeric_add(bytes,metadata_bytes);
}
bool GraphTasks::estimate_workspaces(std::size_t node,std::size_t& bytes) const noexcept {
    if(!numeric_add(bytes,sizeof(decltype(Work::workspaces)::value_type)))return false;
    if(!staged(node))return true;
    std::size_t state_bytes=0,workspaces=0;
    return estimate_working_state(node,state_bytes) && numeric_mul(state_bytes,compute_workspaces,workspaces) &&
        numeric_add(bytes,workspaces);
}
bool GraphTasks::estimate_callbacks(std::size_t at,std::size_t output_count,const NumericProcessingGraph& graph,std::size_t& bytes) const noexcept {
    const auto callbacks=callback_capacity(at,output_count,graph);
    std::size_t history=0,samples=0,sinks=0;
    std::size_t history_element=sizeof(GraphTaskHistory);
    if(!numeric_add(history_element,history_callback_bytes(at)) ||
       !numeric_add(history_element,profile_.admission.frame.max_string_bytes))return false;
    return numeric_mul(callbacks[0],history_element,history) && numeric_mul(callbacks[1],sizeof(NumericExecutionSample),samples) &&
        numeric_mul(callbacks[2],sizeof(NumericPortFrameView)+sizeof(HistoryPublication)+sizeof(std::array<std::byte,8>)+sizeof(PlaneLayout),sinks) &&
        numeric_add(bytes,history) && numeric_add(bytes,samples) && numeric_add(bytes,sinks) &&
        std::ranges::all_of(strand_capacities(at,output_count,graph),
            [&](std::size_t count) {return count<=SIZE_MAX/sizeof(std::size_t) && numeric_add(bytes,count*sizeof(std::size_t));}) &&
        numeric_add(bytes,profile_.additional_fourier_backends.size()*sizeof(std::shared_ptr<const dsp_kernels::FourierBackendFactory>));
}
bool GraphTasks::estimate_outputs(std::size_t at,std::size_t& bytes,std::size_t& output_count) const noexcept {
    const auto& node=nodes_[at];const auto& state=(*work_->states)[at];
    const auto count=output_emissions(at);
    for(std::size_t port=0;port<node.numeric_outputs.size();++port) {
        std::size_t frame=0,added=0;
        if(!TaskFrame::estimate(node.numeric_outputs[port],state.numeric_outputs[port],profile_.admission.frame,frame,node.operation==ProcessingOperation::History && !port) ||
           !numeric_add(frame,sizeof(GraphTaskOutput)+sizeof(std::size_t)+1))return false;
        if(node.operation==ProcessingOperation::Source && (!numeric_add(bytes,frame) || !numeric_add(bytes,sizeof(TaskFrame))))return false;
        if(!numeric_add(frame,routes_[at][port].size()) || !numeric_mul(frame,count,added) ||
           !numeric_add(bytes,added) || !numeric_add(output_count,count))return false;
    }
    return true;
}
bool GraphTasks::estimate_clock_outputs(std::size_t at,const NumericProcessingGraph& graph,std::size_t& bytes,std::size_t& output_count) const noexcept {
    const auto& node=nodes_[at];
    for(std::size_t target=0;target<nodes_.size();++target) {
        const auto& other=nodes_[target];const auto& configured=graph.nodes[other.configured];
        if(configured.clock_node!=node.node.id || target==at)continue;
        std::size_t frame=0,added=0;
        const auto count=clock_emissions(other,graph,profile_);if(!count)continue;
        if(!TaskFrame::estimate(other.numeric_outputs[0],(*work_->states)[target].numeric_outputs[0],profile_.admission.frame,frame) ||
           !numeric_add(frame,sizeof(GraphTaskOutput)+sizeof(std::size_t)+1) || !numeric_add(frame,routes_[target][0].size()) || !numeric_mul(frame,count,added) ||
           !numeric_add(bytes,added) || !numeric_add(output_count,count))return false;
    }
    return true;
}

Status GraphTasks::preflight(const NumericProcessingGraph& graph,std::size_t budget) const noexcept {
    std::size_t total=owned_bytes();
    std::size_t edges=0;if(!estimate_route_edges(records_,edges) || !add_dispatch_bytes(total,edges,ancestor_count()))return Status::overflow;
    std::size_t projections=0;if(!numeric_mul(profile_.projection_slots,sizeof(GraphProjection),projections) || !numeric_add(total,projections))return Status::overflow;
    for(std::size_t at=0;at<nodes_.size();++at) {
        if(!estimate_node_storage(at,graph,total))return Status::overflow;
        if(total>budget)return Status::exhausted;
    }
    return total<=budget?Status::ok:Status::exhausted;
}
bool GraphTasks::estimate_route_edges(std::size_t slots,std::size_t& total) const noexcept {
    std::size_t per_slot=0;
    for(std::size_t node=0;node<nodes_.size();++node)if(!estimate_node_route_edges(node,per_slot))return false;
    return numeric_mul(per_slot,slots,total);
}
bool GraphTasks::estimate_node_route_edges(std::size_t node,std::size_t& per_slot) const noexcept {
    std::size_t part=0;
    const auto add=[&](std::size_t count,std::size_t edges) {
        return numeric_mul(count,edges,part) && numeric_add(per_slot,part);
    };
    const auto ports=nodes_[node].numeric_outputs.size();
    for(std::size_t port=0;port<ports;++port)
        if(!add(output_emissions(node),routes_[node][port].size()))return false;
    for(std::size_t target=0;target<nodes_.size();++target) {
        const auto count=clock_alias_emissions(node,target);
        if(count && !add(count,routes_[target][0].size()))return false;
    }
    return true;
}
bool GraphTasks::estimate_node_storage(std::size_t at,const NumericProcessingGraph& graph,std::size_t& total) const noexcept {
    std::size_t task=0,added=0;
    const auto ports=nodes_[at].numeric_outputs.size();
    if((*work_->states)[at].history_sources.empty() &&
       (!history_metadata_bytes(nodes_[at],profile_.admission.frame,added) || !numeric_add(total,added)))return false;
    if(!numeric_mul(std::max(std::size_t{1},ports),sizeof(std::array<std::uint64_t,16>)+2*sizeof(std::size_t),added) || !numeric_add(total,added))return false;
    if(!numeric_mul(ports,sizeof(FrameStamp)+sizeof(std::optional<std::int64_t>)+sizeof(IngressHistoryProgress)+2,added) || !numeric_add(total,added))return false;
    return estimate_workspaces(at,total) && estimate_task(at,graph,task) &&
        numeric_mul(task,records_,added) && numeric_add(total,added);
}

void GraphTasks::RouteBuilder::push_back(GraphTaskRoute route) {
    if(routes)routes->push_back(route);
    else if(count!=SIZE_MAX)++count;
}
std::size_t GraphTasks::ordinary_route_count(std::size_t node,std::size_t port) const {
    RouteBuilder counter;prepare_port_routes(node,port,counter);return counter.count;
}
std::size_t GraphTasks::clock_alias_emissions(std::size_t source,std::size_t target) const noexcept {
    if(source==target || graph_.nodes[nodes_[target].configured].clock_node!=nodes_[source].node.id)return 0;
    return clock_emissions(nodes_[target],graph_,profile_);
}
bool GraphTasks::estimate_route_rows(std::size_t node,std::size_t& total) const {
    std::size_t count=0,bytes=0;
    const auto add=[&](std::size_t edges) {
        return numeric_add(count,1) && numeric_mul(edges,sizeof(GraphTaskRoute),bytes) && numeric_add(total,bytes);
    };
    for(std::size_t port=0;port<nodes_[node].numeric_outputs.size();++port)
        if(!add(ordinary_route_count(node,port)))return false;
    for(std::size_t target=0;target<nodes_.size();++target)
        if(clock_alias_emissions(node,target) && !add(ordinary_route_count(target,0)))return false;
    return numeric_mul(count,sizeof(std::vector<GraphTaskRoute>),bytes) && numeric_add(total,bytes);
}
void GraphTasks::prepare_route_rows(std::size_t node) {
    auto& rows=routes_[node];
    const auto ports=nodes_[node].numeric_outputs.size();
    auto count=ports;
    for(std::size_t target=0;target<nodes_.size();++target)count+=clock_alias_emissions(node,target)!=0;
    rows.reserve(count);rows.resize(ports);
    for(std::size_t port=0;port<ports;++port) {
        auto& row=rows[port];row.reserve(ordinary_route_count(node,port));
        RouteBuilder builder{&row};prepare_port_routes(node,port,builder);
    }
}
bool GraphTasks::estimate_routes(std::size_t& bytes) const {
    std::size_t rows=0;
    if(!numeric_mul(nodes_.size(),sizeof(decltype(routes_)::value_type),rows) || !numeric_add(bytes,rows))return false;
    for(std::size_t node=0;node<nodes_.size();++node)if(!estimate_route_rows(node,bytes))return false;
    return true;
}
Status GraphTasks::prepare_routes(std::size_t budget) {
    auto bytes=owned_bytes();
    if(!estimate_routes(bytes))return Status::overflow;
    if(bytes>budget)return Status::exhausted;
    routes_.resize(nodes_.size());
    for(std::size_t node=0;node<nodes_.size();++node)prepare_route_rows(node);
    append_clock_routes();
    return Status::ok;
}
void GraphTasks::append_clock_routes() {
    for(std::size_t node=0;node<nodes_.size();++node)
        for(std::size_t target=0;target<nodes_.size();++target)
            if(clock_alias_emissions(node,target))routes_[node].push_back(routes_[target][0]);
}
void GraphTasks::prepare_port_routes(std::size_t at,std::size_t port,RouteBuilder& routes) const {
    const auto& node=nodes_[at];prepare_scalar_routes(at,port,routes);
    for(const auto& route:node.mixer_destinations)if(route.output==port)routes.push_back({route.node,route.input,GraphTaskMode::Mixer});
    prepare_processor_routes(node,port,routes);
    if(node.operation==ProcessingOperation::Source)prepare_disconnected_routes(at,routes);
}
void GraphTasks::prepare_processor_routes(const PlanNode& node,std::size_t port,RouteBuilder& routes) const {
    for(const auto child:node.children)if(!nodes_[child].scalar_view() && nodes_[child].parent_port==port)routes.push_back({child,0,GraphTaskMode::Node});
    for(const auto& route:node.selector_destinations)if(route.output==port)routes.push_back({route.node,route.input,GraphTaskMode::Node});
}
void GraphTasks::prepare_scalar_routes(std::size_t at,std::size_t port,RouteBuilder& routes) const {
    for(std::size_t sink=0;sink<nodes_.size();++sink)if(nodes_[sink].operation==ProcessingOperation::Sink && nodes_[sink].endpoint_plan)
        for(std::size_t lane=0;lane<nodes_[sink].endpoint_plan->inputs.size();++lane) {
            const auto& input=nodes_[sink].endpoint_plan->inputs[lane];
            if((input.parent==at && input.parent_port==port) || (input.parent==absent && input.clock==at && !port))
                routes.push_back({sink,lane,GraphTaskMode::ScalarSink});
        }
}
void GraphTasks::prepare_disconnected_routes(std::size_t at,RouteBuilder& routes) const {
    for(std::size_t child=0;child<nodes_.size();++child) {
        const auto& orphan=nodes_[child];
        if(orphan.operation==ProcessingOperation::Clock || orphan.operation==ProcessingOperation::Mixer ||
           orphan.operation==ProcessingOperation::ChannelComparison || orphan.scalar_view() ||
           orphan.operation==ProcessingOperation::Source || orphan.parent!=absent || orphan.numeric_clock_parent!=absent)continue;
        if(orphan.clock==at || orphan.clock==absent)routes.push_back({child,0,GraphTaskMode::Disconnected});
    }
}

bool GraphTasks::reaches(std::size_t from,std::size_t to) const noexcept {
    return reachable_[from*nodes_.size()+to]!=0;
}
namespace {
PortIdentity resolve_output_alias(PortIdentity output,std::span<const RoutingAlias> aliases) noexcept {
    for(const auto& alias:aliases)
        if(alias.direction==PortDirection::Output && alias.node==output.node && alias.port==output.port)
            return {alias.source,alias.source_port};
    return output;
}
}
bool GraphTasks::output_depends_on(PortIdentity output,NodeId source) const noexcept {
    const auto from=index(nodes_,source);
    if(from==absent)return false;
    output=resolve_output_alias(output,aliases_);
    const auto to=index(nodes_,output.node);
    if(to==absent || output.port>=nodes_[to].numeric_outputs.size())return false;
    if(to==from || reaches(from,to))return true;
    const auto& energy=profile_.streaming_sample_pcm_energy?profile_.streaming_sample_pcm_energy:profile_.streaming_pcm_energy;
    if(!energy)return false;
    const auto rms=index(nodes_,energy->rms_node),analyzer=index(nodes_,energy->analyzer_node);
    return rms!=absent && analyzer!=absent && (from==rms || reaches(from,rms)) &&
        (to==analyzer || reaches(analyzer,to));
}

Status GraphTasks::prepare_order() {
    std::vector<unsigned char> color(nodes_.size(),0);
    for(std::size_t at=0;at<nodes_.size();++at) {
        const auto status=order_node(at,color);if(status!=Status::ok)return status;
    }
    return Status::ok;
}
Status GraphTasks::order_node(std::size_t at,std::span<unsigned char> color) {
        if(color[at]==2)return Status::ok;
        if(color[at]==1)return Status::incompatible_contract;
    color[at]=1;
    const auto status=order_routes(at,color);if(status!=Status::ok)return status;
    const auto weight=invocation_weight(at);if(!weight)return Status::overflow;
    weights_[at]=*weight;
    color[at]=2;
    return Status::ok;
}
Status GraphTasks::order_routes(std::size_t at,std::span<unsigned char> color) {
    for(auto& output:routes_[at]) {
        std::uint64_t block=0;
        for(auto& route:output) {
            const auto ordered=order_edge(at,route,color,block);if(ordered!=Status::ok)return ordered;
        }
        }
    return Status::ok;
}
Status GraphTasks::order_edge(std::size_t at,GraphTaskRoute& route,std::span<unsigned char> color,std::uint64_t& block) {
    const auto ordered=order_node(route.node,color);if(ordered!=Status::ok)return ordered;
    if(UINT64_MAX-block<weights_[route.node])return Status::overflow;
    route.rank_offset=block;block+=weights_[route.node];reachable_[at*nodes_.size()+route.node]=1;
    for(std::size_t to=0;to<nodes_.size();++to)if(reaches(route.node,to))reachable_[at*nodes_.size()+to]=1;
    return Status::ok;
}
std::uint64_t GraphTasks::port_weight(std::span<const GraphTaskRoute> routes) const noexcept {
    return routes.empty()?0:routes.back().rank_offset+weights_[routes.back().node];
}
namespace {
bool add_rank_weight(std::uint64_t& total,std::uint64_t weight,std::size_t emissions) noexcept {
    if(weight && emissions>(UINT64_MAX-total)/weight)return false;
    total+=weight*emissions;return true;
}
}
std::optional<std::uint64_t> GraphTasks::invocation_weight(std::size_t at) const noexcept {
    // Each prepared emission contributes only its own port's descendant span.
    std::uint64_t total=1;
    const auto ports=nodes_[at].numeric_outputs.size();
    for(std::size_t port=0;port<ports;++port)
        if(!add_rank_weight(total,port_weight(routes_[at][port]),output_emissions(at)))return {};
    return add_clock_weights(at,total)?std::optional{total}:std::nullopt;
}
bool GraphTasks::add_clock_weights(std::size_t at,std::uint64_t& total) const noexcept {
    auto row=nodes_[at].numeric_outputs.size();
    for(std::size_t target=0;target<nodes_.size();++target) {
        const auto count=clock_alias_emissions(at,target);
        if(count && !add_rank_weight(total,port_weight(routes_[at][row++]),count))return false;
    }
    return true;
}
std::size_t GraphTasks::output_emissions(std::size_t at) const noexcept {
    const auto& node=nodes_[at];
    return aligned_operation(node,graph_)?aligned_emissions(node,profile_.max_windows_per_ingress):emissions(node);
}

Status GraphTasks::prepare_task(GraphTask& task,std::size_t at,const NumericProcessingGraph& graph,
                                 std::span<const RoutingAlias> aliases) {
    task.node=at;task.nodes=nodes_;task.states=*work_->states;task.graph=&graph;task.aliases=aliases;
    reserve_task_storage(task,graph);
    task.clock_stream.resize(profile_.admission.frame.max_string_bytes);
    task.profile=profile_;
    task.profile.execution_sample=profile_.execution_sample?collect_sample:nullptr;task.profile.execution_sample_user=&task;
    prepare_task_frames(task);prepare_clock_outputs(task,graph);prepare_task_callbacks(task);
    const auto native=prepare_streaming_task(task);if(native!=Status::ok)return native;
    return prepare_route_deliveries(task);
}
Status GraphTasks::prepare_route_deliveries(GraphTask& task) {
    const auto& routes=routes_[task.node];
    std::size_t count=0;
    for(const auto& output:task.outputs)if(!numeric_add(count,routes[output.route_port].size()))return Status::overflow;
    task.route_deliveries.resize(count);
    auto storage=std::span(task.route_deliveries);
    for(auto& output:task.outputs) {
        const auto edges=routes[output.route_port].size();
        output.route_progress=storage.first(edges);
        storage=storage.subspan(edges);
    }
    return Status::ok;
}
void GraphTasks::prepare_workspaces(std::size_t node) {
    if(!staged(node))return;
    for(auto& workspace:work_->workspaces[node]) {
        workspace.state=std::make_unique<State>((*work_->states)[node]);
        if(workspace.state->extension)workspace.state->extension->rebind_outputs(*workspace.state);
    }
}
std::size_t GraphTasks::free_workspaces(std::size_t node) const noexcept {
    return std::ranges::count_if(work_->workspaces[node],[](const auto& workspace){return !workspace.reserved;});
}
bool GraphTasks::reserve_workspace(GraphTask& task) noexcept {
    if(!staged(task.node))return true;
    auto& workspaces=work_->workspaces[task.node];
    const auto free=std::ranges::find_if(workspaces,[](const auto& workspace){return !workspace.reserved;});
    if(free==workspaces.end())return false;
    free->reserved=true;task.working_state=free->state.get();
    task.workspace=std::size_t(free-workspaces.begin());return true;
}
void GraphTasks::release_workspace(GraphTask& task) noexcept {
    if(!task.working_state)return;
    work_->workspaces[task.node][task.workspace].reserved=false;
    task.working_state=nullptr;task.workspace=absent;
    wake_workspace(task.node);
}
void GraphTasks::wake_workspace(std::size_t node) noexcept {
    wake(workspace_key(node));
    for(std::size_t slot=node*records_;slot<(node+1)*records_;++slot)
        if(work_->tasks[slot].phase==GraphTask::Phase::Pending)schedule(work_->tasks[slot]);
}
void GraphTasks::reserve_task_storage(GraphTask& task,const NumericProcessingGraph& graph) {
    std::size_t bytes=0,count=0;
    if(!estimate_outputs(task.node,bytes,count) || !estimate_clock_outputs(task.node,graph,bytes,count))return;
    const auto capacity=strand_capacities(task.node,count,graph);
    task.outputs.reserve(count);task.clock_targets.reserve(capacity[0]);task.boundary_strands.reserve(capacity[1]);
    task.history_strands.reserve(capacity[2]);task.mutation_strands.reserve(capacity[3]);
    if(nodes_[task.node].operation==ProcessingOperation::Source)task.ingress.reserve(nodes_[task.node].numeric_outputs.size());
}
bool GraphTasks::boundary_task(std::size_t at) const noexcept {
    const auto operation=nodes_[at].operation;
    return operation==ProcessingOperation::Source || operation==ProcessingOperation::Clock;
}
std::size_t GraphTasks::clock_target_count(std::size_t at,const NumericProcessingGraph& graph) const noexcept {
    const auto id=nodes_[at].node.id;
    return std::ranges::count_if(nodes_,[&](const PlanNode& target) {
        const auto clock=graph.nodes[target.configured].clock_node;
        return (target.node.id==id && target.node.kind==NodeKind::SignalGenerator && clock<0) ||
            (clock==id && clock_emissions(target,graph,profile_)!=0);
    });
}
std::array<std::size_t,4> GraphTasks::strand_capacities(std::size_t at,std::size_t outputs,const NumericProcessingGraph& graph) const noexcept {
    const auto clock_targets=clock_target_count(at,graph);
    const auto boundaries=boundary_task(at) || clock_targets?nodes_.size():0;
    const auto sinks=callback_capacity(at,outputs,graph)[2];
    // A publication can pin its data, mask and two coordinate writers.
    const bool oversized=sinks>SIZE_MAX/4 || outputs>SIZE_MAX/4-sinks;
    const auto pins=oversized?writer_count_:std::min(writer_count_,4*(outputs+sinks));
    const auto mutations=boundaries?nodes_.size()+writer_count_:writer_strands_[at].size();
    return {clock_targets,boundaries,pins,mutations};
}
void GraphTasks::prepare_task_frames(GraphTask& task) {
    const auto& node=nodes_[task.node];const auto& state=(*work_->states)[task.node];
    const auto count=output_emissions(task.node);
    for(std::size_t port=0;port<node.numeric_outputs.size();++port)
        for(std::size_t ordinal=0;ordinal<count;++ordinal)
            {task.outputs.emplace_back(PortId(port),node.numeric_outputs[port],state.numeric_outputs[port],profile_.admission.frame,node.operation==ProcessingOperation::History && !port);
             task.outputs.back().producer=task.node;task.outputs.back().route_port=port;}
    if(node.operation==ProcessingOperation::Source)prepare_ingress_frames(task,node,state);
}
void GraphTasks::prepare_ingress_frames(GraphTask& task,const PlanNode& node,const State& state) {
    for(std::size_t port=0;port<node.numeric_outputs.size();++port)
        task.ingress.emplace_back(node.numeric_outputs[port],state.numeric_outputs[port],profile_.admission.frame);
}
void GraphTasks::prepare_task_callbacks(GraphTask& task) {
    const auto capacity=callback_capacity(task.node,task.outputs.size(),*task.graph);
    task.output_order.resize(task.outputs.size());task.used_outputs.resize(task.outputs.size());
    task.histories.resize(capacity[0]);task.samples.resize(capacity[1]);task.sinks.resize(capacity[2]);task.sink_histories.resize(capacity[2]);
    task.sink_values.resize(task.sinks.size());task.sink_planes.resize(task.sinks.size());
    prepare_history_callbacks(task);
}
namespace {
std::optional<NumericContract> compact_history_contract(const PlanNode& node,std::size_t slot) noexcept {
    if(node.operation==ProcessingOperation::History && !node.gather)
        return slot?std::nullopt:std::optional<NumericContract>(std::get<NumericContract>(node.numeric_input));
    if(node.operation!=ProcessingOperation::Source && node.gather)return node.gather->gather.output_contract();
    const auto* input=std::get_if<NumericContract>(node.operation==ProcessingOperation::Source?&node.numeric_outputs[slot]:&node.numeric_input);
    if(!input || (input->shape.rank!=Rank::Matrix && input->semantic!=Semantic::History))return {};
    if(input->shape.rank==Rank::Matrix)return numeric_projection(*input,{},true);
    auto contract=*input;contract.semantic=input->history_element;contract.history_element=Semantic::Numeric;
    contract.shape={Rank::Scalar,{Axis::None,Axis::None},{ExtentBounds{},ExtentBounds{}}};contract.coordinates={};return contract;
}
}
void GraphTasks::prepare_history_callbacks(GraphTask& task) {
    const auto count=history_port_count(nodes_[task.node]);
    for(auto& history:task.histories) {
        history.compact.resize(count);
        history.endpoint_stream.resize(profile_.admission.frame.max_string_bytes);
    }
    for(std::size_t slot=0;slot<count;++slot)prepare_history_callback_port(task,slot);
}
void GraphTasks::prepare_history_callback_port(GraphTask& task,std::size_t slot) {
    const auto contract=compact_history_contract(nodes_[task.node],slot);if(!contract)return;
    NumericBuffer buffer;if(numeric_buffer(*contract,buffer)!=Status::ok)return;
    for(auto& history:task.histories)history.compact[slot]=std::make_unique<TaskFrame>(*contract,buffer,profile_.admission.frame);
}
namespace {
bool add_history_callback_geometry(const NumericContract& contract,std::size_t& bytes) noexcept {
    std::size_t values=0,stride=0,plane=0;std::array<std::size_t,2> shape;
    if(!numeric_geometry(contract,values,stride,plane,shape))return false;
    std::size_t coordinates=0;
    for(const auto extent:contract.shape.extents) {
        std::size_t axis=0;if(!numeric_mul(extent.maximum,8,axis) || !numeric_add(coordinates,axis))return false;
    }
    return numeric_add(bytes,values) && numeric_add(bytes,coordinates) &&
        numeric_add(bytes,contract.channel_order.size()*sizeof(PlaneLayout));
}
}
std::size_t GraphTasks::history_callback_bytes(std::size_t node) const noexcept {
    std::size_t bytes=history_port_count(nodes_[node])*sizeof(std::unique_ptr<TaskFrame>);
    for(std::size_t slot=0;slot<history_port_count(nodes_[node]);++slot) {
        const auto contract=compact_history_contract(nodes_[node],slot);if(!contract)continue;
        if(!add_history_callback_geometry(*contract,bytes) ||
           !numeric_add(bytes,profile_.admission.frame.max_string_bytes) || !numeric_add(bytes,sizeof(TaskFrame)+512))return SIZE_MAX;
    }
    return bytes;
}
std::size_t GraphTasks::source_retention_bytes(std::size_t node) const noexcept {
    if(nodes_[node].operation!=ProcessingOperation::Source)return 0;
    std::size_t maximum=0;
    for(const auto& output:nodes_[node].numeric_outputs) {
        const auto* contract=std::get_if<NumericContract>(&output);
        if(!contract || (contract->shape.rank!=Rank::Matrix && contract->semantic!=Semantic::History))continue;
        OwnedHistoryIngressBudget budget{};
        if(!owned_history_ingress_budget(*contract,profile_,budget) || !numeric_add(budget.payload_bytes,budget.metadata_bytes))return SIZE_MAX;
        maximum=std::max(maximum,budget.payload_bytes);
    }
    return maximum;
}
std::array<std::size_t,3> GraphTasks::callback_capacity(std::size_t at,std::size_t outputs,const NumericProcessingGraph& graph) const noexcept {
    const auto& node=nodes_[at];
    const auto inputs=node.endpoint_plan?node.endpoint_plan->inputs.size():std::size_t{1};
    return {retains_history_callbacks(at,graph)?outputs+2:0,profile_.execution_sample?outputs*2+2:0,
        node.operation==ProcessingOperation::Sink?std::max(emissions(node),inputs)+1:0};
}
bool GraphTasks::retains_history_callbacks(std::size_t at,const NumericProcessingGraph& graph) const noexcept {
    if(nodes_[at].operation==ProcessingOperation::Source)
        for(std::size_t slot=0;slot<nodes_[at].numeric_outputs.size();++slot)if(compact_history_contract(nodes_[at],slot))return true;
    if(nodes_[at].operation==ProcessingOperation::History || nodes_[at].gather || !(*work_->states)[at].row_planes.empty())return true;
    for(std::size_t target=0;target<nodes_.size();++target)
        if(graph.nodes[nodes_[target].configured].clock_node==nodes_[at].node.id && nodes_[target].gather)return true;
    return false;
}

void GraphTasks::prepare_clock_outputs(GraphTask& task,const NumericProcessingGraph& graph) {
    const auto at=task.node;
    auto route_port=nodes_[at].numeric_outputs.size();
    for(std::size_t target=0;target<nodes_.size();++target)prepare_clock_target(task,graph,target,route_port);
}
void GraphTasks::prepare_clock_target(GraphTask& task,const NumericProcessingGraph& graph,std::size_t target,std::size_t& route_port) {
    const auto id=nodes_[task.node].node.id;
    const auto& node=nodes_[target];const auto& configured=graph.nodes[node.configured];
    const bool own=node.node.kind==NodeKind::SignalGenerator && node.node.id==id && configured.clock_node<0;
    const auto count=clock_emissions(node,graph,profile_);
    if(!own && !(configured.clock_node==id && count))return;
    task.clock_targets.push_back(target);
    if(target==task.node)return;
    append_clock_outputs(task,target,count,route_port++);
}
void GraphTasks::append_clock_outputs(GraphTask& task,std::size_t target,std::size_t count,std::size_t route_port) {
    const auto& node=nodes_[target];
    for(std::size_t ordinal=0;ordinal<count;++ordinal) {
        task.outputs.emplace_back(0,node.numeric_outputs[0],(*work_->states)[target].numeric_outputs[0],profile_.admission.frame);
        task.outputs.back().producer=target;task.outputs.back().route_port=route_port;
    }
}

void GraphTasks::prepare_node_work(std::size_t at) {
    prepare_history_metadata(nodes_[at],(*work_->states)[at],profile_.admission.frame);
    const auto ports=nodes_[at].numeric_outputs.size(),epochs=std::max(std::size_t{1},ports);
    retired_epochs_[at].resize(epochs);retired_counts_[at].resize(epochs,0);retired_next_[at].resize(epochs,0);
    accepted_[at].resize(ports);history_[at].resize(ports);accepted_valid_[at].resize(ports,0);
    sample_ends_[at].resize(ports);gaps_[at].resize(ports,0);
}
Status GraphTasks::prepare_work(const NumericProcessingGraph& graph,std::span<const RoutingAlias> aliases) {
    work_->projections.resize(profile_.projection_slots);
    work_->workspaces.resize(nodes_.size());
    for(std::size_t at=0;at<nodes_.size();++at){prepare_node_work(at);prepare_workspaces(at);}
    work_->tasks.resize(nodes_.size()*records_);
    for(std::size_t slot=0;slot<work_->tasks.size();++slot) {
        auto& task=work_->tasks[slot];task.slot=slot;
        const auto status=prepare_task(task,slot/records_,graph,aliases);if(status!=Status::ok)return status;
    }
    return Status::ok;
}

std::size_t GraphTasks::free_task_slot(std::size_t node) const noexcept {
    for(std::size_t slot=node*records_;slot<(node+1)*records_;++slot)
        if(work_->tasks[slot].phase==GraphTask::Phase::Free)return slot;
    return absent;
}
GraphTask* GraphTasks::free_task(std::size_t node) noexcept {
    const auto slot=free_task_slot(node);
    return slot==absent?nullptr:&work_->tasks[slot];
}

void GraphTasks::initialize(GraphTask& task,std::size_t source,std::size_t lane,const DataFrameView& frame,
    Status status,DeliveryStamp delivery,std::uint64_t event,std::uint64_t rank) noexcept {
    task.input=frame;task.source=source;task.lane=lane;task.input_status=status;task.delivery=delivery;
    task.event=event;task.rank=rank;task.status=Status::ok;task.reset_record();++active_;
    ++stats_.active_result_records;schedule(task);
    stats_.peak_tasks=std::max(stats_.peak_tasks,active_);
    stats_.peak_result_records=std::max(stats_.peak_result_records,stats_.active_result_records);
}
void GraphTask::reset_record() noexcept {
    output_count=history_count=sample_count=sink_count=0;
    resetting=false;failure_recovered=false;terminal=TaskTerminal::NoResult;boundary=false;
    recovered_status=Status::ok;
    reset_record_loans();reset_record_publication();
}
void GraphTask::reset_record_loans() noexcept {
    readers=0;parent=absent;root=absent;ticket.reset();pinned=false;
    pending_inputs=deferred_input_readers=aliased_outputs=0;parent_output=absent;
    callbacks_borrow_input=parent_reads_ring=false;
    input_history={};
    history_strands.clear();
}
void GraphTask::reset_record_publication() noexcept {
    publication_output=publication_sink=publication_history=publication_sample=0;published=false;
    std::fill(used_outputs.begin(),used_outputs.end(),0);phase=Phase::Pending;
    if(streaming_receipt)*streaming_receipt={};
    streaming_finalized=streaming_publications_committed=streaming_observed=false;streaming_control=StreamingControlDisposition::None;
}

Status GraphTasks::accept(std::size_t source,PortId port,const DataFrameView& input,DeliveryStamp delivery,
    const OwnedDataFrame* owned,std::optional<std::uint64_t> ordinal,std::shared_ptr<const void> retention,
    std::optional<std::uint64_t> filled,IngressDelivery ingress_delivery) noexcept {
    if(ingress_delivery==IngressDelivery::RealtimeDropNew && (owned || !realtime_pcm(source,port,input)))
        return admission(Status::invalid_argument);
    const bool captured=ingress_delivery==IngressDelivery::CapturedLoopback && !owned &&
        StreamingPcmEnergy::capture_end(input.stamp).has_value();
    return admission(accept_packet(source,port,input,delivery,owned,ordinal,std::move(retention),filled,captured),&input,source,port,ingress_delivery);
}
Status GraphTasks::accept_packet(std::size_t source,PortId port,const DataFrameView& input,DeliveryStamp delivery,
    const OwnedDataFrame* owned,std::optional<std::uint64_t> ordinal,std::shared_ptr<const void> retention,
    std::optional<std::uint64_t> filled,bool captured) noexcept {
    if(source>=nodes_.size() || port>=nodes_[source].numeric_outputs.size())return Status::invalid_argument;
    auto packet=input;
    packet.stamp.discontinuity|=capture_provenance_changed(source,port,captured);
    const bool boundary=packet_boundary(source,port,packet.stamp);
    {const auto status=admit_ingress(source,port,boundary);if(status!=Status::ok)return status;}
    auto* task=free_task(source);if(!task)return Status::would_block;
    const auto stored=capture_packet(*task,port,packet,owned,ordinal,std::move(retention),filled);
    if(stored!=Status::ok)return stored;
    commit_packet(*task,source,port,packet.stamp,delivery,captured);return Status::ok;
}
void GraphTasks::commit_packet(GraphTask& task,std::size_t source,PortId port,const FrameStamp& stamp,DeliveryStamp delivery,bool captured) noexcept {
    initialize_packet(task,source,port,task.ingress[port].view(),delivery);
    history_[source][port]=task.history_progress;
    remember_source(source,port,stamp);
    observe_owner_source(task,captured);
    if(source_acceptance_observer_) {
        auto admitted=task.input.stamp;admitted.stream_id={};
        source_acceptance_observer_(source_acceptance_user_,{{nodes_[source].node.id,port},task.event,task.delivery,admitted});
    }
    dispatch();
}
void GraphTasks::observe_owner_source(const GraphTask& task,bool captured) noexcept {
    if(!work_->streaming_pcm_energy || !work_->streaming_pcm_energy->matches_source(nodes_[task.source].node.id,task.ingress_port))return;
    if(profile_.streaming_sample_pcm_energy){
        ingress_roots_[task.root].captured=work_->streaming_pcm_energy->accept_capture(task.input.stamp,task.event,captured);
        return;
    }
    const auto inform=[&](auto* tracker){
        if(!tracker)return;
        if(task.mode==GraphTaskMode::Missing)tracker->missing(task.event);
        else tracker->source(task.input.stamp,task.event);
    };
    inform(work_->streaming_alternate_grid.get());
    inform(work_->streaming_selected_tempo.get());
}
std::size_t GraphTasks::free_ingress(std::size_t node) const noexcept {
    const auto begin=ingress_bases_[node];if(begin==absent)return absent;
    const auto end=begin+ingress_capacity_for(node);
    for(std::size_t slot=begin;slot<end;++slot)
        if(!ingress_roots_[slot].refs)return slot;
    return absent;
}
bool GraphTasks::clock_ingress(std::size_t at) const noexcept {
    const auto& node=nodes_[at];const auto& configured=graph_.nodes[node.configured];
    return node.operation==ProcessingOperation::Clock || numeric_constant_kind(configured.kind) ||
        (node.node.kind==NodeKind::SignalGenerator && configured.clock_node<0);
}
void GraphTasks::prepare_ingress_registry() {
    ingress_bases_.resize(nodes_.size(),absent);
    for(std::size_t node=0;node<nodes_.size();++node) {
        const auto operation=nodes_[node].operation;
        if(operation!=ProcessingOperation::Source && operation!=ProcessingOperation::Mixer && !clock_ingress(node))continue;
        ingress_bases_[node]=ingress_slots_;ingress_slots_+=ingress_capacity_for(node);
    }
}
std::size_t GraphTasks::ingress_capacity_for(std::size_t node) const noexcept {
    return nodes_[node].operation==ProcessingOperation::Source
        ? profile_.source_terminal_slots.value_or(records_) : records_;
}
void GraphTasks::register_ingress(GraphTask& task,const FrameStamp& lineage,bool known,bool clock) noexcept {
    task.root=free_ingress(task.node);
    assert(task.root!=absent);
    auto& root=ingress_roots_[task.root];root={};
    root.lineage=lineage;root.lineage.stream_id={};root.delivery=task.delivery;root.event=task.event;root.refs=1;
    root.node=task.node;root.ingress_port=task.ingress_port;root.lineage_known=known;root.clock_lineage=clock;
    events_->roots.push(task.node,task.slot);
}
Status GraphTasks::admit_ingress(std::size_t node,PortId port,bool boundary) noexcept {
    if(streaming_retired_)return Status::would_block;
    if(profile_.streaming_rhythm_timing && !streaming_context_generation_)return Status::would_block;
    if(servicing_)return Status::would_block;
    if(read_.held)release_reads();
    if(ingress_state(node,port,boundary)!=SourceRetryState::Ready)return Status::would_block;
    if(event_==UINT64_MAX || window_==UINT64_MAX)return Status::exhausted;
    resume_barrier_=false;return Status::ok;
}
SourceRetryState GraphTasks::ingress_state(std::size_t node,PortId port,bool boundary) const noexcept {
    if(boundary && streaming_boundary_pending(node,port))return SourceRetryState::ResumeBarrier;
    if(admission_fenced(node,port,boundary))return SourceRetryState::HistoryFence;
    if(resume_barrier_ && pending())return SourceRetryState::ResumeBarrier;
    if(free_ingress(node)==absent)return SourceRetryState::TerminalCredit;
    return SourceRetryState::Ready;
}
bool GraphTasks::port_reaches_streaming(std::size_t source,PortId port,std::size_t target) const noexcept {
    if(source==target)return true;
    if(source>=routes_.size() || port>=routes_[source].size())return false;
    return std::ranges::any_of(routes_[source][port],[&](const auto& route){return route.node==target || reaches(route.node,target);});
}
bool GraphTasks::streaming_boundary_pending(std::size_t source,PortId port) const noexcept {
    if(const auto& live=profile_.streaming_sample_pcm_energy;live)return capture_boundary_pending(source,port,*live);
    return timed_boundary_pending(source,port);
}
bool GraphTasks::capture_provenance_changed(std::size_t source,PortId port,bool captured) const noexcept {
    const auto* energy=work_->streaming_pcm_energy.get();
    return profile_.streaming_sample_pcm_energy && energy && energy->matches_source(nodes_[source].node.id,port) &&
        energy->has_active_capture()!=captured;
}
bool GraphTasks::timed_boundary_pending(std::size_t source,PortId port) const noexcept {
    if(!profile_.streaming_rhythm_timing)return false;
    for(std::size_t target=0;target<nodes_.size();++target){
        if(!corrected_streaming((*work_->states)[target]) || !port_reaches_streaming(source,port,target))continue;
        for(const auto& root:ingress_roots_)if(root.refs && port_reaches_streaming(root.node,root.ingress_port,target))return true;
    }
    return false;
}
bool GraphTasks::capture_boundary_pending(std::size_t source,PortId port,const StreamingPcmEnergyBinding& live) const noexcept {
    if(!work_->streaming_pcm_energy || !work_->streaming_pcm_energy->matches_source(nodes_[source].node.id,port))return false;
    const auto target=index(nodes_,live.analyzer_node);
    return target<nodes_.size() && std::ranges::any_of(ingress_roots_,[&](const auto& root){
        return root.refs && port_reaches_streaming(root.node,root.ingress_port,target);
    });
}
bool GraphTasks::packet_boundary(std::size_t source,PortId port,const FrameStamp& stamp) const noexcept {
    return source_boundary(source,port,stamp) || source_packet_gap(source,port,stamp) || gaps_[source][port];
}
SourceRetryState GraphTasks::source_retry_state(std::size_t source,PortId port,const FrameStamp& stamp) const noexcept {
    if(streaming_retired_)return SourceRetryState::Inactive;
    if(profile_.streaming_rhythm_timing && !streaming_context_generation_)return SourceRetryState::Inactive;
    if(servicing_)return SourceRetryState::Servicing;
    if(packet_boundary(source,port,stamp) && streaming_boundary_pending(source,port))return SourceRetryState::ResumeBarrier;
    // Submitting can release a held read and return its ingress credit.
    if(read_.held && !read_.detached)return SourceRetryState::Ready;
    const auto admission=ingress_state(source,port,packet_boundary(source,port,stamp));
    if(admission!=SourceRetryState::Ready)return admission;
    return free_task_slot(source)==absent?SourceRetryState::TaskCredit:SourceRetryState::Ready;
}
namespace {
constexpr std::size_t source_witness_scan_limit=64;
void append_source_link(SourceResultWitness& witness,const SourceResultLink& link) noexcept {
    if(witness.links_used==witness.links.size()){witness.links_truncated=true;return;}
    witness.links[witness.links_used++]=link;
}
SourceResultLinkKind source_route_kind(unsigned char progress) noexcept {
    switch(progress) {
    case RouteWaiting:return SourceResultLinkKind::RouteCausalWait;
    case RouteWaitingResult:return SourceResultLinkKind::RouteResultWait;
    default:return SourceResultLinkKind::RoutePending;
    }
}
}
SourceResultWitness GraphTasks::source_result_witness(std::size_t source) const noexcept {
    SourceResultWitness witness;
    if(servicing_)return witness;
    for(std::size_t slot=source*records_;slot<(source+1)*records_;++slot) {
        const auto& task=work_->tasks[slot];
        if(task.phase==GraphTask::Phase::Free)continue;
        const auto ordinal=witness.occupied++;
        if(ordinal>=witness.records.size())continue;
        witness.records[ordinal]=describe_source_record(task);
        describe_source_links(task,witness);
    }
    return witness;
}
TaskWorkState GraphTasks::observed_work(const GraphTask& task) const noexcept {
    return task.phase==GraphTask::Phase::Computing && task.ticket?scheduler_->work_state(*task.ticket):TaskWorkState::None;
}
NodeId GraphTasks::source_wait_node(std::size_t key) const noexcept {
    if(key>=task_key(0) && key<space_key(0))return nodes_[(key-task_key(0))/records_].node.id;
    if(key>=space_key(0) && key<workspace_key(0))return nodes_[key-space_key(0)].node.id;
    if(key>=workspace_key(0) && key<strand_key(0))return nodes_[key-workspace_key(0)].node.id;
    return -1;
}
SourceResultRecord GraphTasks::describe_source_record(const GraphTask& task) const noexcept {
    const auto& stamp=task.input.stamp;
    const auto wait=events_->tasks.key(task.slot);
    return {task.slot,task.readers,task.pending_inputs,wait,task.event,task.ticket?task.execution_ticket:0,
        stamp.epoch,stamp.graph_revision,stamp.producer_epoch,stamp.generation,stamp.sequence,stamp.sample_count,
        stamp.sample_begin,stamp.timestamp_ticks,source_wait_node(wait),task.ingress_port,task.phase,observed_work(task),
        task.published,stamp.has_sample_interval,stamp.discontinuity};
}
void GraphTasks::describe_source_links(const GraphTask& task,SourceResultWitness& witness) const noexcept {
    if(task.readers) {
        const auto before=witness.links_used;
        describe_projection_readers(task,witness);
        describe_source_children(task,witness);
        if(witness.links_used-before!=task.readers)witness.links_truncated=true;
    }
    if(task.phase==GraphTask::Phase::Routing)describe_source_routes(task,witness);
}
void GraphTasks::describe_source_routes(const GraphTask& task,SourceResultWitness& witness) const noexcept {
    std::size_t scanned=0;
    for(std::size_t ordinal=0;ordinal<task.output_count;++ordinal) {
        if(ordinal==source_witness_scan_limit){witness.links_truncated=true;return;}
        const auto& output=task.outputs[task.output_order[ordinal]];
        if(!describe_source_output_routes(task,output,scanned,witness)){witness.links_truncated=true;return;}
    }
}
bool GraphTasks::describe_source_output_routes(const GraphTask& task,const GraphTaskOutput& output,std::size_t& scanned,
    SourceResultWitness& witness) const noexcept {
    if(!output.pending_routes)return true;
    for(std::size_t at=0;at<output.route_progress.size();++at) {
        if(scanned++==source_witness_scan_limit)return false;
        if(output.route_progress[at]!=RouteDelivered)describe_source_route(task,output,at,witness);
    }
    return true;
}
void GraphTasks::describe_source_route(const GraphTask& task,const GraphTaskOutput& output,std::size_t at,
    SourceResultWitness& witness) const noexcept {
    const auto& route=routes_[task.node][output.route_port][at];
    const auto edge=events_->edge_id(task,output,at);
    const auto wait=events_->edges.key(edge);
    append_source_link(witness,{task.slot,edge,route.lane,wait,events_->edge_space.key(edge),0,
        nodes_[route.node].node.id,source_wait_node(wait),output.port,source_route_kind(output.route_progress[at])});
}
struct GraphTasks::SourceWitnessChildren {
    std::array<std::size_t,source_witness_scan_limit> targets;
    std::size_t scanned=0,used=0,budget=source_witness_scan_limit;
};
void GraphTasks::describe_source_children(const GraphTask& task,SourceResultWitness& witness) const noexcept {
    // Use prepared direct targets. Delivered outputs can already have been
    // discarded on a timeline change while their children still own leases.
    SourceWitnessChildren scan;
    const auto& ports=routes_[task.node];
    for(std::size_t port=0;port<ports.size();++port) {
        if(port==source_witness_scan_limit || !describe_source_child_routes(task,ports[port],scan,witness)) {
            witness.links_truncated=true;return;
        }
    }
}
bool GraphTasks::describe_source_child_routes(const GraphTask& task,std::span<const GraphTaskRoute> routes,
    SourceWitnessChildren& scan,SourceResultWitness& witness) const noexcept {
    for(const auto& route:routes) {
        if(scan.scanned++==source_witness_scan_limit)return false;
        const auto end=scan.targets.begin()+scan.used;
        if(std::find(scan.targets.begin(),end,route.node)!=end)continue;
        scan.targets[scan.used++]=route.node;
        if(!describe_source_readers(task,route.node,scan.budget,witness))return false;
    }
    return true;
}
bool GraphTasks::describe_source_readers(const GraphTask& task,std::size_t node,std::size_t& budget,
    SourceResultWitness& witness) const noexcept {
    for(std::size_t slot=node*records_;slot<(node+1)*records_;++slot) {
        if(!budget)return false;
        --budget;
        const auto& child=work_->tasks[slot];
        if(child.phase==GraphTask::Phase::Free || child.parent!=task.slot)continue;
        const auto wait=events_->tasks.key(child.slot);
        const auto port=child.parent_output==absent?std::optional<PortId>{}:task.outputs[child.parent_output].port;
        append_source_link(witness,{task.slot,slot,child.lane,wait,absent,child.ticket?child.execution_ticket:0,
            nodes_[node].node.id,source_wait_node(wait),port,SourceResultLinkKind::TaskReader,child.phase,
            observed_work(child),child.parent_reads_ring});
    }
    return true;
}
void GraphTasks::describe_projection_readers(const GraphTask& task,SourceResultWitness& witness) const noexcept {
    for(const auto& projection:work_->projections) {
        if(!projection.active || projection.parent!=task.slot)continue;
        const auto state=projection.ticket?scheduler_->work_state(*projection.ticket):TaskWorkState::None;
        append_source_link(witness,{task.slot,projection.slot,0,absent,absent,projection.order,projection.node,-1,
            projection.port,SourceResultLinkKind::ProjectionReader,GraphTask::Phase::Free,state,projection.reads_publication});
    }
}
void GraphTasks::initialize_packet(GraphTask& task,std::size_t source,PortId port,const DataFrameView& input,DeliveryStamp delivery) noexcept {
    initialize(task,source,0,task.ingress[port].view(),Status::ok,delivery,++event_,0);
    task.boundary=source_boundary(source,port,input.stamp);task.ingress_port=port;task.mode=GraphTaskMode::Node;
    task.causal_ticket=++window_;task.bind_causal(task.input.stamp);
    register_ingress(task,input.stamp,true,false);
    if(task.history_progress.known) {
        task.input_history.known=true;task.input_history.origin={nodes_[source].node.id,port};task.input_history.storage=task.input_history.origin;
        task.input_history.row_ordinal=task.history_progress.ordinal;task.input_history.filled=task.history_progress.filled;
    }
}
Status GraphTasks::packet_stamp(std::size_t source,PortId port,const FrameStamp& input,FrameStamp& supplied) const noexcept {
    supplied.discontinuity=supplied.discontinuity || gaps_[source][port] || source_packet_gap(source,port,input);
    const auto& prior=accepted_[source][port];
    const auto& retired=retired_epochs_[source][port];
    if(std::find(retired.begin(),retired.begin()+retired_counts_[source][port],input.producer_epoch)!=retired.begin()+retired_counts_[source][port])return Status::invalid_argument;
    if(accepted_valid_[source][port] && prior.producer_epoch==input.producer_epoch &&
       (input.generation<prior.generation || (prior.generation==input.generation &&
        (input.available || input.sequence) && input.sequence<=prior.sequence)))return Status::invalid_argument;
    return Status::ok;
}
bool GraphTasks::source_packet_gap(std::size_t source,PortId port,const FrameStamp& input) const noexcept {
    const auto* contract=std::get_if<NumericContract>(&nodes_[source].numeric_outputs[port]);
    if(!contract || contract->shape.rank!=Rank::Vector || contract->shape.axes[0]!=Axis::Sample || !accepted_valid_[source][port])return false;
    const auto& prior=accepted_[source][port];
    const auto end=sample_ends_[source][port];
    return prior.available && input.available && prior.has_sample_interval && input.has_sample_interval &&
        prior.producer_epoch==input.producer_epoch && prior.generation==input.generation &&
        (!end || input.sample_begin!=*end);
}
bool GraphTasks::source_boundary(std::size_t source,PortId port,const FrameStamp& input) const noexcept {
    const auto& prior=accepted_[source][port];
    return input.discontinuity || !accepted_valid_[source][port] || prior.producer_epoch!=input.producer_epoch ||
        prior.generation!=input.generation || prior.epoch!=input.epoch || prior.graph_revision!=input.graph_revision;
}
Status GraphTasks::capture_packet(GraphTask& task,PortId port,const DataFrameView& input,const OwnedDataFrame* owned,
    std::optional<std::uint64_t> ordinal,std::shared_ptr<const void> retention,std::optional<std::uint64_t> filled) noexcept {
    if(port>=task.ingress.size())return Status::incompatible_contract;
    auto supplied=input;
    const auto valid=validate_packet_view(task.node,port,input,supplied.stamp);
    if(valid!=Status::ok)return valid;
    task.history_ordinal=ordinal;task.history_filled=filled;
    return capture_valid_packet(task,port,supplied,owned,std::move(retention));
}
Status GraphTasks::capture_valid_packet(GraphTask& task,PortId port,const DataFrameView& supplied,
    const OwnedDataFrame* owned,std::shared_ptr<const void> retention) noexcept {
    const auto status=validate_history_packet(task,port,supplied,retention?owned:nullptr);if(status!=Status::ok)return status;
    const auto captured=task.ingress[port].capture(supplied);if(captured!=Status::ok)return captured;
    if(task.history_progress.known){task.owned=*owned;task.retention=std::move(retention);}
    return Status::ok;
}
Status GraphTasks::validate_packet_view(std::size_t node,PortId port,const DataFrameView& input,FrameStamp& stamp) const noexcept {
    const auto stamped=packet_stamp(node,port,input.stamp,stamp);if(stamped!=Status::ok)return stamped;
    return validate_source_packet(input,nodes_[node].numeric_outputs[port],profile_.admission.frame);
}
Status GraphTasks::validate_history_packet(GraphTask& task,PortId port,const DataFrameView& input,const OwnedDataFrame* retained) const noexcept {
    task.history_progress={};const auto* view=std::get_if<NumericView>(&input.payload);
    if(!view)return Status::ok;
    const bool history=view->ring.capacity || (task.history_ordinal &&
        (view->contract->shape.rank==Rank::Matrix || view->contract->semantic==Semantic::History));
    if(!history)return Status::ok;
    if(!retained || !task.history_ordinal || (input.stamp.available && !view->ring.capacity))return Status::invalid_argument;
    const auto& contract=std::get<NumericContract>(nodes_[task.node].numeric_outputs[port]);
    const auto status=validate_history_storage(contract,*retained);if(status!=Status::ok)return status;
    const auto prior=source_boundary(task.node,port,input.stamp)?IngressHistoryProgress{}:history_[task.node][port];
    return capture_ingress_history_progress(input,*task.history_ordinal,task.history_filled,prior,task.history_progress);
}
Status GraphTasks::validate_history_storage(const NumericContract& contract,const OwnedDataFrame& retained) const noexcept {
    OwnedHistoryIngressBudget budget{};
    if(!owned_history_ingress_budget(contract,profile_,budget))return Status::overflow;
    if(retained.retained_payload_capacity()>budget.payload_bytes ||
       retained.retained_metadata_capacity()>budget.metadata_bytes ||
       retained.retained_metadata_size()>profile_.admission.frame.max_metadata_bytes)return Status::exhausted;
    return Status::ok;
}

Status GraphTasks::clock(std::size_t node,const FrameStamp& event,DeliveryStamp delivery) noexcept {
    return admission(accept_clock(node,event,delivery));
}
Status GraphTasks::accept_clock(std::size_t node,const FrameStamp& event,DeliveryStamp delivery) noexcept {
    const auto valid=validate_clock(node,event);if(valid!=Status::ok)return valid;
    {const auto status=admit_ingress(node,0,clock_boundary(node,event));if(status!=Status::ok)return status;}
    auto* task=free_task(node);if(!task)return Status::would_block;
    const auto initialized=initialize_clock(*task,node,event,delivery);
    if(initialized==Status::ok)dispatch();
    return initialized;
}
Status GraphTasks::validate_clock(std::size_t node,const FrameStamp& event) const noexcept {
    if(node>=nodes_.size() || !event.has_sample_interval || !event.sample_count || event.sample_begin<0 ||
       event.sample_count>std::uint64_t(INT64_MAX) || event.sample_begin>INT64_MAX-std::int64_t(event.sample_count))return Status::invalid_argument;
    if(!clock_ingress(node))return Status::invalid_argument;
    const auto& prior=clocks_[node];
    const auto& retired=retired_epochs_[node][0];
    if(std::find(retired.begin(),retired.begin()+retired_counts_[node][0],event.producer_epoch)!=retired.begin()+retired_counts_[node][0])return Status::invalid_argument;
    if(clock_valid_[node] && prior.producer_epoch==event.producer_epoch &&
       (event.generation<prior.generation || (prior.generation==event.generation && event.sequence<=prior.sequence)))return Status::invalid_argument;
    return Status::ok;
}
Status GraphTasks::initialize_clock(GraphTask& task,std::size_t node,const FrameStamp& event,DeliveryStamp delivery) noexcept {
    auto stamp=event;stamp.discontinuity=clock_boundary(node,event);
    {const auto status=capture_stamp(task,stamp,stamp);if(status!=Status::ok)return status;}
    initialize_marker(task,node,0,stamp,delivery,GraphTaskMode::Clock);
    task.boundary=stamp.discontinuity;
    remember_clock(node,event);
    return Status::ok;
}
void GraphTasks::remember_clock(std::size_t node,const FrameStamp& event) noexcept {
    const bool changed=!clock_valid_[node] || !same_incarnation(clocks_[node],event);
    if(clock_valid_[node] && clocks_[node].producer_epoch!=event.producer_epoch) {
        remember_retired_epoch(node,0,clocks_[node].producer_epoch);
    }
    clocks_[node]=event;clocks_[node].stream_id={};clock_gaps_[node]=0;clock_valid_[node]=1;
    if(changed)wake_lineage(node);
}
bool GraphTasks::clock_boundary(std::size_t node,const FrameStamp& event) const noexcept {
    const auto& prior=clocks_[node];
    const bool gap=prior.has_sample_interval && prior.sample_count<=std::uint64_t(INT64_MAX) &&
        prior.sample_begin<=INT64_MAX-std::int64_t(prior.sample_count) && event.sample_begin!=prior.sample_begin+std::int64_t(prior.sample_count);
    return event.discontinuity || clock_gaps_[node] || gap || !clock_valid_[node] || prior.producer_epoch!=event.producer_epoch ||
        prior.generation!=event.generation || prior.epoch!=event.epoch || prior.graph_revision!=event.graph_revision;
}
Status GraphTasks::capture_stamp(GraphTask& task,const FrameStamp& event,FrameStamp& stamp) const noexcept {
    if(event.stream_id.size()>task.clock_stream.size())return Status::exhausted;
    std::copy(event.stream_id.begin(),event.stream_id.end(),task.clock_stream.begin());
    stamp=event;stamp.stream_id={task.clock_stream.data(),event.stream_id.size()};return Status::ok;
}
void GraphTasks::initialize_marker(GraphTask& task,std::size_t node,PortId port,const FrameStamp& stamp,
                                   DeliveryStamp delivery,GraphTaskMode mode) noexcept {
    initialize(task,node,0,{stamp,{}},Status::ok,delivery,++event_,0);
    task.mode=mode;task.ingress_port=port;task.causal_ticket=++window_;task.bind_causal(stamp);
    const bool clock=mode==GraphTaskMode::Clock;
    register_ingress(task,clock?stamp:accepted_[node][port],clock || accepted_valid_[node][port]!=0,clock);
}
Status GraphTasks::missing(std::size_t source,PortId port,const FrameStamp& event,DeliveryStamp delivery) noexcept {
    return admission(accept_missing(source,port,event,delivery));
}
Status GraphTasks::accept_missing(std::size_t source,PortId port,const FrameStamp& event,DeliveryStamp delivery) noexcept {
    const auto valid=validate_missing(source,port,event);if(valid!=Status::ok)return valid;
    const bool boundary=resume_barrier_ || event.discontinuity || capture_provenance_changed(source,port,false);
    {const auto status=admit_ingress(source,port,boundary);if(status!=Status::ok)return status;}
    auto* task=free_task(source);if(!task)return Status::would_block;
    const auto initialized=initialize_missing(*task,source,port,event,delivery,boundary);
    if(initialized==Status::ok){remember_missing_samples(source,port,event);observe_owner_source(*task);dispatch();}
    return initialized;
}
Status GraphTasks::validate_missing(std::size_t source,PortId port,const FrameStamp& event) const noexcept {
    if(source>=nodes_.size() || port>=nodes_[source].numeric_outputs.size())return Status::invalid_argument;
    {const auto status=validate_graph_missing(nodes_[source],port,event);if(status!=Status::ok)return status;}
    const auto advance=std::max(std::uint64_t{1},event.sequence);
    if(accepted_valid_[source][port] && accepted_[source][port].sequence>UINT64_MAX-advance)return Status::overflow;
    return Status::ok;
}
Status GraphTasks::initialize_missing(GraphTask& task,std::size_t source,PortId port,const FrameStamp& event,DeliveryStamp delivery,bool boundary) noexcept {
    FrameStamp stamp;const auto copied=capture_stamp(task,event,stamp);if(copied!=Status::ok)return copied;
    initialize_marker(task,source,port,stamp,delivery,GraphTaskMode::Missing);
    task.boundary=boundary;return Status::ok;
}
Status GraphTasks::admission(Status status,const DataFrameView* frame,std::size_t source,PortId port,IngressDelivery ingress_delivery) noexcept {
    if(status==Status::ok) {
        ++stats_.accepted;++stats_.active_ingress;stats_.peak_ingress=std::max(stats_.peak_ingress,stats_.active_ingress);
        if(frame)gaps_[source][port]=0;
    }else if(status==Status::would_block) {
        ++stats_.not_accepted;
        if(frame && ingress_delivery==IngressDelivery::RealtimeDropNew) {
            gaps_[source][port]=1;++stats_.dropped_packets;
            stats_.dropped_samples+=std::min(frame->stamp.sample_count,UINT64_MAX-stats_.dropped_samples);
        }
    }else ++stats_.rejected;
    return status;
}
bool GraphTasks::realtime_pcm(std::size_t source,PortId port,const DataFrameView& frame) const noexcept {
    if(source>=nodes_.size() || port>=nodes_[source].numeric_outputs.size() ||
       nodes_[source].node.kind!=NodeKind::AudioSource || !frame.stamp.available ||
       !frame.stamp.has_sample_interval || !frame.stamp.sample_count)return false;
    const auto* contract=std::get_if<NumericContract>(&nodes_[source].numeric_outputs[port]);
    const auto* input=std::get_if<NumericView>(&frame.payload);
    return contract && contract->shape.rank==Rank::Vector &&
        contract->shape.axes[0]==Axis::Sample && input && input->actual[0]==frame.stamp.sample_count;
}

std::size_t GraphTasks::node_blocker(const GraphTask& candidate,std::size_t source,std::size_t target) const noexcept {
    for(std::size_t slot=source*records_;slot<(source+1)*records_;++slot)
        if(slot!=candidate.slot && blocks(work_->tasks[slot],candidate,target))return slot;
    return absent;
}
std::size_t GraphTasks::ordered_blocker(const GraphTask& candidate,std::size_t target,bool local) const noexcept {
    for(auto at=events_->ancestor_rows[target];at<events_->ancestor_rows[target+1];++at) {
        const auto source=events_->ancestors[at];
        if(!local && source==candidate.node)continue;
        const auto blocked=node_blocker(candidate,source,target);
        if(blocked!=absent)return blocked;
    }
    return absent;
}
std::size_t GraphTasks::causal_blocker(const GraphTask& candidate) const noexcept {
    const auto self=ordered_blocker(candidate,candidate.node);
    if(self!=absent || !candidate.boundary)return self;
    for(const auto target:candidate.boundary_strands)if(boundary_target(candidate,target)) {
        const auto blocked=ordered_blocker(candidate,target);
        if(blocked!=absent)return blocked;
    }
    return absent;
}
bool GraphTasks::blocks(const GraphTask& before,const GraphTask& candidate,std::size_t target) const noexcept {
    if(before.phase==GraphTask::Phase::Free || before.phase==GraphTask::Phase::Retained)return false;
    if(before.event>candidate.event || (before.event==candidate.event && before.rank>=candidate.rank))return false;
    if(before.phase==GraphTask::Phase::Routing)return remaining_before(before,candidate,target);
    return before.node==target || reaches(before.node,target);
}
bool GraphTasks::remaining_before(const GraphTask& task,const GraphTask& candidate,std::size_t target) const noexcept {
    for(std::size_t ordinal=0;ordinal<task.output_count;++ordinal) {
        const auto& output=task.outputs[task.output_order[ordinal]];
        if(output.pending_routes && output_blocks(task,output,candidate,target))return true;
    }
    return false;
}
bool GraphTasks::output_blocks(const GraphTask& task,const GraphTaskOutput& output,
    const GraphTask& candidate,std::size_t target) const noexcept {
    const auto& routes=routes_[task.node][output.route_port];
    for(std::size_t at=0;at<routes.size();++at) {
        if(output.route_progress[at]==RouteDelivered)continue;
        const auto& route=routes[at];
        if(task.event==candidate.event && route_rank(task,output,route)>=candidate.rank)continue;
        if(route.node==target || reaches(route.node,target))return true;
    }
    return false;
}
void GraphTasks::prepare_boundaries() {
    for(auto& task:work_->tasks) {
        if(!boundary_task(task.node) && task.clock_targets.empty())continue;
        for(std::size_t target=0;target<nodes_.size();++target) {
            bool affected=reaches(task.node,target) || nodes_[target].clock==task.node;
            for(const auto source:task.clock_targets)affected=affected || source==target || reaches(source,target) || nodes_[target].clock==source;
            if(affected)task.boundary_strands.push_back(target);
        }
    }
}
std::uint64_t GraphTasks::route_rank(const GraphTask& task,const GraphTaskOutput& output,const GraphTaskRoute& route) noexcept {
    return task.rank+1+output.rank_offset+route.rank_offset;
}

void GraphTasks::dispatch() noexcept {
    for(std::size_t budget=32;budget;--budget) {
        const auto slot=events_->tasks.pop(Dispatch);if(slot==absent)break;
        dispatch_candidate(work_->tasks[slot]);
    }
    if(!servicing_ && !events_->tasks.empty(Dispatch))adapter_->completed();
    note_peak();
}
std::size_t GraphTasks::dispatch_blocker(const GraphTask& task) const noexcept {
    if(!staged(task.node))return causal_blocker(task);
    if(free_workspaces(task.node)!=1)return absent;
    return final_workspace_blocker(task);
}
std::size_t GraphTasks::older_unassigned_workspace(const GraphTask& task) const noexcept {
    for(std::size_t slot=task.node*records_;slot<(task.node+1)*records_;++slot)
        if(older_pending_workspace_needed(task,work_->tasks[slot]))return slot;
    return absent;
}
std::size_t GraphTasks::final_workspace_blocker(const GraphTask& task) const noexcept {
    // Both an earlier promise in an ancestor and an already routed invocation
    // without its own workspace must be able to consume this last resource.
    const auto older=older_unassigned_workspace(task);
    return older!=absent?older:ordered_blocker(task,task.node,false);
}
void GraphTasks::dispatch_candidate(GraphTask& task) noexcept {
    if(stats_.dispatcher_candidates!=UINT64_MAX)++stats_.dispatcher_candidates;
    if(!task.resetting && !lineage_current(task)) {
        task.terminal=TaskTerminal::Stale;transition(task,GraphTask::Phase::Routing);return;
    }
    const auto blocker=dispatch_blocker(task);
    if(blocker!=absent){events_->tasks.push(task_key(blocker),task.slot);return;}
    if(!reserve_workspace(task)){events_->tasks.push(workspace_key(task.node),task.slot);return;}
    dispatch_task(task);
}
void GraphTasks::schedule(GraphTask& task) noexcept {
    switch(task.phase) {
    case GraphTask::Phase::Pending:events_->tasks.push(Dispatch,task.slot);break;
    case GraphTask::Phase::Finished:events_->tasks.push(Commit,task.slot);break;
    case GraphTask::Phase::Routing:events_->tasks.push(task.published?Route:Publish,task.slot);break;
    default:events_->tasks.erase(task.slot);break;
    }
}
void GraphTasks::transition(GraphTask& task,GraphTask::Phase next) noexcept {
    update_phase_credits(task.phase,false);
    task.phase=next;
    update_phase_credits(next,true);
    refresh_result_credit(task);schedule(task);wake(task_key(task.slot));
}
void GraphTasks::update_phase_credits(GraphTask::Phase phase,bool entering) noexcept {
    const auto adjust=[entering](std::size_t& count) {if(entering)++count;else --count;};
    if(phase==GraphTask::Phase::Computing || phase==GraphTask::Phase::Finished)adjust(stats_.active_workspaces);
    if(phase==GraphTask::Phase::Finished)adjust(stats_.active_reorder);
}
void GraphTasks::refresh_result_credit(GraphTask& task) noexcept {
    const bool owns=task.phase==GraphTask::Phase::Finished || task.phase==GraphTask::Phase::Routing ||
        task.phase==GraphTask::Phase::Retained;
    stats_.active_publications-=task.accounted_outputs;
    task.accounted_outputs=owns?task.output_count:0;
    stats_.active_publications+=task.accounted_outputs;
}
void GraphTasks::stale_result(GraphTask& task) noexcept {
    task.terminal=TaskTerminal::Stale;
    discard_output_routes(task);
    release_unused_input(task);
}
void GraphTasks::link_reader(GraphTask& task) noexcept {++task.readers;++stats_.active_output_leases;}
void GraphTasks::unlink_reader(GraphTask& task) noexcept {--task.readers;--stats_.active_output_leases;}
void GraphTasks::wake(std::size_t key) noexcept {
    for(auto slot=events_->tasks.pop(key);slot!=absent;slot=events_->tasks.pop(key))schedule(work_->tasks[slot]);
    wake_edges(events_->edges,key);wake_edges(events_->edge_space,key);
}
void GraphTasks::wake_edges(SchedulerIndex& waits,std::size_t key) noexcept {
    for(auto edge=waits.pop(key);edge!=absent;edge=waits.pop(key)) {
        auto& task=work_->tasks[events_->edge_parent[edge]];
        auto& progress=task.route_deliveries[edge-task.edge_begin];
        if(progress==RouteWaitingResult)--stats_.waiting_result_routes;
        progress=RoutePending;
        events_->edges.erase(edge);events_->edge_space.erase(edge);
        schedule(task);
    }
}
void GraphTasks::wake_lineage(std::size_t source) noexcept {
    for(auto slot=events_->roots.front(source);slot!=absent;slot=events_->roots.next(slot))
        schedule(work_->tasks[slot]);
    wake_projection_lineage(source);
}
void GraphTasks::forget_route_waits(GraphTask& task) noexcept {
    for(std::size_t edge=task.edge_begin;edge<task.edge_begin+task.route_deliveries.size();++edge){
        auto& progress=task.route_deliveries[edge-task.edge_begin];
        if(progress==RouteWaitingResult)--stats_.waiting_result_routes;
        progress=RoutePending;
        events_->edges.erase(edge);events_->edge_space.erase(edge);
    }
}
TaskInvocation GraphTasks::task_invocation(GraphTask& task) noexcept {
    ReadyTaskIdentity identity{nodes_[task.node].node.id,0,task.input.stamp,task.delivery.graph_revision,task.delivery.epoch,task.event,0,0,{},0};
    identity.causal_ticket=task.causal_ticket;identity.causal_frame=task.causal_frame;
    identity.ticket=task.execution_ticket;
    identity.workspace=task.working_state?nodes_.size()+task.node*compute_workspaces+task.workspace+1:task.node+1;
    mutation_strands(task);
    const auto strands=std::span<const std::size_t>(task.mutation_strands);
    const auto strand=std::size_t(identity.workspace-1);
    return {identity,strand,GraphTask::compute,&task,work_,strands};
}
Status GraphTasks::streaming_dispatch_admission(GraphTask& task) noexcept {
    if(profile_.streaming_sample_pcm_energy){prepare_capture_phase(task);return Status::ok;}
    const bool source_unavailable=task.root<ingress_roots_.size() && !ingress_roots_[task.root].lineage.available;
    const auto native=begin_streaming_task(task,streaming_context_generation_,source_unavailable,streaming_clock_failure_,streaming_clock_fence_,
        work_->streaming_pcm_energy.get(),work_->streaming_alternate_grid.get(),work_->streaming_selected_tempo.get());
    if(native!=Status::ok)return native;
    const auto clock_failure=streaming_clock_failure(task);
    if(clock_failure!=dsp_kernels::rhythm::StreamingReason::None)streaming_clock_failure_=clock_failure;
    if(streaming_retired_ && streaming_task_preserves_raw(task)){
        task.streaming_receipt->header.flags|=std::uint32_t(StreamingOutcomeFlag::ContextRetired);
        task.streaming_receipt->header.streaming_reason=dsp_kernels::rhythm::StreamingReason::RetiredContext;
        return Status::unavailable;
    }
    return Status::ok;
}
void GraphTasks::prepare_capture_phase(GraphTask& task) noexcept {
    auto& energy=*work_->streaming_pcm_energy;
    if(!energy.matches_analyzer(nodes_[task.node].node.id) || task.mode!=GraphTaskMode::Node)return;
    auto& state=task.working_state?*task.working_state:(*work_->states)[task.node];
    auto* kernel=std::get_if<PreparedOperationKernel>(&state.kernel);
    if(!kernel)return;
    const auto* proof=!task.working_state && task.root<ingress_roots_.size()?
        energy.freeze_capture(task.input.stamp,ingress_roots_[task.root].captured,task.event):nullptr;
    kernel->bind_sample_phase(proof);
}
void GraphTasks::dispatch_task(GraphTask& task) noexcept {
    if(invocation_==UINT64_MAX){reject_dispatch(task);return;}
    task.execution_ticket=++invocation_;
    const auto native=streaming_dispatch_admission(task);
    if(native==Status::would_block){release_workspace(task);events_->tasks.push(SchedulerCredit,task.slot);return;}
    if(native!=Status::ok){reject_dispatch(task,native);return;}
    accept_dispatched_task(task,scheduler_->submit(task_invocation(task)));
}
void GraphTasks::accept_dispatched_task(GraphTask& task,const TaskSubmission& submitted) noexcept {
    if(submitted.admission==TaskAdmission::Rejected){reject_dispatch(task);return;}
    if(submitted.admission==TaskAdmission::NotAccepted) {
        release_streaming_dispatch(task);
        release_workspace(task);events_->tasks.push(SchedulerCredit,task.slot);return;
    }
    task.ticket=submitted.ticket;transition(task,GraphTask::Phase::Computing);
    if(task.streaming_receipt)streaming_started_=true;
    if(route_observer_)observe_route(task);
}
void GraphTasks::append_writer(GraphTask& task,std::size_t node,PortId port) noexcept {
    const auto strand=writer_strand(node,port);
    if(strand!=absent && std::find(task.mutation_strands.begin(),task.mutation_strands.end(),strand)==task.mutation_strands.end())
        task.mutation_strands.push_back(strand);
}
void GraphTasks::append_writers(GraphTask& task,std::size_t node) noexcept {
    for(const auto strand:writer_strands_[node])
        if(std::find(task.mutation_strands.begin(),task.mutation_strands.end(),strand)==task.mutation_strands.end())task.mutation_strands.push_back(strand);
}
void GraphTasks::mutation_strands(GraphTask& task) noexcept {
    task.mutation_strands.clear();
    if(task.working_state)return;
    const auto operation=nodes_[task.node].operation;
    if(operation==ProcessingOperation::Source)append_writer(task,task.node,task.ingress_port);
    else if(task.mode==GraphTaskMode::ScalarSink)
        append_writer(task,task.node,nodes_[task.node].endpoint_plan->inputs[task.lane].port);
    else append_writers(task,task.node);
    append_boundary_writers(task);
}
void GraphTasks::append_boundary_writers(GraphTask& task) noexcept {
    const bool clock=task.mode==GraphTaskMode::Clock || (task.mode==GraphTaskMode::Reset && task.reset_mode==GraphTaskMode::Clock);
    const auto targets=task.boundary?std::span<const std::size_t>(task.boundary_strands):clock?std::span<const std::size_t>(task.clock_targets):std::span<const std::size_t>{};
    for(const auto target:targets)if(boundary_target(task,target)) {
        task.mutation_strands.push_back(target);append_writers(task,target);
    }
}
bool GraphTasks::boundary_target(const GraphTask& task,std::size_t target) const noexcept {
    if(nodes_[task.node].operation!=ProcessingOperation::Source)return true;
    if(task.mode==GraphTaskMode::Clock || (task.resetting && task.reset_mode==GraphTaskMode::Clock))return true;
    for(const auto& route:routes_[task.node][task.ingress_port])
        if(route.node==target || reaches(route.node,target))return true;
    return false;
}
std::size_t GraphTasks::publication_strand(std::size_t node) const noexcept {
    if(scheduler_->strand_busy(node))return node;
    for(const auto strand:writer_strands_[node])
        if(scheduler_->strand_busy(strand) || scheduler_->strand_pinned(strand))return strand;
    return absent;
}
void GraphTasks::reject_dispatch(GraphTask& task,Status status) noexcept {
    release_workspace(task);
    task.terminal=TaskTerminal::Failed;task.status=status;
    finish_streaming(task,false);release_streaming_dispatch(task);
    transition(task,GraphTask::Phase::Routing);adapter_->completed();
}

void GraphTasks::finished(const TaskAcknowledgement& acknowledgement) noexcept {
    if(acknowledgement.identity.workspace&(UINT64_C(1)<<63)){
        auto& projection=*static_cast<GraphProjection*>(acknowledgement.context);
        if(projection.active && projection.ticket==acknowledgement.ticket)finish_projection(projection,acknowledgement);
        return;
    }
    auto& task=*static_cast<GraphTask*>(acknowledgement.context);
    if(task.phase==GraphTask::Phase::Computing && task.ticket==acknowledgement.ticket)acknowledge_task(task,acknowledgement);
}
bool GraphTasks::recover_aborted(GraphTask& task,bool started) noexcept {
    if(streaming_task_preserves_raw(task))return false;
    if(task.working_state || task.resetting || !started ||
       (task.terminal!=TaskTerminal::Cancelled && task.terminal!=TaskTerminal::Stale && task.terminal!=TaskTerminal::Failed))return false;
    if(task.terminal==TaskTerminal::Failed && task.failure_recovered && task.status==task.recovered_status)return false;
    prepare_aborted_reset(task);return true;
}
void GraphTasks::prepare_aborted_reset(GraphTask& task) noexcept {
    task.resetting=true;task.abort_terminal=task.terminal;task.abort_status=task.status;task.reset_mode=task.mode;task.mode=GraphTaskMode::Reset;
    task.boundary=false;release_reads();
    if(task.terminal!=TaskTerminal::Failed)discard_output_routes(task);
    task.ticket.reset();transition(task,GraphTask::Phase::Pending);
}
void GraphTasks::record_acknowledgement(GraphTask& task,const TaskAcknowledgement& acknowledgement) noexcept {
    task.status=task.resetting?task.abort_status:acknowledgement.result.status;
    const bool stale=!delivery_current(task) || !lineage_current(task);
    task.terminal=task.resetting?task.abort_terminal:stale?TaskTerminal::Stale:acknowledgement.result.terminal;
    if(task.status!=Status::ok && !task.resetting) {if(failed_!=UINT64_MAX)++failed_;last_error_=task.status;}
}
namespace {
void increment_streaming_counter(std::uint64_t& value) noexcept {if(value!=UINT64_MAX)++value;}
std::uint64_t* streaming_outcome_counter(SchedulerDiagnostics& stats,StreamingOutcomeDisposition disposition) noexcept {
    switch(disposition){
    case StreamingOutcomeDisposition::Issued:return &stats.streaming_issued;
    case StreamingOutcomeDisposition::IssuedUnavailable:return &stats.streaming_unavailable;
    case StreamingOutcomeDisposition::NoDeliveryMiss:return &stats.streaming_no_delivery;
    case StreamingOutcomeDisposition::RefusedBeforeUpdate:return &stats.streaming_refused;
    case StreamingOutcomeDisposition::Pending:return nullptr;
    }
    return nullptr;
}
}
void GraphTasks::record_streaming_outcome(GraphTask& task) noexcept {
    if(task.streaming_control!=StreamingControlDisposition::None){increment_streaming_counter(stats_.streaming_controls);task.streaming_finalized=true;return;}
    const auto& header=task.streaming_receipt->header;
    if(auto* counter=streaming_outcome_counter(stats_,header.disposition))increment_streaming_counter(*counter);
}
bool GraphTasks::finish_streaming(GraphTask& task,bool current) noexcept {
    const bool before=task.streaming_finalized;
    const auto previous=task.status;
    const auto failure=streaming_clock_failure(task);
    if(streaming_retired_ && streaming_task_preserves_raw(task))task.streaming_receipt->header.flags|=std::uint32_t(StreamingOutcomeFlag::ContextRetired);
    if(failure!=dsp_kernels::rhythm::StreamingReason::None)streaming_clock_failure_=failure;
    const bool issued=finalize_streaming_task(task,current && !streaming_retired_,streaming_output_observer_,failure_observer_!=nullptr,
        streaming_clock_failure_,streaming_clock_fence_);
    finish_streaming_statistics(task,before,previous);
    return issued;
}
void GraphTasks::finish_streaming_statistics(GraphTask& task,bool before,Status previous) noexcept {
    const auto finalized_failure=streaming_clock_failure(task);
    if(finalized_failure!=dsp_kernels::rhythm::StreamingReason::None)streaming_clock_failure_=finalized_failure;
    if(task.streaming_receipt && !before && (task.streaming_finalized || task.streaming_control!=StreamingControlDisposition::None))record_streaming_outcome(task);
    if(task.status!=Status::ok && previous==Status::ok){if(failed_!=UINT64_MAX)++failed_;last_error_=task.status;}
}
void GraphTasks::suppress_task_results(GraphTask& task) noexcept {
    discard_output_routes(task);release_unused_input(task);transition(task,GraphTask::Phase::Routing);note_peak();
}
void GraphTasks::retain_finished_outputs(GraphTask& task) noexcept {
    retain_outputs(task);
    if(!task.streaming_publications_committed)commit_publications(task);
    release_unused_input(task);
}

void GraphTasks::acknowledge_task(GraphTask& task,const TaskAcknowledgement& acknowledgement) noexcept {
    record_acknowledgement(task,acknowledgement);
    const auto native=finish_streaming(task,delivery_current(task) && lineage_current(task));
    if(!native){suppress_task_results(task);return;}
    if(recover_aborted(task,acknowledgement.started))return;
    if(task.terminal==TaskTerminal::Cancelled || task.terminal==TaskTerminal::Stale)
        discard_output_routes(task);
    if(!task.working_state)retain_finished_outputs(task);
    transition(task,task.working_state?GraphTask::Phase::Finished:GraphTask::Phase::Routing);note_peak();
}
void GraphTasks::pin_output(GraphTask& task,const HistoryPublication& publication) noexcept {
    if(!publication.known){task.status=Status::incompatible_contract;task.terminal=TaskTerminal::Failed;return;}
    pin_owner(task,publication.storage);pin_owner(task,publication.mask);
    for(const auto owner:publication.coordinates)pin_owner(task,owner);
}
void GraphTasks::pin_owner(GraphTask& task,PortIdentity owner) noexcept {
    const auto at=index(nodes_,owner.node);
    if(at!=absent)retain_history_strand(task,writer_strand(at,owner.port));
}
void GraphTasks::retain_history_strand(GraphTask& task,std::size_t node) noexcept {
    if(node==absent || std::find(task.history_strands.begin(),task.history_strands.end(),node)!=task.history_strands.end())return;
    if(task.history_strands.size()==task.history_strands.capacity() || !scheduler_->pin_strand(node)) {
        task.status=Status::exhausted;task.terminal=TaskTerminal::Failed;return;
    }
    task.history_strands.push_back(node);task.pinned=true;
}
void GraphTasks::retain_outputs(GraphTask& task) noexcept {
    // Actual emissions can skip ports or repeat them. Pack their disjoint
    // descendant spans in capture order inside the prepared upper bound.
    std::uint64_t rank_offset=0;
    for(std::size_t ordinal=0;ordinal<task.output_count;++ordinal) {
        auto& output=task.outputs[task.output_order[ordinal]];
        output.rank_offset=rank_offset;
        rank_offset+=port_weight(routes_[task.node][output.route_port]);
        if(!retain_output(task,output))return;
    }
    for(std::size_t at=0;at<task.sink_count;++at) {
        const auto* numeric=std::get_if<NumericView>(&task.sinks[at].frame.payload);
        if(task.sinks[at].frame.stamp.available && numeric && numeric->ring.capacity)pin_output(task,task.sink_histories[at]);
    }
}
bool GraphTasks::retain_output(GraphTask& task,GraphTaskOutput& output) noexcept {
    std::ranges::fill(output.route_progress,RoutePending);
    output.pending_routes=output.route_progress.size();
    output.causal_ticket=task.causal_ticket;output.causal_frame=task.causal_frame;
    if(nodes_[output.producer].node.id==profile_.analysis_frame_node && output.port==0) {
        if(window_==UINT64_MAX) {task.status=Status::exhausted;task.terminal=TaskTerminal::Failed;discard_output_routes(task);return false;}
        output.causal_ticket=++window_;output.causal_frame=output.frame.view().stamp;
    }
    if(output.frame.pinned_history())pin_output(task,output.history);
    return true;
}
void GraphTasks::commit_publications(GraphTask& task) noexcept {
    for(std::size_t ordinal=0;ordinal<task.output_count;++ordinal) {
        auto& output=task.outputs[task.output_order[ordinal]];
        commit_publication(task,output.producer,output.port,output.frame.view(),output.history);
    }
    for(std::size_t at=0;at<task.sink_count;++at) {
        const auto& sink=task.sinks[at];
        commit_publication(task,task.node,sink.identity.port,sink.frame,task.sink_histories[at]);
    }
}
namespace {
void freeze_history_rows(GraphTask& task,const PlanNode& owner,PortId port,const HistoryPublication& history) noexcept {
    const PortIdentity endpoint{owner.node.id,port};
    if(!history.known || !history.stamp.available || history.storage!=endpoint || history.origin!=endpoint)return;
    const auto storage=direct_history_storage(owner,port,history.storage_generation);
    if(!storage.reset_generation)return;
    for(std::size_t i=0;i<task.history_count;++i) {
        auto& row=task.histories[i].event;
        if(row.event==NumericHistoryEventKind::Row && row.endpoint.identity==endpoint &&
           row.accepted_row_ordinal==history.row_ordinal && row.filled_count==history.filled)row.storage=storage;
    }
}
}
void GraphTasks::commit_publication(GraphTask& task,std::size_t node,PortId port,const DataFrameView& frame,
    HistoryPublication& history) noexcept {
    const auto* numeric=std::get_if<NumericView>(&frame.payload);
    const auto status=commit_history_publication(nodes_[node],(*work_->states)[node],port,history,frame.stamp.stream_id,
        numeric?numeric->planes:std::span<const PlaneLayout>{});
    if(status!=Status::ok){task.status=status;task.terminal=TaskTerminal::Failed;}
    else if(nodes_[node].operation==ProcessingOperation::History)freeze_history_rows(task,nodes_[node],port,history);
}
void GraphTasks::publish_output(GraphTask& task,std::size_t ordinal,NumericRuntimeCallbacks callbacks) noexcept {
    std::uint64_t elapsed=0;PortDelivery delivery{profile_,task.aliases,callbacks,elapsed};
        auto& output=task.outputs[task.output_order[ordinal]];
        const auto& node=nodes_[output.producer];const auto& configured=task.graph->nodes[node.configured];
        NumericPortFrameView event{task.graph->graph_id,{node.node.id,output.port},PortDirection::Output,configured.kind,
            node.numeric_outputs[output.port],output.frame.view(),output.status,task.delivery,output.causal_ticket,output.causal_frame,{}};
        restore_inline_source_view(task,event.frame);
        event.streaming_control=task.streaming_control;
        observe_owner_rhythm(task,event);
        begin_publication(task,ordinal,graph_core::frames::PublicationKind::Output);event.publication=publication_;
        if(callbacks.output && task.streaming_finalized)task.streaming_observed=true;
        delivery.output(event,node.internal_conversion);
        end_output_publication(task,output);
}
void GraphTasks::observe_owner_rhythm(const GraphTask& task,const NumericPortFrameView& event) noexcept {
    auto* energy=work_->streaming_pcm_energy.get();
    if(!energy || task.source>=nodes_.size() ||
        !energy->matches_source(nodes_[task.source].node.id,task.ingress_port))return;
    if(profile_.streaming_sample_pcm_energy){
        if(energy->matches(event.identity.node,event.identity.port) && task.root<ingress_roots_.size())
            energy->observe_capture(event,ingress_roots_[task.root].captured,task.event,task.execution_ticket);
        return;
    }
    if(!streaming_context_generation_ || streaming_retired_)return;
    const auto& timing=*profile_.streaming_rhythm_timing;
    if(energy->matches(event.identity.node,event.identity.port))
        energy->observe(event,timing,*streaming_context_generation_,task.event,task.execution_ticket);
    observe_owner_btrack(task,event);
}
void GraphTasks::observe_owner_btrack(const GraphTask& task,const NumericPortFrameView& event) noexcept {
    const auto& timing=*profile_.streaming_rhythm_timing;
    auto* alternate=work_->streaming_alternate_grid.get();
    if(alternate && alternate->matches(event.identity))
        alternate->observe(event,timing,*streaming_context_generation_,task.event,task.execution_ticket);
    auto* tempo=work_->streaming_selected_tempo.get();
    if(tempo && tempo->matches(event.identity))
        tempo->observe(event,timing,*streaming_context_generation_,task.event,task.execution_ticket);
}
void GraphTasks::end_output_publication(GraphTask& task,GraphTaskOutput& output) noexcept {
    end_publication();output.publication_done=true;
    finish_output_alias(task,output);release_unused_input(task);
}
void GraphTasks::publish_sink(GraphTask& task,std::size_t at,NumericRuntimeCallbacks callbacks) noexcept {
    std::uint64_t elapsed=0;PortDelivery delivery{profile_,task.aliases,callbacks,elapsed};
        auto event=task.sinks[at];event.causal_ticket=task.causal_ticket;event.causal_frame=task.causal_frame;
        restore_inline_source_view(task,event.frame);
        begin_publication(task,at,graph_core::frames::PublicationKind::Sink);event.publication=publication_;
        delivery.sink(event);end_publication();
}
void GraphTasks::restore_inline_source_view(const GraphTask& task,DataFrameView& frame) const noexcept {
    if(!inline_ingress_ || task.event!=inline_ticket_ || !frame.stamp.available)return;
    const auto* root=&task;
    while(root->parent!=absent)root=&work_->tasks[root->parent];
    if(root->rank || !forwards_dense_input(frame,root->input))return;
    const auto* borrowed=std::get_if<NumericView>(&inline_ingress_->payload);
    auto* observed=std::get_if<NumericView>(&frame.payload);
    if(!borrowed || !observed || !observed->contract || observed->contract->shape.rank==Rank::Scalar || observed->ring.capacity ||
       observed->semantic_silence!=borrowed->semantic_silence || observed->actual!=borrowed->actual)return;
    // Only synchronous callbacks see the original layout. Scheduler records
    // retain their prepared copy, including any publication token loan.
    const auto* contract=observed->contract;*observed=*borrowed;observed->contract=contract;
}
void GraphTasks::publish_history(GraphTask& task,std::size_t at,NumericRuntimeCallbacks callbacks) noexcept {
    std::uint64_t elapsed=0;PortDelivery delivery{profile_,task.aliases,callbacks,elapsed};
        auto event=task.histories[at].event;event.endpoint.causal_ticket=task.causal_ticket;event.endpoint.causal_frame=task.causal_frame;
        begin_publication(task,at,graph_core::frames::PublicationKind::History);event.endpoint.publication=publication_;
        delivery.history(event);end_publication();
}
void GraphTasks::publish_sample(GraphTask& task,std::size_t at) noexcept {
    if(!profile_.execution_sample)return;
    auto sample=task.samples[at];sample.causal_ticket=task.causal_ticket;sample.causal_frame=task.causal_frame;
         if(sample.analysis_frame)for(std::size_t ordinal=0;ordinal<task.output_count;++ordinal) {
             const auto& output=task.outputs[task.output_order[ordinal]];
             if(output.port==0 && output.frame.view().stamp.sequence==sample.stamp.sequence) {
                 sample.causal_ticket=output.causal_ticket;sample.causal_frame=output.causal_frame;break;
             }
         }
    profile_.execution_sample(profile_.execution_sample_user,sample);
}
bool GraphTasks::publish_one(GraphTask& task,NumericRuntimeCallbacks callbacks) noexcept {
    if(task.publication_output<task.output_count) {publish_output(task,task.publication_output++,callbacks);return true;}
    if(task.publication_sink<task.sink_count) {publish_sink(task,task.publication_sink++,callbacks);return true;}
    if(task.publication_history<task.history_count) {publish_history(task,task.publication_history++,callbacks);return true;}
    if(task.publication_sample<task.sample_count) {publish_sample(task,task.publication_sample++);return true;}
    return false;
}
void GraphTasks::set_failure_observer(NumericNodeFailureCallback callback,void* user) noexcept {
    if(servicing_)return;
    failure_observer_=callback;failure_user_=user;
}
void GraphTasks::set_route_observer(ReadyTaskRouteTraceCallback callback,void* user) noexcept {
    if(servicing_)return;
    route_observer_=callback;route_user_=user;
}
void GraphTasks::set_source_acceptance_observer(NumericSourceAcceptanceCallback callback,void* user) noexcept {
    if(servicing_)return;
    source_acceptance_observer_=callback;source_acceptance_user_=user;
}
std::uint64_t GraphTasks::publication_invocation(const graph_core::frames::PublicationToken& token) const noexcept {
    return token.generation && token==publication_?token.generation:0;
}
std::uint64_t GraphTasks::publication_ingress(const graph_core::frames::PublicationToken& token) const noexcept {
    return publication_invocation(token)?work_->tasks[token.slot].event:0;
}
Status GraphTasks::bind_streaming_context(std::uint64_t generation) noexcept {
    if(streaming_retired_ || streaming_started_ || pending() || servicing_)return Status::would_block;
    streaming_context_generation_=generation;return Status::ok;
}
std::optional<StreamingPublicationReceipt> GraphTasks::streaming_publication_receipt(const graph_core::frames::PublicationToken& token) const noexcept {
    if(publication_scope_==PublicationScope::None || token.kind!=graph_core::frames::PublicationKind::Output ||
        !publication_invocation(token) || token.slot>=work_->tasks.size())return std::nullopt;
    const auto& task=work_->tasks[token.slot];
    if(!task.streaming_receipt || !task.streaming_finalized || task.streaming_control!=StreamingControlDisposition::None ||
        task.phase==GraphTask::Phase::Free || task.slot!=token.slot || task.execution_ticket!=token.generation || !streaming_context_generation_)return std::nullopt;
    if(publication_scope_==PublicationScope::StreamingOutcome?token.index!=absent:token.index>=task.output_count)return std::nullopt;
    const auto& receipt=*task.streaming_receipt;
    if(receipt.header.disposition==StreamingOutcomeDisposition::Pending || !(receipt.header.key_presence_mask&1) ||
        receipt.header.prepared_context_generation!=*streaming_context_generation_ || receipt.header.producer_invocation!=task.execution_ticket)return std::nullopt;
    return receipt;
}
void GraphTasks::publish_failure(GraphTask& task) noexcept {
    const bool native=streaming_task_suppresses_routing(task);
    if(!failure_observer_ || (!native && (task.terminal!=TaskTerminal::Failed || !lineage_current(task))))return;
    NumericNodeFailure failure{nodes_[task.node].node.id,task.event,task.causal_ticket,task.causal_frame,task.status,{}};
    if(native){begin_publication(task,absent,graph_core::frames::PublicationKind::Output);publication_scope_=PublicationScope::StreamingOutcome;failure.publication=publication_;}
    failure_observer_(failure_user_,failure);
    if(native)task.streaming_observed=true;
    if(native)end_publication();
}
void GraphTasks::publish_pending(NumericRuntimeCallbacks callbacks) noexcept {
    for(std::size_t budget=32;budget;--budget) {
        const auto slot=events_->tasks.pop(Publish);if(slot==absent)break;
        publish_candidate(work_->tasks[slot],callbacks);
    }
}
void GraphTasks::publish_candidate(GraphTask& task,NumericRuntimeCallbacks callbacks) noexcept {
    const bool current=delivery_current(task) && lineage_current(task);
    if(!current){finish_publications(task,false);return;}
    const auto before=publication_blocker(task);
    if(before!=absent){events_->tasks.push(task_key(before),task.slot);return;}
    publish_one(task,callbacks);
    if(publication_remaining(task)){schedule(task);return;}
    finish_publications(task,true);
}
void GraphTasks::finish_publications(GraphTask& task,bool current) noexcept {
    // Report this task's failure before descendant status aggregation.
    if(current || streaming_task_suppresses_routing(task))publish_failure(task);
    if(!task.published && task.streaming_receipt && task.streaming_finalized && task.streaming_control==StreamingControlDisposition::None &&
        !task.streaming_observed && stats_.streaming_unobserved!=UINT64_MAX)++stats_.streaming_unobserved;
    task.published=true;
    task.callbacks_borrow_input=false;release_unused_input(task);
    schedule(task);wake(task_key(task.slot));
}
bool GraphTasks::publication_remaining(const GraphTask& task) const noexcept {
    return task.publication_output<task.output_count || task.publication_sink<task.sink_count ||
        task.publication_history<task.history_count || task.publication_sample<task.sample_count;
}
bool GraphTasks::publishes_node(const GraphTask& task,std::size_t node) const noexcept {
    if(task.node==node)return true;
    const bool clock=task.mode==GraphTaskMode::Clock || (task.mode==GraphTaskMode::Reset && task.reset_mode==GraphTaskMode::Clock);
    return clock && std::find(task.clock_targets.begin(),task.clock_targets.end(),node)!=task.clock_targets.end();
}
std::size_t GraphTasks::publisher_blocker(const GraphTask& candidate,std::size_t source,std::size_t target) const noexcept {
    for(std::size_t slot=source*records_;slot<(source+1)*records_;++slot) {
        const auto& before=work_->tasks[slot];
        if(before.phase==GraphTask::Phase::Free || before.published || before.event>candidate.event ||
           (before.event==candidate.event && before.rank>=candidate.rank))continue;
        if(publishes_node(before,target))return slot;
    }
    return absent;
}
std::size_t GraphTasks::target_publication_blocker(const GraphTask& task,std::size_t target) const noexcept {
    const auto local=publisher_blocker(task,target,target),clock=events_->clock_publishers[target];
    return local==absent && clock!=absent && clock!=target?publisher_blocker(task,clock,target):local;
}
std::size_t GraphTasks::publication_blocker(const GraphTask& candidate) const noexcept {
    const auto local=target_publication_blocker(candidate,candidate.node);if(local!=absent)return local;
    for(std::size_t ordinal=0;ordinal<candidate.output_count;++ordinal) {
        const auto target=candidate.outputs[candidate.output_order[ordinal]].producer;
        const auto before=target_publication_blocker(candidate,target);
        if(before!=absent)return before;
    }
    return absent;
}
std::size_t GraphTasks::route_blocker(const GraphTask& parent,std::size_t node,std::uint64_t rank) const noexcept {
    GraphTask prospective;prospective.node=node;prospective.event=parent.event;
    prospective.rank=rank;prospective.slot=absent;
    const auto blocker=causal_blocker(prospective);
    return blocker!=absent && !may_stage(prospective)?task_key(blocker):absent;
}
bool GraphTasks::deliver(GraphTask& parent,GraphTaskOutput& output,std::size_t at) noexcept {
    const auto& route=routes_[parent.node][output.route_port][at];
    auto* child=free_task(route.node);
    const auto rank=route_rank(parent,output,route);
    const auto blocked=child?route_blocker(parent,route.node,rank):space_key(route.node);
    wait_route(parent,output,at,blocked,route.node);
    if(blocked!=absent)return false;
    initialize_routed_task(*child,parent,route,output,rank);
    return true;
}
void GraphTasks::wait_route(const GraphTask& task,const GraphTaskOutput& output,std::size_t at,
    std::size_t blocker,std::size_t target) noexcept {
    const auto edge=events_->edge_id(task,output,at);
    events_->edges.erase(edge);events_->edge_space.erase(edge);
    if(blocker==absent)return;
    const bool result_full=blocker==space_key(target);
    output.route_progress[at]=result_full?RouteWaitingResult:RouteWaiting;
    if(result_full) {
        ++stats_.waiting_result_routes;
        stats_.peak_waiting_result_routes=std::max(stats_.peak_waiting_result_routes,stats_.waiting_result_routes);
    }
    events_->edges.push(blocker,edge);
    if(staged(target) && !result_full)events_->edge_space.push(workspace_key(target),edge);
}
void GraphTasks::initialize_routed_task(GraphTask& child,GraphTask& parent,const GraphTaskRoute& route,
    GraphTaskOutput& output,std::uint64_t rank) noexcept {
    auto input=output.frame.view();auto status=output.status;
    if(route.mode==GraphTaskMode::Disconnected) {
        disconnected_input(nodes_[route.node],(*work_->states)[route.node],input);
        status=Status::ok;
    }
    if(!input.stamp.available)status=Status::unavailable;
    initialize(child,parent.mode==GraphTaskMode::Clock?output.producer:parent.source,route.lane,input,status,parent.delivery,parent.event,rank);
    link_routed_task(child,parent,route,output);
}
void GraphTasks::link_routed_task(GraphTask& child,GraphTask& parent,const GraphTaskRoute& route,
    GraphTaskOutput& output) noexcept {
    child.mode=route.mode;child.parent=parent.slot;child.ingress_port=parent.ingress_port;
    child.causal_ticket=output.causal_ticket;child.bind_causal(output.causal_frame);
    child.input_history=output.history;
    child.root=parent.root;++ingress_roots_[child.root].refs;
    events_->roots.push(ingress_roots_[child.root].node,child.slot);
    lease_routed_input(child,parent,route,output);
}
void GraphTasks::lease_routed_input(GraphTask& child,GraphTask& parent,const GraphTaskRoute& route,
    GraphTaskOutput& output) noexcept {
    if(route.mode!=GraphTaskMode::Disconnected) {
        child.parent_output=retain_output_read(parent,output,route_observer_!=nullptr);
        child.parent_reads_ring=output.frame.pinned_history();
    }
    link_reader(parent);
    if(child.parent_reads_ring)++parent.pending_inputs;
}
std::optional<PortId> GraphTasks::observed_input_port(const GraphTask& child,const GraphTaskOutput& output) const noexcept {
    const auto& target=nodes_[child.node];
    if(target.endpoint_plan && child.lane<target.endpoint_plan->inputs.size()) {
        const auto& input=target.endpoint_plan->inputs[child.lane];
        return input.parent==output.producer?std::optional<PortId>(input.port):std::nullopt;
    }
    const auto& inputs=graph_.nodes[target.configured].inputs;
    return target.parent==output.producer && !inputs.empty()?std::optional<PortId>(inputs.front().id):std::nullopt;
}
void GraphTasks::observe_route(const GraphTask& child) const noexcept {
    if(child.resetting || child.parent==absent || child.parent_output==absent)return;
    const auto& parent=work_->tasks[child.parent];
    const auto& output=parent.outputs[child.parent_output];
    if(!parent.execution_ticket || output.producer!=parent.node)return;
    const auto input=observed_input_port(child,output);
    if(input)route_observer_(route_user_,{parent.execution_ticket,child.execution_ticket,child.event,child.causal_ticket,
        nodes_[parent.node].node.id,nodes_[child.node].node.id,output.port,*input});
}

bool GraphTasks::route_one(GraphTask& task) noexcept {
    if(streaming_task_suppresses_routing(task))return true;
    if(!delivery_current(task) || !lineage_current(task)) {
        stale_result(task);return true;
    }
    bool complete=true;
    for(std::size_t ordinal=0;ordinal<task.output_count;++ordinal) {
        auto& output=task.outputs[task.output_order[ordinal]];
        if(output.pending_routes && !route_output(task,output))complete=false;
    }
    return complete;
}
bool GraphTasks::route_output(GraphTask& task,GraphTaskOutput& output) noexcept {
    const auto& routes=routes_[task.node][output.route_port];
    // A blocked edge still participates in causal checks for its descendants.
    for(std::size_t at=0;at<routes.size();++at) {
        if(output.route_progress[at]!=RoutePending)continue;
        if(!deliver(task,output,at))continue;
        output.route_progress[at]=RouteDelivered;
        --output.pending_routes;
        wake(task_key(task.slot));
    }
    finish_output_alias(task,output);release_unused_input(task);
    return output.pending_routes==0;
}

void GraphTasks::retain(GraphTask& task) noexcept {
    transition(task,GraphTask::Phase::Retained);
    release_unused_input(task);
    release_publication_pin(task);
    if(!task.readers)release(task.slot);
}
void GraphTasks::release_publication_pin(GraphTask& task) noexcept {
    if(!task.pinned || task.pending_inputs || task.phase!=GraphTask::Phase::Retained)return;
    for(const auto node:task.history_strands)scheduler_->unpin_strand(node);
    task.pinned=false;
}
void GraphTasks::consume_input(GraphTask& task) noexcept {
    if(task.parent==absent)return;
    auto& parent=work_->tasks[task.parent];
    task.parent=absent;
    release_output_read(parent,std::exchange(task.parent_output,absent));
    release_reader(parent,task.parent_reads_ring);
}
void GraphTasks::release_unused_input(GraphTask& task) noexcept {
    if(!task.aliased_outputs && !task.callbacks_borrow_input && !task.deferred_input_readers)consume_input(task);
}
std::size_t GraphTasks::retain_output_read(GraphTask& task,GraphTaskOutput& output,bool identify) noexcept {
    if(output.input_alias)++output.alias_readers;
    else if(!identify)return absent;
    return std::size_t(&output-task.outputs.data());
}
void GraphTasks::release_output_read(GraphTask& task,std::size_t index) noexcept {
    if(index==absent)return;
    auto& output=task.outputs[index];if(!output.input_alias)return;
    --output.alias_readers;
    finish_output_alias(task,output);release_unused_input(task);
}
void GraphTasks::finish_output_alias(GraphTask& task,GraphTaskOutput& output) noexcept {
    if(!output.input_alias || !output.publication_done || output.pending_routes || output.alias_readers)return;
    output.input_alias=false;--task.aliased_outputs;
}
void GraphTasks::discard_output_routes(GraphTask& task) noexcept {
    for(std::size_t ordinal=0;ordinal<task.output_count;++ordinal) {
        auto& output=task.outputs[task.output_order[ordinal]];
        output.pending_routes=0;output.publication_done=true;
        finish_output_alias(task,output);
    }
    task.output_count=task.history_count=task.sink_count=task.sample_count=0;
    task.callbacks_borrow_input=false;
    forget_route_waits(task);
}
void GraphTasks::release_reader(GraphTask& task,bool reads_publication) noexcept {
    if(reads_publication)--task.pending_inputs;
    unlink_reader(task);release_publication_pin(task);
    if(!task.readers && task.phase==GraphTask::Phase::Retained)release(task.slot);
}

void GraphTasks::release(std::size_t slot) noexcept {
    auto& task=work_->tasks[slot];
    if(task.pinned)for(const auto node:task.history_strands)scheduler_->unpin_strand(node);
    consume_input(task);release_ingress(task);
    retire_record(task);
}
void GraphTasks::retire_record(GraphTask& task) noexcept {
    events_->roots.erase(task.slot);
    transition(task,GraphTask::Phase::Free);task.owned={};task.retention.reset();--active_;
    --stats_.active_result_records;
    wake(space_key(task.node));wake(workspace_key(task.node));
}
namespace {
unsigned terminal_priority(TaskTerminal terminal) noexcept {
    switch(terminal) {
    case TaskTerminal::Cancelled:return 3;
    case TaskTerminal::Stale:return 2;
    case TaskTerminal::Failed:return 1;
    default:return 0;
    }
}
}
void GraphTasks::accumulate_ingress(GraphIngress& root,const GraphTask& task) noexcept {
    if(root.explicitly_cancelled)return;
    const auto prior=terminal_priority(root.result.terminal),next=terminal_priority(task.terminal);
    if(next>prior || (!prior && !next && !task.rank))root.result.terminal=task.terminal;
    const unsigned error=task.terminal==TaskTerminal::Failed?2u:1u;
    if(task.status!=Status::ok && (error>root.error_priority || (error==root.error_priority && task.rank<root.error_rank))) {
        root.error_priority=error;root.error_rank=task.rank;root.result.status=task.status;
    }
}
void GraphTasks::release_ingress(const GraphTask& task) noexcept {
    auto& root=ingress_roots_[task.root];
    accumulate_ingress(root,task);
    if(!--root.refs)finish_ingress(root);
}
void GraphTasks::finish_ingress(const GraphIngress& root) noexcept {
    if(root.event==inline_ticket_)inline_status_=root.result.status;
    ++stats_.terminal;--stats_.active_ingress;
    if(root.result.terminal==TaskTerminal::Failed)++stats_.failed;
    if(root.result.terminal==TaskTerminal::Cancelled)++stats_.cancelled;
    if(root.result.terminal==TaskTerminal::Stale)++stats_.stale;
    assert(terminal_count_<terminals_.size());
    terminals_[terminal_count_++]={root.event,root.delivery,root.result.status,static_cast<NumericTerminal>(root.result.terminal)};
}

void GraphTasks::route() noexcept {
    for(std::size_t budget=32;budget;--budget) {
        const auto slot=events_->tasks.pop(Route);if(slot==absent)break;
        auto& task=work_->tasks[slot];
        if(route_one(task))retain(task);
    }
}

Status GraphTasks::commit(DeliveryStamp current,NumericRuntimeCallbacks callbacks) noexcept {
    if(servicing_)return Status::would_block;
    streaming_output_observer_=callbacks.output!=nullptr;
    begin_service(current);
    scheduler_->service(32,[](void* raw,const TaskAcknowledgement& acknowledgement) noexcept {
        static_cast<GraphTasks*>(raw)->finished(acknowledgement);
    },this);
    publish_projections();commit_finished();publish_pending(callbacks);route();dispatch();
    // Routing can release the final reader pin after service has dispatched.
    scheduler_->retry_ready();
    note_peak();
    publish_terminals(callbacks);finish_service();return Status::ok;
}
void GraphTasks::begin_service(DeliveryStamp current) noexcept {
    servicing_=true;
    if(stats_.dispatcher_passes!=UINT64_MAX)++stats_.dispatcher_passes;
    const bool changed=current.graph_revision!=current_.graph_revision || current.epoch!=current_.epoch;
    current_=current;
    if(changed)for(std::size_t root=0;root<nodes_.size();++root)wake_lineage(root);
    if(read_.held)release_reads();
}
void GraphTasks::publish_terminals(NumericRuntimeCallbacks callbacks) noexcept {
    if(callbacks.terminal)for(std::size_t at=0;at<terminal_count_;++at)callbacks.terminal(callbacks.user,terminals_[at]);
    terminal_count_=0;
}
void GraphTasks::finish_service() noexcept {
    servicing_=false;
    if(deferred_cancel_){deferred_cancel_=false;cancel();}
    if(completions())adapter_->completed();
}

bool GraphTasks::pending() const noexcept {return active_!=0 || active_projections_!=0;}
bool GraphTasks::completions() const noexcept {
    if(ready_projection())return true;
    if(scheduler_->has_ready_completions())return true;
    return !events_->tasks.empty(Dispatch) || !events_->tasks.empty(Commit) ||
        !events_->tasks.empty(Publish) || !events_->tasks.empty(Route);
}
bool GraphTasks::node_busy(std::size_t node) const noexcept {
    return scheduler_->strand_busy(node);
}
void GraphTasks::cancel() noexcept {
    cancel_ingress();
    if(servicing_){deferred_cancel_=true;return;}
    release_reads();
    resume_barrier_=true;
    for(auto& source:gaps_)std::fill(source.begin(),source.end(),1);
    std::fill(clock_gaps_.begin(),clock_gaps_.end(),1);
    for(auto& task:work_->tasks)cancel_task(task);
    cancel_projections();
    if(pending())adapter_->completed();
}
void GraphTasks::cancel_ingress() noexcept {
    for(auto& root:ingress_roots_)if(root.refs) {
        root.explicitly_cancelled=true;root.result={TaskTerminal::Cancelled,Status::ok};
    }
}
void GraphTasks::cancel_task(GraphTask& task) noexcept {
    if(task.phase==GraphTask::Phase::Free)return;
    if(task.resetting) {task.abort_terminal=TaskTerminal::Cancelled;task.abort_status=Status::ok;return;}
    if(task.phase==GraphTask::Phase::Computing) {
        if(task.ticket)scheduler_->cancel(*task.ticket);
        return;
    }
    retire_cancelled_task(task);
}
void GraphTasks::retire_cancelled_task(GraphTask& task) noexcept {
    task.terminal=TaskTerminal::Cancelled;task.status=Status::ok;
    discard_output_routes(task);
    release_unused_input(task);
    transition(task,task.phase==GraphTask::Phase::Pending?GraphTask::Phase::Routing:task.phase);
}
void GraphTasks::note_peak() noexcept {
    stats_.peak_output_leases=std::max(stats_.peak_output_leases,stats_.active_output_leases);
    stats_.peak_publications=std::max(stats_.peak_publications,stats_.active_publications);
    stats_.peak_workspaces=std::max(stats_.peak_workspaces,stats_.active_workspaces+active_projections_);
    stats_.peak_reorder=std::max(stats_.peak_reorder,stats_.active_reorder);
    stats_.peak_pinned_history=std::max(stats_.peak_pinned_history,scheduler_->pinned_strands());
}
void GraphTasks::describe_credits(SchedulerDiagnostics& result) const noexcept {
    result.output_lease_capacity=work_->tasks.size()+work_->projections.size();
    result.reorder_capacity=work_->tasks.size();result.pinned_history_capacity=writer_count_;
    for(const auto& task:work_->tasks)result.publication_capacity+=task.outputs.size();
    result.pinned_history=scheduler_->pinned_strands();
    result.projection_capacity=work_->projections.size();result.active_projections=active_projections_;
    result.active_workspaces+=active_projections_;
}
SchedulerDiagnostics GraphTasks::diagnostics() const noexcept {
    auto result=stats_;const auto queue=scheduler_->queue()->diagnostics();
    result.active_tasks=active_;result.prepared_reserved_bytes=prepared_bytes_;
    result.ready=queue.ready;result.finished=queue.finished;result.ready_capacity=queue.capacity;
    result.peak_ready=queue.peak_ready;result.peak_finished=queue.peak_finished;
    describe_credits(result);
    return result;
}
std::size_t GraphTasks::owned_bytes() const noexcept {
    std::size_t bytes=sizeof(*this)+sizeof(Work)+work_->tasks.capacity()*sizeof(GraphTask)+work_->projections.capacity()*sizeof(GraphProjection)+weights_.capacity()*sizeof(std::uint64_t)+reachable_.capacity();
    if(scheduler_)bytes+=scheduler_->owned_bytes();
    bytes+=admission_owned_bytes();
    bytes+=route_owned_bytes();
    bytes+=workspace_owned_bytes();
    if(events_)bytes+=events_->owned_bytes();
    for(const auto& task:work_->tasks)bytes+=task_owned_bytes(task);
    return bytes+history_metadata_owned_bytes()+streaming_owner_bytes();
}
std::size_t GraphTasks::streaming_owner_bytes() const noexcept {
    return (work_->streaming_pcm_energy?work_->streaming_pcm_energy->owned_bytes():0)
        +(work_->streaming_alternate_grid?sizeof(StreamingAlternateGrid):0)
        +(work_->streaming_selected_tempo?sizeof(StreamingSelectedTempo):0);
}
std::size_t GraphTasks::history_metadata_owned_bytes() const noexcept {
    std::size_t bytes=0;
    for(std::size_t at=0;at<nodes_.size();++at)if(!(*work_->states)[at].history_sources.empty()) {
        std::size_t metadata=0;history_metadata_bytes(nodes_[at],profile_.admission.frame,metadata);bytes+=metadata;
    }
    return bytes;
}
std::size_t GraphTasks::workspace_owned_bytes() const noexcept {
    auto bytes=work_->workspaces.capacity()*sizeof(decltype(Work::workspaces)::value_type);
    for(std::size_t node=0;node<work_->workspaces.size();++node)
        if(staged(node))bytes+=compute_workspaces*working_state_owned_bytes(node);
    return bytes;
}
std::size_t GraphTasks::route_owned_bytes() const noexcept {
    auto bytes=routes_.capacity()*sizeof(decltype(routes_)::value_type);
    for(const auto& node:routes_) {
        bytes+=node.capacity()*sizeof(std::vector<GraphTaskRoute>);
        for(const auto& output:node)bytes+=output.capacity()*sizeof(GraphTaskRoute);
    }
    return bytes;
}
std::size_t GraphTasks::admission_owned_bytes() const noexcept {
    std::size_t bytes=staged_costs_.capacity()*sizeof(ProcessingResources)+retired_owned_bytes()+clock_gaps_.capacity()+clock_valid_.capacity();
    bytes+=source_admission_owned_bytes();
    bytes+=clocks_.capacity()*sizeof(FrameStamp)+terminals_.capacity()*sizeof(NumericTerminalEvent)+
        ingress_roots_.capacity()*sizeof(GraphIngress)+ingress_bases_.capacity()*sizeof(std::size_t);
    bytes+=writer_strands_.capacity()*sizeof(std::vector<std::size_t>)+read_.pins.capacity()*sizeof(std::size_t)+read_reachability_.capacity();
    for(const auto& ports:writer_strands_)bytes+=ports.capacity()*sizeof(std::size_t);
    return bytes;
}
namespace {
template<class Entry>
std::size_t source_port_table_bytes(const std::vector<std::vector<Entry>>& table) noexcept {
    auto bytes=table.capacity()*sizeof(std::vector<Entry>);
    for(const auto& ports:table)bytes+=ports.capacity()*sizeof(Entry);
    return bytes;
}
}
std::size_t GraphTasks::source_admission_owned_bytes() const noexcept {
    return source_port_table_bytes(accepted_valid_)+source_port_table_bytes(gaps_)+
        source_port_table_bytes(history_)+source_port_table_bytes(accepted_)+source_port_table_bytes(sample_ends_);
}
std::size_t GraphTasks::retired_owned_bytes() const noexcept {
    std::size_t bytes=retired_epochs_.capacity()*sizeof(decltype(retired_epochs_)::value_type)+
        (retired_counts_.capacity()+retired_next_.capacity())*sizeof(std::vector<std::size_t>);
    for(const auto& retired:retired_epochs_)bytes+=retired.capacity()*sizeof(std::array<std::uint64_t,16>);
    for(const auto& count:retired_counts_)bytes+=count.capacity()*sizeof(std::size_t);
    for(const auto& next:retired_next_)bytes+=next.capacity()*sizeof(std::size_t);
    return bytes;
}
std::size_t GraphTasks::task_owned_bytes(const GraphTask& task) const noexcept {
        std::size_t bytes=task.outputs.capacity()*sizeof(GraphTaskOutput)+task.output_order.capacity()*sizeof(std::size_t)+task.used_outputs.capacity()+task.route_deliveries.capacity()+source_retention_bytes(task.node);
        if(task.streaming_receipt)bytes+=sizeof(StreamingPublicationReceipt);
        bytes+=callback_owned_bytes(task);
        bytes+=task.ingress.capacity()*sizeof(TaskFrame)+(task.clock_targets.capacity()+task.boundary_strands.capacity()+task.history_strands.capacity()+task.mutation_strands.capacity())*sizeof(std::size_t)+task.clock_stream.capacity();
        bytes+=task.profile.additional_fourier_backends.capacity()*sizeof(std::shared_ptr<const dsp_kernels::FourierBackendFactory>);
        for(const auto& output:task.outputs)bytes+=output.frame.owned_bytes();
        for(const auto& input:task.ingress)bytes+=input.owned_bytes();
    return bytes;
}
std::size_t GraphTasks::working_state_owned_bytes(std::size_t node) const noexcept {
    std::size_t metadata=0;history_metadata_bytes(nodes_[node],profile_.admission.frame,metadata);
    const auto& cost=staged_costs_[node];
    return cost.plan_bytes+cost.payload_bytes+cost.scratch_bytes+sizeof(State)+256+metadata;
}
std::size_t GraphTasks::callback_owned_bytes(const GraphTask& task) const noexcept {
    auto bytes=task.histories.capacity()*sizeof(GraphTaskHistory)+task.samples.capacity()*sizeof(NumericExecutionSample)+task.sinks.capacity()*sizeof(NumericPortFrameView);
    bytes+=task.sink_values.capacity()*sizeof(std::array<std::byte,8>)+task.sink_planes.capacity()*sizeof(PlaneLayout)+task.sink_histories.capacity()*sizeof(HistoryPublication);
    for(const auto& history:task.histories) {
            bytes+=history.endpoint_stream.capacity();
            bytes+=history.compact.capacity()*sizeof(std::unique_ptr<TaskFrame>);
            for(const auto& compact:history.compact)if(compact)bytes+=sizeof(TaskFrame)+compact->owned_bytes();
    }
    return bytes;
}
} // namespace dataflow_runtime::detail
