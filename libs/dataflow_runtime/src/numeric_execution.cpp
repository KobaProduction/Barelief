#include "runtime_internal.h"
#include "preparation_support.h"
#include "signal_time.h"
#include "frame_access.h"
#include "mixer_execution.h"
#include "transform_execution.h"
#include "matrix_execution.h"
#include "value_execution.h"
#include "history_execution.h"
#include "conversion_execution.h"
#include "ingress_acceptance.h"
#include "port_delivery.h"
#include "graph_tasks.h"
#include "streaming_rhythm_publication.h"
#include <graph_core/detail/frame_bridge.h>
#include <wled_protocol/wled_packet.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace dataflow_runtime {
using namespace detail;
using namespace domain;
using namespace signal_contracts;
Status PreparedGraph::process_numeric_ports(NodeId ingress,const DataFrameView& input,RuntimeContext& c,DeliveryStamp delivery,NumericRuntimeCallbacks callbacks) const noexcept {
    return process_numeric_impl(ingress,input,c,delivery,callbacks,nullptr,{},{},{});
}
Status PreparedGraph::process_numeric_ports(NodeId ingress,PortId port,const DataFrameView& input,RuntimeContext& c,DeliveryStamp delivery,NumericRuntimeCallbacks callbacks) const noexcept {
    return process_numeric_impl(ingress,input,c,delivery,callbacks,nullptr,{},{},{},port);
}
NumericSubmission PreparedGraph::submit_numeric_ports(NodeId ingress,PortId port,const DataFrameView& input,
    RuntimeContext& context,DeliveryStamp delivery,NumericRuntimeCallbacks callbacks,IngressDelivery ingress_delivery) const noexcept {
    const auto status=process_numeric_impl(ingress,input,context,delivery,callbacks,nullptr,{},{},{},port,false,ingress_delivery);
    if(status==Status::would_block)return {NumericAdmission::NotAccepted,0,status};
    if(status!=Status::ok)return {NumericAdmission::Rejected,0,status};
    return {NumericAdmission::Accepted,context.impl_->tasks?context.impl_->tasks->last_ticket():0,Status::ok};
}
namespace {
struct RuntimeDispatch {
    std::span<const PlanNode> nodes;
    std::span<State> states;
    const NumericProcessingGraph& graph;
    const NumericRuntimeProfile& profile;
    DeliveryStamp delivery;
    NumericRuntimeCallbacks callbacks;
    const DataFrameView& input;
    const std::size_t source_index;
    const PortId ingress_port;
    const NumericContract* history_input;
    const bool external_history;
    const std::optional<std::uint64_t> history_ordinal;
    const std::uint64_t real_filled;
    Status result=Status::ok;
    GraphTask* task=nullptr;
    NumericPortFrameView endpoint(const PlanNode& n,PortDirection direction,PortId port,const DataFrameView& frame,Status s) const noexcept {
        const auto& cn=graph.nodes[n.configured];
        const DataContract* contract=direction==PortDirection::Input?&n.numeric_input:&n.numeric_outputs[port];
        if(direction==PortDirection::Input && n.endpoint_plan)
            for(const auto& input:n.endpoint_plan->inputs)if(input.port==port){contract=&input.contract;break;}
        return NumericPortFrameView{graph.graph_id,{n.node.id,port},direction,cn.kind,*contract,frame,s,delivery,0,{},{}};
    }
    Status gather(const PlanNode& n,State& state,const DataFrameView& frame,NumericGatherOutput& out) const noexcept {
        const auto& plan=n.gather->gather;const auto& source=std::get<NumericView>(frame.payload);
        const auto actual=plan.input_contract().shape.rank==Rank::Matrix && plan.output_contract().shape.rank==Rank::Vector?std::array{source.actual[1],std::size_t{1}}:source.actual;
        NumericGatherDestination destination{{&plan.output_contract(),state.gather_payload,plan.output_planes(),actual,{},{}},state.gather_metadata};
        return gather_numeric_frame(plan,frame,{},destination,state.gather_scratch,out);

    }
    std::size_t history_producer(std::size_t at) const noexcept {
        if(task && task->input_history.known)return index(nodes,task->input_history.origin.node);
        return at==source_index && external_history?source_index:absent;
    }
    std::uint64_t history_ordinal_for(std::size_t producer) const noexcept {
        if(task && task->input_history.known)return task->input_history.row_ordinal;
        return producer==source_index && external_history?history_ordinal.value_or(0):0;
    }
    std::uint64_t history_filled() const noexcept {return task && task->input_history.known?task->input_history.filled:external_history?real_filled:0;}
    void update_history_mask(std::span<std::byte> mirror,const NumericView& source,bool silence,
                             std::size_t changed) const noexcept {
        const auto capacity=source.ring.capacity;
        for(std::size_t row=source.actual[0]-changed;row<source.actual[0];++row) {
            const auto physical=(source.ring.oldest+row)%capacity;
            const auto masked=silence || source.semantic_silence ||
                (!source.ring.silence_mask.empty() && source.ring.silence_mask[row]!=std::byte{0});
            mirror[physical]=mirror[physical+capacity]=masked?std::byte{1}:std::byte{0};
        }
    }
    NumericView history_route(State& state,const NumericView& source,std::size_t port,bool silence,bool seed,std::size_t producer,const FrameStamp& stamp) const noexcept {
        if(!stamp.available)return without_numeric_payload(source);
        auto view=source;auto& mirror=state.route_masks[port];const auto capacity=source.ring.capacity;
        if(!capacity || capacity>mirror.size()/2)return view;
        auto& continuity=state.route_state[port];
        const auto producer_id=producer==absent?NodeId{-1}:nodes[producer].node.id;
        const auto ordinal=history_ordinal_for(producer);
        const auto producer_port=task && task->input_history.known?task->input_history.origin.port:ingress_port;
        seed=seed || !continuity.valid || continuity.producer!=producer_id || continuity.producer_port!=producer_port || continuity.epoch!=stamp.producer_epoch ||
            continuity.generation!=stamp.generation || stamp.discontinuity || ordinal<continuity.ordinal;
        const auto changed=seed?source.actual[0]:std::size_t(std::min(std::uint64_t(source.actual[0]),ordinal-continuity.ordinal));
        // Mirrored physical metadata publishes a contiguous logical mask without
        // shifting/copying the history payload or the mask on every row.
        update_history_mask(mirror,source,silence,changed);
        continuity={producer_id,ordinal,stamp.producer_epoch,stamp.generation,true,producer_port};
        view.ring.silence_mask={mirror.data()+source.ring.oldest,capacity};view.semantic_silence=source.semantic_silence;return view;

    }
};
class NodeRun {
    RuntimeDispatch& runtime;
    const std::size_t i;
    const PlanNode& n;
    State& state;
    const NumericRuntimeProfile& profile;
    const FrameLimits& limits;
    const NumericRuntimeCallbacks callbacks;
    const DeliveryStamp delivery;
    Status& result;
    const PortId ingress_port;
    const NumericContract* history_input;
    const bool external_history;
    const std::optional<std::uint64_t> history_ordinal;
    const std::uint64_t real_filled;
    const DataFrameView& incoming;
    const std::size_t selector_lane;
    const bool first;
    DataFrameView current;
    Status downstream_status,status=Status::ok;
    std::uint64_t child_time=0;
    PortDelivery port_delivery;
    bool disconnected=false,marker_sequenced=false;
    FrameStamp marker_stamp;
    std::uint64_t now() const noexcept {return measurement_now(profile);}
    NumericPortFrameView endpoint(const PlanNode& node,PortDirection direction,PortId port,const DataFrameView& frame,Status status) const noexcept {return runtime.endpoint(node,direction,port,frame,status);}
    Status gather(const PlanNode& node,State& state,const DataFrameView& frame,NumericGatherOutput& out) const noexcept {return runtime.gather(node,state,frame,out);}
    std::size_t history_producer(std::size_t at) const noexcept {return runtime.history_producer(at);}
    NumericView history_route(State& state,const NumericView& source,std::size_t port,bool silence,bool seed,std::size_t producer,const FrameStamp& stamp) const noexcept {return runtime.history_route(state,source,port,silence,seed,producer,stamp);}
    Status copy_selector_values(const NumericView& source,MutableNumericView& destination) const noexcept {
        for(std::size_t row=0;row<source.actual[0];++row){
            std::uint64_t bits=0;auto status=load_bits(source,{0,row,0},source.contract->dtype,bits);if(status!=Status::ok)return status;
            status=store_bits(destination,{0,row,0},destination.contract->dtype,bits);if(status!=Status::ok)return status;
        }
        return Status::ok;
    }
    void selector_storage(DataFrameView& frame,PortId port) noexcept {
        if(n.operation!=ProcessingOperation::InputSelector || !frame.stamp.available)return;
        auto& source=std::get<NumericView>(frame.payload);auto destination=mutable_output(n,state,port);
        std::size_t required=0;const auto layout=required_storage(*destination.contract,source.planes,required);
        if(layout==Status::ok && source.storage.size()>=required)return;
        destination.actual=source.actual;destination.coordinates=source.coordinates;
        const auto copied=copy_selector_values(source,destination);
        if(copied!=Status::ok){result=copied;frame.stamp.available=false;downstream_status=copied;}
        else source=destination.view();
    }
    Status fill_scalar_silence(const PlanNode::ScalarInput& input,const NumericContract& contract,
                               std::array<std::byte,8>& bytes,const std::array<PlaneLayout,1>& planes,
                               DataFrameView& delivered) const noexcept {
        MutableNumericView zero{&contract,bytes,planes,{1,1},{},{}};
        if(input.parent==absent && !input.clock_known)delivered.stamp.available=false;
        const auto filled=fill_silence(zero,limits);if(filled!=Status::ok)return filled;
        auto value=zero.view();if(!delivered.stamp.available)value.storage={};
        delivered.payload=value;
        return Status::ok;
    }
    void deliver_scalar_input(const PlanNode& sink,const PlanNode::ScalarInput& input,const DataFrameView& frame) noexcept {
        auto delivered=frame;const auto& contract=std::get<NumericContract>(input.contract);
        alignas(std::max_align_t) std::array<std::byte,8> bytes{};
        const std::array<PlaneLayout,1> planes{{{0,{0,0}}}};
        if(!sink.node.enabled || input.parent==absent) {
            const auto filled=fill_scalar_silence(input,contract,bytes,planes,delivered);
            if(filled!=Status::ok){result=filled;return;}
        }else if(auto* value=std::get_if<NumericView>(&delivered.payload))value->contract=&contract;
        if(callbacks.sink_input)port_delivery.sink({runtime.graph.graph_id,{sink.node.id,input.port},PortDirection::Input,
            runtime.graph.nodes[sink.configured].kind,input.contract,delivered,
            delivered.stamp.available?Status::ok:Status::unavailable,delivery,0,{},{}});
    }
    Status frame_status(PortId port,const DataFrameView& frame) const noexcept {
        if(state.extension)return state.extension->output_status(port);
        return frame.stamp.available?Status::ok:downstream_status==Status::ok?Status::unavailable:downstream_status;
    }
    void emit(PortId port) noexcept {
        const bool measured=profile.execution_sample && n.node.id==profile.analysis_frame_node && port==0;
        const auto began=measured?now():0;
        auto& frame=state.numeric_frames[port];++state.stats.produced;selector_storage(frame,port);
        if(auto* numeric=std::get_if<NumericView>(&frame.payload))numeric->contract=&std::get<NumericContract>(n.numeric_outputs[port]);
        stamp_state(state,frame.stamp);
        const auto captured=runtime.task->capture(i,port,frame,frame_status(port,frame));
        if(captured!=Status::ok){runtime.task->failure_recovered=false;result=captured;}
        if(measured)profile.execution_sample(profile.execution_sample_user,{n.node.id,frame.stamp,0,now()-began,true,0,{}});
    }
    bool sequence_marker() noexcept {
            if(n.node.kind!=NodeKind::PcmResampler || marker_sequenced)return true;
            if(state.output_sequence==UINT64_MAX)return false;
            marker_stamp.sequence=++state.output_sequence;
            if(!marker_stamp.source_sequence)marker_stamp.source_sequence=current.stamp.sequence;
            marker_stamp.discontinuity=marker_stamp.discontinuity || state.pending_discontinuity;
            marker_sequenced=true;
            for(auto& frame:state.numeric_frames){frame.stamp=marker_stamp;frame.stamp.available=false;}
            return true;

    }
    void emit_unavailable_frames() noexcept {
        for(std::size_t port=0;port<state.numeric_frames.size();++port) {
            if(n.operation==ProcessingOperation::Source && port!=ingress_port)continue;
            auto& frame=state.numeric_frames[port];frame.stamp=marker_stamp;frame.stamp.available=false;
            if(auto* numeric=std::get_if<NumericView>(&frame.payload))*numeric=without_numeric_payload(*numeric);
            else std::get<StructuredView>(frame.payload).bytes={};
            emit(PortId(port));
        }
    }
    Status reject(Status cause,bool transient=false) noexcept {
        if(!transient){++state.stats.errors;result=cause;}
        downstream_status=cause;
        if(n.node.kind==NodeKind::PcmResampler) {
            std::get<ResamplerKernel>(state.kernel).operation().reset();
            state.pending_discontinuity=true;
        }
        if(!sequence_marker())return Status::overflow;
        emit_unavailable_frames();
        return Status::ok;
    }
    std::optional<Status> process_unavailable() noexcept {
        if(!sequence_marker())return Status::overflow;
        if(n.operation==ProcessingOperation::History && callbacks.history) {
            const auto& frame=state.numeric_frames[0];
            const auto& value=std::get<NumericView>(frame.payload);
            const auto status=downstream_status==Status::ok?Status::unavailable:downstream_status;
            port_delivery.history({NumericHistoryEventKind::Unavailable,endpoint(n,PortDirection::Output,0,frame,status),
                *value.contract,{},state.progress,value.ring.capacity,state.row_ordinal});
        }
        return {};
    }
    std::optional<Status> process_bypass() noexcept {
            state.numeric_frames[0]=current;
            if(n.operation==ProcessingOperation::Converter && n.gather && std::get<NumericView>(current.payload).ring.capacity){const auto producer=history_producer(n.parent!=absent?n.parent:n.numeric_clock_parent);
                if(producer!=absent){state.row_ordinal=runtime.history_ordinal_for(producer);state.progress=std::size_t(runtime.history_filled());}
                const auto& view=std::get<NumericView>(current.payload);state.frames=view.actual[0];state.oldest=view.ring.oldest;}

        return {};
    }
    std::optional<Status> process_mixture() noexcept {state.numeric_frames[0]=current;

        return {};
    }
    std::optional<Status> process_extension() noexcept {
        if(!state.extension)return reject(Status::unavailable);
        status=state.extension->accept(n,state,selector_lane,current,limits);
        if(runtime.task && status!=Status::ok){runtime.task->failure_recovered=state.extension->failure_recovered();runtime.task->recovered_status=status;}
        if(status==Status::would_block)return Status::ok;
        if(status==Status::unavailable)marker_stamp.discontinuity=true;
        if(status!=Status::ok)return reject(status,status==Status::unavailable);
        return {};
    }
    FourierTrace fourier_trace() const noexcept {
        if(n.node.id!=runtime.profile.ready_task_trace_fft_node)return {};
        auto stamp=current.stamp;
        stamp.stream_id={};
        ReadyTaskIdentity identity{n.node.id,0,stamp,delivery.graph_revision,delivery.epoch,0,0,0,{},0};
        if(runtime.task){identity.ticket=runtime.task->execution_ticket;identity.causal_ticket=runtime.task->causal_ticket;identity.causal_frame=runtime.task->causal_frame;}
        identity.workspace=i+1;
        identity.causal_frame.stream_id={};
        return {runtime.profile.ready_task_executor,identity};
    }
    std::optional<Status> process_paired() noexcept {
            status=accept_paired_operation(n,state,selector_lane,current,limits,fourier_trace());
            if(status==Status::would_block)return Status::ok;
            // ArrayProduct invalidates the failed lane/pending result itself.
            // Its other validated held inputs belong to subsequent invocations.
            if(status!=Status::ok && n.operation==ProcessingOperation::ArrayProduct && runtime.task) {
                runtime.task->failure_recovered=true;
                runtime.task->recovered_status=status;
            }
            if(status!=Status::ok)return reject(status,status==Status::unavailable);

        return {};
    }
    std::optional<Status> process_matrix() noexcept {
            status=execute_matrix(n,state,current,limits,runtime.graph.execution_interval);
            if(status!=Status::ok)return reject(status);

        return {};
    }
    std::optional<Status> process_matrix_row() noexcept {
            status=execute_matrix_row(n,state,current,limits);
            if(status!=Status::ok)return reject(status,status==Status::unavailable);

        return {};
    }
    std::optional<Status> process_array_fill() noexcept {
            status=execute_array_fill(n,state,current,limits);
            if(status!=Status::ok)return reject(status,false);

        return {};
    }
    std::optional<Status> process_metadata() noexcept {
            status=execute_metadata(n,state,current,limits);
            if(status!=Status::ok)return reject(status,n.node.kind==NodeKind::SampleRate && status==Status::unavailable);

        return {};
    }
    std::optional<Status> process_extract() noexcept {
            status=execute_extract(n,state,current,limits);
            if(status!=Status::ok)return reject(status,false);

        return {};
    }
    std::optional<Status> process_selector() noexcept {
            state.numeric_frames[0]=current;
            if(!n.node.enabled){auto silence=std::get<NumericView>(zero_value(n.numeric_outputs[0],state.numeric_outputs[0]));
                const auto& original=std::get<NumericView>(current.payload);silence.actual=original.actual;silence.coordinates=original.coordinates;
                state.numeric_frames[0].payload=silence;}

        return {};
    }
    void route_output(std::size_t p,bool open,std::uint16_t selected) noexcept {
auto& out=state.numeric_frames[p];out=current;
                if(!state.route_masks.empty() && std::get<NumericView>(current.payload).ring.capacity){
                    out.payload=history_route(state,std::get<NumericView>(current.payload),p,disconnected || !open || (n.operation==ProcessingOperation::Switch && p!=selected),first,
                        history_producer(n.operation==ProcessingOperation::Source?i:n.parent!=absent?n.parent:n.numeric_clock_parent),current.stamp);
                    return;
                }
                if(!open || (n.operation==ProcessingOperation::Switch && p!=selected)){
                    out.payload=zero_value(n.numeric_outputs[p],state.numeric_outputs[p]);
                    if(auto* silenced=std::get_if<NumericView>(&out.payload)){const auto& input_value=std::get<NumericView>(current.payload);
                        silenced->actual=input_value.actual;silenced->coordinates=input_value.coordinates;}
                }    }
    std::optional<Status> process_routing() noexcept {
        bool open=runtime.graph.nodes[n.configured].enabled;std::uint16_t selected=0;
        if(n.operation==ProcessingOperation::Source){route_output(ingress_port,open,selected);return {};}
        if(n.operation!=ProcessingOperation::Source){const auto& parameters=std::get<RouteProcessingParameters>(runtime.graph.nodes[n.configured].parameters);open=open && parameters.open;selected=parameters.selected;}
        for(std::size_t port=0;port<state.numeric_frames.size();++port)route_output(port,open,selected);
        return {};
    }
    std::optional<Status> process_conversion() noexcept {
        std::optional<ConversionHistoryOrigin> origin;
        if(std::get<NumericView>(current.payload).ring.capacity){
            const auto producer=history_producer(n.parent!=absent?n.parent:n.numeric_clock_parent);
            if(producer!=absent)origin=ConversionHistoryOrigin{runtime.nodes[producer].node.id,runtime.history_ordinal_for(producer),std::size_t(runtime.history_filled()),runtime.task->input_history.origin.port};
        }
        const auto converted=execute_conversion(n,state,current,limits,origin);
        if(converted.status!=Status::ok){if(converted.reject)return reject(converted.status);++state.stats.errors;result=downstream_status=converted.status;}
        return {};
    }
    std::optional<Status> process_music() noexcept {
            status=execute_music(n,state,current,limits);if(status!=Status::ok)return reject(status);

        return {};
    }
    std::optional<Status> process_transform() noexcept {
            const auto transformed=execute_transform(n,state,current,limits,{this,
                [](void* user){static_cast<NodeRun*>(user)->emit(0);},
                [](void* user,Status status){return static_cast<NodeRun*>(user)->reject(status);}});
            if(transformed.completed)return transformed.status;
            if(transformed.status!=Status::ok){++state.stats.errors;result=transformed.status;downstream_status=transformed.status;}

        return {};
    }
    Status load_wled_values(const NumericView& source) noexcept {
        if(source.actual[0]>state.values.size() || source.ring.capacity)return Status::incompatible_contract;
        for(std::size_t index=0;index<source.actual[0];++index){
            const auto status=load_element(source,{0,index,0},state.values[index]);if(status!=Status::ok)return status;
            if(!std::isfinite(state.values[index]))return Status::overflow;
        }
        return Status::ok;
    }
    Status retain_wled_mel(const NumericView& source) noexcept {
        auto& join=state.wled_inputs.front();
        if(current.stamp.stream_id.size()>join.stream.size())return Status::exhausted;
        if(n.node.enabled){const auto loaded=load_wled_values(source);if(loaded!=Status::ok)return loaded;}
        std::copy(current.stamp.stream_id.begin(),current.stamp.stream_id.end(),join.stream.begin());
        join.stream_size=current.stamp.stream_id.size();join.count=source.actual[0];
        join.retain(0,current.stamp);return Status::ok;
    }
    Status retain_wled_scalar(const NumericView& source) noexcept {
        double value=0;Status loaded=Status::incompatible_contract;
        if(source.contract->dtype==DType::Float64)loaded=load_element(source,{},value);
        else if(source.contract->dtype==DType::Float32){float scalar=0;loaded=load_element(source,{},scalar);value=scalar;}
        if(loaded!=Status::ok)return loaded;
        if(!std::isfinite(value) || value<0 || value>std::numeric_limits<float>::max())return Status::overflow;
        auto& join=state.wled_inputs.front();join.scalars[selector_lane-1]=float(value);
        join.retain(selector_lane,current.stamp);return Status::ok;
    }
    float wled_scalar(std::size_t lane,float fallback) const noexcept {
        return n.endpoint_plan->inputs[lane].parent==absent?fallback:state.wled_inputs.front().scalars[lane-1];
    }
    void publish_wled(NumericBuffer& packet) noexcept {
        auto& join=state.wled_inputs.front();auto stamp=join.stamps[0];
        stamp.stream_id={join.stream.data(),join.stream_size};
        state.numeric_frames[0]={stamp,StructuredView{&std::get<StructuredContract>(n.numeric_outputs[0]),packet.storage()}};
        join.emitted=join.stamps[0];join.published=true;join.pending={};
    }

    Status encode_wled(NumericBuffer& packet) noexcept {
        const auto destination=std::span(reinterpret_cast<std::uint8_t*>(packet.bytes.data()),packet.bytes.size());
        if(!n.node.enabled)return wled_protocol::silence(0,destination,{0,wled_protocol::packet_size}).status==wled_protocol::Status::Ok?Status::ok:Status::invalid_argument;
        const auto& join=state.wled_inputs.front();
        const auto encoded=wled_protocol::encode_mel({state.values.data(),join.count},wled_scalar(1,n.wled_peak_hz),wled_scalar(2,n.wled_magnitude),n.gain,0,destination,{state.values.size(),wled_protocol::packet_size});
        if(encoded.status==wled_protocol::Status::Ok)return Status::ok;
        return encoded.status==wled_protocol::Status::NonFiniteInput || encoded.status==wled_protocol::Status::NonFiniteResult?Status::overflow:Status::invalid_argument;
    }
std::optional<Status> publish_wled_ready() noexcept {
        auto& join=state.wled_inputs.front();
        if(n.node.enabled && !join.ready(n))return Status::ok;
        auto& packet=state.numeric_outputs[0];
        const auto encoded=encode_wled(packet);
        if(encoded!=Status::ok){join.pending={};return reject(encoded);}
        publish_wled(packet);
        return {};
    }

    std::optional<Status> process_wled() noexcept {
        auto& join=state.wled_inputs.front();
        if(!n.node.enabled && selector_lane!=0)return Status::ok;
        if(!current.stamp.available){join.pending={};return process_unavailable();}
        if(join.already_published(current.stamp))return Status::ok;
        const auto& source=std::get<NumericView>(current.payload);
        const auto retained=retain_wled_input(source);
        if(retained!=Status::ok){join.pending={};return reject(retained);}
        return publish_wled_ready();
    }
    Status retain_wled_input(const NumericView& source) noexcept {
        return selector_lane==0?retain_wled_mel(source):retain_wled_scalar(source);
    }
    std::optional<Status> process_reduction() noexcept {NumericGatherOutput compact;status=n.node.enabled?gather(n,state,current,compact):Status::ok;
            auto dst=mutable_output(n,state,0);
            if(status==Status::ok)status=n.node.enabled?numeric_kernel_status(dsp_kernels::reduce(*n.reduction,std::get<NumericView>(compact.frame.payload),dst,state.numeric_scratch).status):fill_silence(dst,limits);
            if(status==Status::ok)state.numeric_frames[0]={current.stamp,dst.view()};else {downstream_status=status;if(status!=Status::unavailable)result=status;}

        return {};
    }
    void compact_scalar_history(const NumericContract& history,NumericGatherOutput& compact) noexcept {
            compact.frame={state.numeric_frames[0].stamp,
                n.node.enabled?current.payload:zero_value(n.numeric_input,state.numeric_zero)};
            const auto capacity=state.numeric_outputs[0].actual[0];
            const auto& view=std::get<NumericView>(state.numeric_frames[0].payload);
            const auto newest=view.actual[0]-1;
            compact.row.history=true;
            compact.row.silenced=!n.node.enabled || std::get<NumericView>(compact.frame.payload).semantic_silence;
            compact.row.logical_row=newest;
            compact.row.physical_row=(view.ring.oldest+newest)%capacity;
            compact.row.filled_rows=view.actual[0];
            compact.row.capacity=capacity;
            compact.row.time_axis=history.coordinates[0];
            const auto time=view.coordinates.axes[0];
            if(!time.empty())compact.row.time_coordinate=time.subspan(newest*sizeof(double),sizeof(double));
    }
    std::optional<Status> process_history() noexcept {
        const auto appended=append_history(n,state,current,limits);
        if(appended.status!=Status::ok){
            if(appended.reject)return reject(appended.status);
            result=downstream_status=appended.status;return {};
        }
        if(!callbacks.history)return {};
        return deliver_history();
    }
    std::optional<Status> deliver_history() noexcept {
        NumericGatherOutput compact;
        const auto& history=std::get<NumericContract>(n.numeric_outputs[0]);
        if(history.shape.rank==Rank::Matrix){
            status=gather(n,state,state.numeric_frames[0],compact);
            if(status!=Status::ok)return reject(status);
        }else{
            compact_scalar_history(history,compact);
        }
        const auto capacity=state.numeric_outputs[0].actual[0];
        port_delivery.history({NumericHistoryEventKind::Row,
            endpoint(n,PortDirection::Output,0,state.numeric_frames[0],Status::ok),
            history,compact,std::uint64_t(state.progress),std::uint64_t(capacity),state.row_ordinal});
        return {};
    }
    const DataContract& declared_contract() const noexcept {
        const bool lane_input=(paired_processing(n.operation) ||
            n.operation==ProcessingOperation::WLEDEncoder) && n.endpoint_plan;
        if(lane_input)return n.endpoint_plan->inputs[selector_lane].contract;
        if(n.operation==ProcessingOperation::Source)return n.numeric_outputs[ingress_port];
        if(n.operation==ProcessingOperation::Mixer ||
           n.operation==ProcessingOperation::ChannelComparison)return n.numeric_outputs[0];
        return n.numeric_input;
    }
    void bind_contract() noexcept {
        auto* numeric=std::get_if<NumericView>(&current.payload);
        if(!numeric)return;
        if(n.operation!=ProcessingOperation::InputSelector &&
           !(n.operation==ProcessingOperation::Switch && n.endpoint_plan))
            if(const auto* physical=std::get_if<NumericContract>(&declared_contract()))numeric->contract=physical;
        if(n.operation==ProcessingOperation::Source && external_history && !current.stamp.available){
            numeric->actual[0]=history_input->shape.extents[0].maximum;
            numeric->ring={numeric->actual[0],state.source_histories[ingress_port].oldest,{}};
        }
    }
    void selector_continuity() noexcept {
        if(n.operation==ProcessingOperation::InputSelector&&!n.endpoint_plan){
            if(n.parent==absent){const auto& clock=std::get<NumericContract>(n.numeric_input).clock;
                current.stamp.available=!clock.domain.empty() && clock.sample_rate && clock.tick_seconds.numerator>0 && clock.tick_seconds.denominator;
                if(current.stamp.available)current.payload=zero_value(n.numeric_input,state.numeric_zero);
                else std::get<NumericView>(current.payload).storage={};
            }
            if(first || current.stamp.discontinuity ||
                current.stamp.producer_epoch!=state.numeric_stamp.producer_epoch || current.stamp.generation!=state.numeric_stamp.generation ||
                (current.stamp.available && !state.numeric_stamp.available))state.pending_discontinuity=true;
        }
    }
    void history_continuity() noexcept {
        if(n.operation!=ProcessingOperation::History)return;
        const auto& prior=state.numeric_stamp;
        const bool session=state.numeric_marker && (current.stamp.producer_epoch!=prior.producer_epoch || current.stamp.generation!=prior.generation);
        const bool selection=n.clock!=absent && runtime.nodes[n.clock].operation==ProcessingOperation::InputSelector && incoming.stamp.discontinuity;
        if(session || selection)clear_node_state(n,state);
    }
    void kernel_continuity() noexcept {
        history_continuity();
        // Do not assemble a window from samples spanning a selector switch,
        // source restart or unavailable interval. Retained History stays intact.
        if((n.node.kind==NodeKind::Window || n.node.kind==NodeKind::FrameBuffer || n.node.kind==NodeKind::FrameStride) && (current.stamp.discontinuity || !current.stamp.available ||
            (state.numeric_marker && !state.numeric_stamp.available && current.stamp.available))){
            state.progress=state.remainder=state.hop=0;
            if(n.node.kind==NodeKind::FrameBuffer)state.frames=state.oldest=0;
            std::fill(state.pcm.begin(),state.pcm.end(),0);
            std::fill(state.pcm16.begin(),state.pcm16.end(),0);
            if(n.node.kind==NodeKind::Window)clear_node_state(n,state);
            state.pending_discontinuity=true;
        }
        if(n.operation==ProcessingOperation::ArrayProduct && !current.stamp.available)
            std::get<PreparedOperationKernel>(state.kernel).invalidate_product_lane(selector_lane);
        if((n.operation==ProcessingOperation::MusicTransform || complex_processing(n.operation)) && !current.stamp.available)
            std::get<PreparedOperationKernel>(state.kernel).reset();
        resampler_continuity();
    }
    void resampler_continuity() noexcept {
        if(n.node.kind==NodeKind::PcmResampler){
            auto& resampler=std::get<ResamplerKernel>(state.kernel).operation();
            if(current.stamp.discontinuity || !current.stamp.available || !resampler.input_contiguous(current.stamp.timestamp_ticks) ||
               (state.numeric_marker && (current.stamp.producer_epoch!=state.numeric_stamp.producer_epoch ||
                current.stamp.generation!=state.numeric_stamp.generation || (!state.numeric_stamp.available && current.stamp.available)))){
                resampler.reset();state.pending_discontinuity=true;
            }
        }
    }

    void route_disconnected() noexcept {
        if(n.operation==ProcessingOperation::WLEDEncoder && selector_lane!=0)return;
        disconnected=n.parent==absent && n.numeric_clock_parent!=absent;
        if(!current.stamp.available) {
            if(auto* numeric=std::get_if<NumericView>(&current.payload))*numeric=without_numeric_payload(*numeric);
            else std::get<StructuredView>(current.payload).bytes={};
            return;
        }
        if(disconnected)use_disconnected_value();
        route_history_input();
    }
    void use_disconnected_value() noexcept {
        const auto* history=std::get_if<NumericView>(&current.payload);
        if(!history || !history->ring.capacity)current.payload=zero_value(n.numeric_input,state.numeric_zero);
    }
    void route_history_input() noexcept {
        if(!state.route_masks.empty() && std::get<NumericView>(current.payload).ring.capacity && (n.operation==ProcessingOperation::Sink || n.operation==ProcessingOperation::Reduce || n.operation==ProcessingOperation::Converter || matrix_processing(n.operation) || n.operation==ProcessingOperation::MatrixRow)){
            auto& value=std::get<NumericView>(current.payload);value=history_route(state,value,0,disconnected || (!n.node.enabled && !n.identity_bypass),first,
                history_producer(n.parent!=absent?n.parent:n.numeric_clock_parent),current.stamp);
        }
    }
    void retain_stamp() noexcept {
        // History owns continuity of its retained rows. Ancestor geometry can
        // restart without changing this History's contract/source clock. Real
        // source discontinuities clear its state and set pending_discontinuity.
        if(n.operation==ProcessingOperation::History)current.stamp.discontinuity=state.pending_discontinuity ||
            (n.clock!=absent && runtime.nodes[n.clock].operation==ProcessingOperation::InputSelector && incoming.stamp.discontinuity);
        if(state.pending_discontinuity && n.node.kind!=NodeKind::Window && n.node.kind!=NodeKind::FrameBuffer && n.node.kind!=NodeKind::PcmResampler){current.stamp.discontinuity=true;
            // An unavailable History marker does not append a row. Preserve the
            // boundary until the first retained row after recovery is emitted.
            if(n.operation!=ProcessingOperation::History || current.stamp.available)state.pending_discontinuity=false;}
        stamp_state(state,current.stamp);state.numeric_marker=true;
    }
    void silence_sink() noexcept {
        if(!current.stamp.available || n.node.enabled || (std::holds_alternative<NumericView>(current.payload) && std::get<NumericView>(current.payload).ring.capacity))return;

                auto silence=zero_value(n.numeric_input,state.numeric_zero);
                if(auto* numeric=std::get_if<NumericView>(&silence)){const auto& original=std::get<NumericView>(current.payload);
                    numeric->actual=original.actual;numeric->coordinates=original.coordinates;}
                else {auto& packet=std::get<StructuredView>(silence);packet.bytes=packet.bytes.first(std::get<StructuredView>(current.payload).bytes.size());}
                current.payload=silence;
                }
    void scalar_sink_row_info(const NumericView& source,NumericGatherOutput& compact) noexcept {
        const auto logical=source.actual[0]-1;
        compact.row.history=true;compact.row.silenced=std::get<NumericView>(compact.frame.payload).semantic_silence;
        compact.row.logical_row=logical;compact.row.physical_row=(source.ring.oldest+logical)%source.ring.capacity;
        compact.row.filled_rows=source.actual[0];compact.row.capacity=source.ring.capacity;
        compact.row.time_axis=source.contract->coordinates[0];
        const auto time=source.coordinates.axes[0];
        if(!time.empty())compact.row.time_coordinate=time.subspan(logical*sizeof(double),sizeof(double));
    }
    Status gather_sink_history(NumericGatherOutput& compact,NumericContract& contract) noexcept {
        if(n.gather)return gather(n,state,current,compact);
        const auto& source=std::get<NumericView>(current.payload);NumericView row;
        const auto status=history_row(source,source.actual[0]-1,row,contract,state.row_planes);
        if(status!=Status::ok)return status;
        compact.frame={current.stamp,row};scalar_sink_row_info(source,compact);
        return Status::ok;
    }
    Status deliver_sink_history(const NumericPortFrameView& ep) noexcept {
        if(!((n.gather || !state.row_planes.empty()) && callbacks.history && std::get<NumericView>(current.payload).ring.capacity))return Status::ok;
const auto& source=std::get<NumericView>(current.payload);const auto producer=history_producer(n.parent!=absent?n.parent:n.numeric_clock_parent);
                const auto ordinal=runtime.history_ordinal_for(producer);
                const auto filled=runtime.history_filled();
                const auto capacity=std::uint64_t(source.ring.capacity?source.ring.capacity:source.contract->shape.extents[0].maximum);
                auto event=!current.stamp.available?NumericHistoryEventKind::Unavailable:filled?NumericHistoryEventKind::Row:NumericHistoryEventKind::Empty;
                NumericGatherOutput compact;NumericContract row_contract;
                if(event==NumericHistoryEventKind::Row){const auto gathered=gather_sink_history(compact,row_contract);if(gathered!=Status::ok)return gathered;}
                port_delivery.history({event,ep,*source.contract,compact,filled,capacity,ordinal});
                    return Status::ok;
    }
    Status process_sink() noexcept {
        silence_sink();const auto event=endpoint(n,PortDirection::Input,0,current,current.stamp.available?Status::ok:Status::unavailable);
        if(callbacks.sink_input)port_delivery.sink(event);
        return deliver_sink_history(event);
    }
    void publish_lane(std::size_t lane,const DataFrameView& frame) noexcept {
        state.numeric_frames[lane]=frame;state.source_stamps[lane]=frame.stamp;state.source_stamps[lane].stream_id={};state.source_markers[lane]=true;emit(PortId(lane));
    }
    void forward_switch_output(std::size_t output,bool missing,const RouteProcessingParameters& parameters) noexcept {
        auto frame=current;
        frame.stamp.discontinuity=frame.stamp.discontinuity || !state.source_markers[output] || state.source_stamps[output].generation!=frame.stamp.generation || state.source_stamps[output].producer_epoch!=frame.stamp.producer_epoch;
        if(missing || !n.node.enabled || !parameters.open || output/parameters.channels_per_stream!=parameters.selected){
            auto zero=std::get<NumericView>(zero_value(n.numeric_outputs[output],state.numeric_outputs[output]));const auto& original=std::get<NumericView>(current.payload);
            zero.actual=original.actual;zero.coordinates=original.coordinates;frame.payload=zero;
        }
        publish_lane(output,frame);
    }
    void forward_switch_lane(std::size_t lane,bool missing) noexcept {
        const auto& parameters=std::get<RouteProcessingParameters>(runtime.graph.nodes[n.configured].parameters);
        for(std::size_t output=lane;output<n.numeric_outputs.size();output+=parameters.channels_per_stream)forward_switch_output(output,missing,parameters);
    }
    void silence_selector_lane(DataFrameView& frame,std::size_t lane) const noexcept {
        auto zero=std::get<NumericView>(zero_value(n.numeric_outputs[lane],state.numeric_outputs[lane]));const auto& original=std::get<NumericView>(current.payload);
        if(zero.contract->shape.rank==original.contract->shape.rank){zero.actual=original.actual;zero.coordinates=original.coordinates;}
        frame.payload=zero;
    }
    void forward_selector_lane(std::size_t lane,bool missing) noexcept {
        auto frame=current;const bool initial=!state.source_markers[lane];
        frame.stamp.discontinuity=frame.stamp.discontinuity || initial || state.source_stamps[lane].producer_epoch!=frame.stamp.producer_epoch || state.source_stamps[lane].generation!=frame.stamp.generation;
        if(missing || !n.node.enabled)silence_selector_lane(frame,lane);
        if(missing){const auto& clock=std::get<NumericContract>(n.numeric_outputs[lane]).clock;frame.stamp.available=!clock.domain.empty() && clock.sample_rate;}
        publish_lane(lane,frame);
    }
    void forward_missing_lanes(bool switched) noexcept {
        std::size_t anchor=0;while(anchor<n.endpoint_plan->inputs.size() && n.endpoint_plan->inputs[anchor].parent==absent)++anchor;
        if(selector_lane!=(anchor==n.endpoint_plan->inputs.size()?0:anchor))return;
        for(std::size_t lane=0;lane<n.endpoint_plan->inputs.size();++lane)if(lane!=selector_lane && n.endpoint_plan->inputs[lane].parent==absent){
            if(switched)forward_switch_lane(lane,true);else forward_selector_lane(lane,true);
        }
    }
    Status process_switch() noexcept {
        forward_switch_lane(selector_lane,n.endpoint_plan->inputs[selector_lane].parent==absent);forward_missing_lanes(true);return Status::ok;
    }
    Status process_selector_group() noexcept {
        forward_selector_lane(selector_lane,n.endpoint_plan->inputs[selector_lane].parent==absent);forward_missing_lanes(false);return Status::ok;
    }
    void mark_unavailable_history(PortId port,MutableNumericView& output) noexcept {
        if(n.operation==ProcessingOperation::Source && external_history) {
            const auto& history=state.source_histories[port];output.ring={output.actual[0],history.oldest,{}};output.actual[0]=history.frames;
        }else if(n.operation==ProcessingOperation::History || state.history_origin_valid){output.ring={output.actual[0],state.oldest,{}};output.actual[0]=state.frames;}
    }
    void initialize_marker(PortId port) noexcept {
        auto& frame=state.numeric_frames[port];frame.stamp=marker_stamp;frame.stamp.available=false;
        if(const auto* structured=std::get_if<StructuredContract>(&n.numeric_outputs[port])){frame.payload=StructuredView{structured,{}};return;}
        auto output=mutable_output(n,state,port);
        mark_unavailable_history(port,output);
        auto unavailable=output.view();if(n.operation==ProcessingOperation::History && port==0)select_filled_history(n,state,unavailable);
        frame.payload=without_numeric_payload(unavailable);
    }
    void initialize_markers() noexcept {
        marker_stamp=current.stamp;
        if(n.operation==ProcessingOperation::Source){initialize_marker(ingress_port);return;}
        if(n.node.kind==NodeKind::PcmResampler && !convert_rate_ticks(current.stamp.timestamp_ticks,std::get<NumericContract>(n.numeric_input).clock.sample_rate,std::get<NumericContract>(n.numeric_outputs[0]).clock.sample_rate,marker_stamp.timestamp_ticks)){
            marker_stamp.timestamp_ticks=0;marker_stamp.available=false;downstream_status=Status::overflow;result=Status::overflow;
        }
        for(std::size_t port=0;port<state.numeric_frames.size();++port)initialize_marker(PortId(port));
    }
    void retain_source_history() noexcept {
        if(n.operation!=ProcessingOperation::Source || !external_history || !current.stamp.available)return;
        auto& history=state.source_histories[ingress_port];
        const auto& value=std::get<NumericView>(state.numeric_frames[ingress_port].payload);
        history.row_ordinal=history_ordinal.value_or(0);history.frames=value.actual[0];
        history.progress=std::size_t(real_filled);history.oldest=value.ring.oldest;
    }
    Status publish_existing_history() noexcept {
        const auto port=n.operation==ProcessingOperation::Source?ingress_port:PortId{0};
        if(!((n.operation==ProcessingOperation::Source || (n.operation==ProcessingOperation::Converter && n.gather)) && !n.internal_conversion && callbacks.history))return Status::ok;
        const auto* numeric=std::get_if<NumericView>(&state.numeric_frames[port].payload);
        if(!numeric || !numeric->ring.capacity)return Status::ok;
        const auto filled=n.operation==ProcessingOperation::Source?state.source_histories[port].progress:state.progress;
        const auto ordinal=n.operation==ProcessingOperation::Source?state.source_histories[port].row_ordinal:state.row_ordinal;
        return publish_history_frame(port,state.numeric_frames[port],filled,ordinal);
    }
    Status publish_history_frame(PortId port,const DataFrameView& frame,std::uint64_t filled,std::uint64_t ordinal) noexcept {
        const auto& value=std::get<NumericView>(frame.payload);
        const auto event=!frame.stamp.available?NumericHistoryEventKind::Unavailable:filled?NumericHistoryEventKind::Row:NumericHistoryEventKind::Empty;
        NumericGatherOutput compact;NumericContract row_contract;
        if(event==NumericHistoryEventKind::Row){
            const auto status=n.operation==ProcessingOperation::Source?source_history_row(frame,compact,row_contract):gather(n,state,frame,compact);
            if(status!=Status::ok)return status;
        }
        port_delivery.history({event,endpoint(n,PortDirection::Output,port,frame,frame.stamp.available?Status::ok:Status::unavailable),*value.contract,compact,filled,std::uint64_t(value.ring.capacity),ordinal});
        return Status::ok;
    }
    Status source_history_row(const DataFrameView& frame,NumericGatherOutput& compact,NumericContract& contract) noexcept {
        const auto& source=std::get<NumericView>(frame.payload);NumericView row;
        const auto status=history_row(source,source.actual[0]-1,row,contract,state.row_planes);if(status!=Status::ok)return status;
        compact.frame={frame.stamp,row};scalar_sink_row_info(source,compact);
        if(!source.ring.silence_mask.empty()) {
            compact.row.mask_present=true;compact.row.selected_mask=source.ring.silence_mask.subspan(source.actual[0]-1,1);
        }
        return Status::ok;
    }
    Status finalize() noexcept {
        retain_source_history();const auto status=publish_existing_history();if(status!=Status::ok)return status;
        for(std::size_t port=0;port<state.numeric_frames.size();++port)if(n.operation!=ProcessingOperation::Source || port==ingress_port)emit(PortId(port));
        return Status::ok;
    }
    std::optional<Status> process_auxiliary() noexcept {
        switch(n.operation){
        case ProcessingOperation::InputSelector:return process_selector();
        case ProcessingOperation::Source:case ProcessingOperation::Gate:case ProcessingOperation::Switch:case ProcessingOperation::Splitter:return process_routing();
        case ProcessingOperation::Converter:return process_conversion();
        case ProcessingOperation::MusicTransform:return process_music();
        default:return process_output();
        }
    }
    std::optional<Status> process_output() noexcept {
        switch(n.operation){
        case ProcessingOperation::Transform:return process_transform();
        case ProcessingOperation::WLEDEncoder:return process_wled();
        case ProcessingOperation::Reduce:return process_reduction();
        case ProcessingOperation::History:return process_history();
        default:return {};
        }
    }
    std::optional<Status> process_spectrum_peak() noexcept {
        const auto executed=execute_spectrum_peak(n,state,current,limits);
        if(executed!=Status::ok)return reject(executed);
        return {};
    }

    std::optional<Status> process_values() noexcept {
        switch(n.operation){
        case ProcessingOperation::MatrixRow:return process_matrix_row();
        case ProcessingOperation::ArrayFill:return process_array_fill();
        case ProcessingOperation::Metadata:return process_metadata();
        case ProcessingOperation::Extract:return process_extract();
        case ProcessingOperation::SpectrumPeak:return process_spectrum_peak();
        default:return process_auxiliary();
        }
    }
    std::optional<Status> process_available() noexcept {
        if(n.identity_bypass && !((n.operation==ProcessingOperation::MatrixCenter || n.operation==ProcessingOperation::MatrixWindowFunction) && std::get<NumericView>(current.payload).ring.capacity))return process_bypass();
        if(n.operation==ProcessingOperation::Mixer || n.operation==ProcessingOperation::ChannelComparison)return process_mixture();
        if(paired_processing(n.operation))return process_paired();
        if(matrix_processing(n.operation))return process_matrix();
        return process_values();
    }
    std::optional<Status> process_operation() noexcept {
        if(n.operation==ProcessingOperation::WLEDEncoder)return process_wled();
        if(n.operation==ProcessingOperation::NumericExtension)return process_extension();
        if(!current.stamp.available)return process_unavailable();
        return process_available();
    }
    void prepare_current() noexcept {
        bind_contract();selector_continuity();kernel_continuity();route_disconnected();retain_stamp();
    }
    Status dispatch_prepared() noexcept {
        if(n.operation==ProcessingOperation::Sink)return process_sink();
        if(n.operation==ProcessingOperation::Switch && n.endpoint_plan)return process_switch();
        if(n.operation==ProcessingOperation::InputSelector && n.endpoint_plan)return process_selector_group();
        initialize_markers();
        if(const auto completed=process_operation())return *completed;
        return finalize();
    }
public:
    NodeRun(RuntimeDispatch& execution,std::size_t node,const DataFrameView& frame,Status input_status,std::size_t lane,State* publication=nullptr) noexcept
        :runtime(execution),i(node),n(runtime.nodes[i]),state(publication?*publication:runtime.states[i]),profile(runtime.profile),limits(profile.admission.frame),callbacks(runtime.callbacks),delivery(runtime.delivery),result(runtime.result),ingress_port(runtime.ingress_port),history_input(runtime.history_input),external_history(runtime.external_history),history_ordinal(runtime.history_ordinal),real_filled(runtime.real_filled),incoming(frame),selector_lane(lane),first(!state.numeric_marker),current(incoming),downstream_status(input_status),port_delivery(profile,{},callbacks,child_time){}
    Status process_scalar_sink() noexcept {
        deliver_scalar_input(n,n.endpoint_plan->inputs[selector_lane],incoming);
        return runtime.result;
    }
    Status process_streaming_observation() noexcept {
        if(downstream_status!=Status::ok){++state.stats.errors;result=downstream_status;return downstream_status;}
        const auto executed=execute_music(n,state,incoming,limits);
        if(executed!=Status::ok){++state.stats.errors;result=executed;}
        return executed;
    }
    Status process() noexcept {
        // Auxiliary factors cannot change or invalidate an identity bypass.
        if(n.operation==ProcessingOperation::ArrayProduct && !n.node.enabled && selector_lane!=n.product_frame_input)return Status::ok;
        ExecutionMeasurement measurement{state.stats,profile,runtime.graph.execution_interval,child_time,state.pending_self_nanoseconds,n.node.id,incoming.stamp};
        state.pending_self_nanoseconds=0;state.stats.node=n.node.id;++state.stats.calls;
        if(corrected_streaming(state) && (!runtime.task || runtime.task->streaming_control==StreamingControlDisposition::None)){
            if(!runtime.task){++state.stats.errors;result=Status::invalid_argument;return result;}
            return process_streaming_observation();
        }
        prepare_current();
        return dispatch_prepared();
    }
};
bool valid_source_ingress(std::span<const PlanNode> nodes,std::size_t source_index,
                          PortId port) noexcept {
    if(source_index==absent)return false;
    const auto& source=nodes[source_index];
    if(source.operation!=ProcessingOperation::Source &&
       source.operation!=ProcessingOperation::Mixer)return false;
    return port<source.numeric_outputs.size();
}

void advance_source_watermark(State& source,const FrameStamp& stamp) noexcept {
    source.numeric_marker=true;
    stamp_state(source,stamp);
    source.last_sequence=std::max(source.last_sequence,stamp.sequence);
}

}
bool GraphExecutor::source_retry_ready(NodeId ingress,PortId port,const graph_core::frames::Stamp& stamp) const noexcept {
    return source_retry_state(ingress,port,stamp)==SourceRetryState::Ready;
}
SourceRetryState GraphExecutor::source_retry_state(NodeId ingress,PortId port,const graph_core::frames::Stamp& stamp) const noexcept {
    return source_retry_state(ingress,port,stamp,nullptr);
}
SourceRetryState GraphExecutor::source_retry_state(NodeId ingress,PortId port,const graph_core::frames::Stamp& stamp,
    SourceResultWitness* witness) const noexcept {
    if(!running_ || !plan_ || !context_)return SourceRetryState::Inactive;
    return plan_->source_retry_state(ingress,port,graph_core::frames::detail::wire_stamp(stamp),*context_,witness);
}
SourceRetryState PreparedGraph::source_retry_state(NodeId ingress,PortId port,const FrameStamp& stamp,
    const RuntimeContext& context,SourceResultWitness* witness) const noexcept {
    if(!impl_ || !context.impl_ || context.impl_->plan!=this || !context.impl_->tasks)return SourceRetryState::Inactive;
    const auto& nodes=impl_->nodes;
    const auto source=index(nodes,ingress);
    if(!valid_source_ingress(nodes,source,port))return SourceRetryState::InvalidSource;
    const auto& tasks=*context.impl_->tasks;
    const auto state=tasks.source_retry_state(source,port,stamp);
    if(witness && state==SourceRetryState::TaskCredit)*witness=tasks.source_result_witness(source);
    return state;
}
std::optional<SourceResultWitness> GraphExecutor::result_witness(NodeId node) const noexcept {
    if(!running_ || !plan_ || !context_ || !context_->impl_->tasks)return std::nullopt;
    const auto& nodes=plan_->impl_->nodes;
    const auto selected=index(nodes,node);
    if(selected>=nodes.size())return std::nullopt;
    return context_->impl_->tasks->source_result_witness(selected);
}
Status PreparedGraph::process_numeric_impl(NodeId ingress,const DataFrameView& supplied,RuntimeContext& c,DeliveryStamp delivery,NumericRuntimeCallbacks callbacks,
    const OwnedDataFrame* owned,std::optional<std::uint64_t> history_ordinal,std::shared_ptr<const void> retention_owner,std::optional<std::uint64_t> history_filled_count,PortId ingress_port,bool report_terminal,IngressDelivery ingress_delivery) const noexcept {
    auto input=supplied; // Stamp may acquire a detected packet discontinuity; payload stays borrowed.
    if(!impl_ || !impl_->numeric_graph || !c.impl_ || c.impl_->plan!=this)return Status::invalid_argument;
    const auto source_index=index(impl_->nodes,ingress);
    if(!valid_source_ingress(impl_->nodes,source_index,ingress_port))return Status::invalid_argument;
    return process_numeric_source(source_index,input,c,delivery,callbacks,owned,history_ordinal,retention_owner,history_filled_count,ingress_port,report_terminal,ingress_delivery);
}
Status PreparedGraph::process_numeric_source(std::size_t source_index,DataFrameView& input,RuntimeContext& c,
    DeliveryStamp delivery,NumericRuntimeCallbacks callbacks,const OwnedDataFrame* owned,
    std::optional<std::uint64_t> history_ordinal,std::shared_ptr<const void>& retention_owner,
    std::optional<std::uint64_t> history_filled_count,PortId ingress_port,bool report_terminal,IngressDelivery ingress_delivery) const noexcept {
    if(!c.impl_->tasks)return Status::invalid_argument;
    if(c.impl_->mutation_revision==UINT64_MAX)return Status::exhausted;
    const auto accepted=c.impl_->tasks->accept(source_index,ingress_port,input,delivery,owned,history_ordinal,retention_owner,history_filled_count,ingress_delivery);
    if(accepted==Status::ok)++c.impl_->mutation_revision;
    if(accepted!=Status::ok || impl_->numeric_profile.ready_task_executor)return accepted;
    const auto completed=c.impl_->tasks->drain_inline(delivery,callbacks,&input);
    return report_terminal?completed:accepted;
}
Status PreparedGraph::commit_ready_tasks(RuntimeContext& context,DeliveryStamp delivery,NumericRuntimeCallbacks callbacks) const noexcept {
    if(!context.impl_ || context.impl_->plan!=this || !context.impl_->tasks)return Status::invalid_argument;
    return context.impl_->tasks->commit(delivery,callbacks);
}
Status PreparedGraph::process_numeric_owned_ports(NodeId ingress,const OwnedDataFrame& owned,RuntimeContext& context,DeliveryStamp delivery,NumericRuntimeCallbacks callbacks,
    std::optional<std::uint64_t> history_ordinal,std::shared_ptr<const void> retention_owner,std::optional<std::uint64_t> history_filled_count) const noexcept {
    return process_numeric_owned_ports(ingress,0,owned,context,delivery,callbacks,history_ordinal,std::move(retention_owner),history_filled_count);
}
Status PreparedGraph::process_numeric_owned_ports(NodeId ingress,PortId port,const OwnedDataFrame& owned,RuntimeContext& context,DeliveryStamp delivery,NumericRuntimeCallbacks callbacks,
    std::optional<std::uint64_t> history_ordinal,std::shared_ptr<const void> retention_owner,std::optional<std::uint64_t> history_filled_count) const noexcept {
    if(!owned || !context.impl_ || context.impl_->plan!=this)return Status::invalid_argument;
    const auto at=index(impl_->nodes,ingress);if(at==absent || impl_->nodes[at].operation!=ProcessingOperation::Source)return Status::invalid_argument;
    return process_numeric_impl(ingress,owned.view(),context,delivery,callbacks,&owned,history_ordinal,std::move(retention_owner),history_filled_count,port);
}

namespace detail {
namespace {
Status publish_source_frame(GraphTask& task,std::size_t source,const DataFrameView& input,const NumericContract* history_input,
    bool external_history,std::optional<std::uint64_t> ordinal,std::uint64_t filled) noexcept {
    auto& state=task.states[source];
    advance_source_watermark(state,input.stamp);
    auto& local=state.source_histories[task.ingress_port].local_stamp.emplace(input.stamp);
    local.stream_id={};
    RuntimeDispatch dispatch{task.nodes,task.states,*task.graph,task.profile,task.delivery,
        task.collectors(),input,source,task.ingress_port,history_input,external_history,ordinal,filled};
    dispatch.task=&task;
    const auto status=NodeRun(dispatch,source,input,Status::ok,0).process();
    return status!=Status::ok?status:dispatch.result!=Status::ok?dispatch.result:task.status;
}
}
Status execute_graph_source(GraphTask& task,std::size_t source,const DataFrameView& supplied) noexcept {
    auto input=supplied;const bool external=source==task.node && bool(task.owned);
    const auto& history=task.states[source].source_histories[task.ingress_port];
    if(task.mode==GraphTaskMode::Missing && history.history_origin_valid)
        return publish_source_frame(task,source,input,std::get_if<NumericContract>(&task.nodes[source].numeric_outputs[task.ingress_port]),
            true,history.row_ordinal,history.progress);
    auto retention=external?task.retention:std::shared_ptr<const void>{};
    IngressAcceptance acceptance{task.nodes,task.states,source,task.ingress_port,input,task.profile.admission.frame,
        external?&task.owned:nullptr,external?task.history_ordinal:std::optional<std::uint64_t>{},retention,
        external?task.history_filled:std::optional<std::uint64_t>{}};
    {const auto accepted=acceptance.accept();if(accepted!=Status::ok)return accepted;}
    auto& state=task.states[source];
    state.source_stamps[task.ingress_port]=input.stamp;state.source_stamps[task.ingress_port].stream_id={};
    state.source_markers[task.ingress_port]=true;
    return publish_source_frame(task,source,input,acceptance.history_input,acceptance.external_history,
        external?task.history_ordinal:std::optional<std::uint64_t>{},acceptance.real_filled);
}
namespace {
Status reset_graph_task(GraphTask& task) noexcept {
    if(task.nodes[task.node].operation==ProcessingOperation::Source)clear_source_port_state(task.nodes[task.node],task.states[task.node],task.ingress_port);
    else clear_node_state(task.nodes[task.node],task.states[task.node]);
    if(task.reset_mode==GraphTaskMode::Clock)for(const auto target:task.clock_targets)
        if(target!=task.node)clear_node_state(task.nodes[target],task.states[target]);
    return Status::ok;
}
Status execute_mixer_task(GraphTask& task,RuntimeDispatch& dispatch) noexcept {
    std::uint64_t elapsed=0;
    MixerDelivery delivery{&dispatch,[](void* raw,const DataFrameView& frame,Status status) {
        auto& run=*static_cast<RuntimeDispatch*>(raw);
        return NodeRun(run,run.task->node,frame,status,0).process();
    },elapsed};
    return accept_mixer_contribution(task.nodes[task.node],task.states[task.node],task.lane,task.input,*task.graph,task.profile,delivery);
}
Status execute_node_task(GraphTask& task) noexcept {
    RuntimeDispatch dispatch{task.nodes,task.states,*task.graph,task.profile,task.delivery,
        task.collectors(),task.input,task.source,task.ingress_port,nullptr,false,{},0};
    dispatch.task=&task;Status result=Status::ok;
    if(task.mode==GraphTaskMode::ScalarSink)result=NodeRun(dispatch,task.node,task.input,task.input_status,task.lane,task.working_state).process_scalar_sink();
    else if(task.mode==GraphTaskMode::Mixer)result=execute_mixer_task(task,dispatch);
    else result=NodeRun(dispatch,task.node,task.input,task.input_status,task.lane,task.working_state).process();
    if(result==Status::ok)result=dispatch.result;
    if(result==Status::ok)result=task.status;
    return result;
}
TaskResult task_result(const GraphTask& task,Status status) noexcept {
    return {status!=Status::ok?TaskTerminal::Failed:task.output_count?TaskTerminal::Succeeded:TaskTerminal::NoResult,status};
}
}
TaskResult execute_graph_task(GraphTask& task) noexcept {
    if(task.working_state) {task.stats_before=task.working_state->stats;task.working_state->pending_discontinuity=false;}
    if(task.mode==GraphTaskMode::Reset)return {TaskTerminal::NoResult,reset_graph_task(task)};
    if(task.mode==GraphTaskMode::Missing)return task_result(task,execute_graph_missing(task));
    if(task.mode==GraphTaskMode::Clock)return task_result(task,execute_graph_clock(task));
    if(task.nodes[task.node].operation==ProcessingOperation::Source)return task_result(task,execute_graph_source(task,task.node,task.input));
    return task_result(task,execute_node_task(task));
}
}

} // namespace dataflow_runtime
