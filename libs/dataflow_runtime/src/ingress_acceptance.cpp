#include "ingress_acceptance.h"
#include "frame_access.h"
#include "preparation_support.h"
#include <wled_protocol/wled_packet.h>
#include <algorithm>
namespace dataflow_runtime::detail {
namespace {
std::size_t advance_cursor(std::size_t cursor,std::uint64_t count,std::size_t capacity) noexcept {
    const auto offset=std::size_t(count%capacity);
    const auto remaining=capacity-cursor;
    return offset>=remaining?offset-remaining:cursor+offset;
}
Status check_history_cursor(const IngressHistoryProgress& prior,IngressHistoryProgress& current,std::uint64_t delta) noexcept {
    if(!prior.cursor_known)return Status::ok;
    const auto expected_cursor=advance_cursor(prior.write_cursor,delta,current.capacity);
    if(current.cursor_known && current.write_cursor!=expected_cursor)return Status::incompatible_contract;
    current.write_cursor=expected_cursor;current.cursor_known=true;return Status::ok;
}
Status check_history_continuity(const IngressHistoryProgress& prior,IngressHistoryProgress& current) noexcept {
    if(!prior.known)return Status::ok;
    if(current.ordinal<prior.ordinal)return Status::invalid_argument;
    if(prior.capacity!=current.capacity || prior.filled>prior.capacity)return Status::incompatible_contract;
    const auto delta=current.ordinal-prior.ordinal;
    const auto expected_filled=prior.filled+std::min<std::uint64_t>(delta,prior.capacity-prior.filled);
    if(current.filled!=expected_filled)return Status::incompatible_contract;
    return check_history_cursor(prior,current,delta);
}
Status capture_history_cursor(const NumericView& view,IngressHistoryProgress& current) noexcept {
    if(view.ring.oldest>=current.capacity || (view.actual[0]!=current.capacity && view.actual[0]!=current.filled))
        return Status::incompatible_contract;
    current.write_cursor=advance_cursor(view.ring.oldest,view.actual[0],current.capacity);
    return Status::ok;
}
}
Status capture_ingress_history_progress(const DataFrameView& input,std::uint64_t ordinal,std::optional<std::uint64_t> filled,
    const IngressHistoryProgress& prior,IngressHistoryProgress& out) noexcept {
    const auto& view=std::get<NumericView>(input.payload);
    const bool available=input.stamp.available;
    const auto capacity=available?view.ring.capacity:std::size_t(view.contract->shape.extents[0].maximum);
    if(!capacity)return Status::invalid_argument;
    IngressHistoryProgress current{ordinal,filled.value_or(available?view.actual[0]:prior.filled),capacity,0,true,available};
    if(current.filled>capacity || current.filled>ordinal)return Status::invalid_argument;
    if(available && capture_history_cursor(view,current)!=Status::ok)return Status::incompatible_contract;
    const auto status=check_history_continuity(prior,current);
    if(status==Status::ok)out=current;
    return status;
}
IngressAcceptance::IngressAcceptance(std::span<const PlanNode> plan,std::span<State> state,std::size_t source,PortId port,DataFrameView& frame,const FrameLimits& bounds,const OwnedDataFrame* owner,std::optional<std::uint64_t> ordinal,std::shared_ptr<const void>& retention,std::optional<std::uint64_t> filled) noexcept
    :nodes(plan),states(state),source_index(source),ingress_port(port),input(frame),limits(bounds),owned(owner),history_ordinal(ordinal),retention_owner(retention),history_filled_count(filled),source_node(nodes[source]),source_state(states[source]),source_history(source_state.source_histories[port]){}
Status IngressAcceptance::declare_history() noexcept {
    history_input=std::get_if<NumericContract>(&*actual);
    external_history=history_input && (std::get<NumericView>(input.payload).ring.capacity!=0 || (history_ordinal && (history_input->shape.rank==Rank::Matrix || history_input->semantic==Semantic::History)));
    if(!external_history)return Status::ok;
    if(!owned || !retention_owner || !history_ordinal || (input.stamp.available && !std::get<NumericView>(input.payload).ring.capacity))return Status::invalid_argument;
    const auto& old=source_state.source_stamps[ingress_port];
    const bool same=source_state.source_markers[ingress_port] && !input.stamp.discontinuity &&
        old.producer_epoch==input.stamp.producer_epoch && old.generation==input.stamp.generation &&
        old.epoch==input.stamp.epoch && old.graph_revision==input.stamp.graph_revision;
    const auto status=capture_ingress_history_progress(input,*history_ordinal,history_filled_count,
        same?source_history.provider:IngressHistoryProgress{},provider_progress);
    real_filled=provider_progress.filled;return status;
}
Status validate_ingress_payload(const DataFrameView& input,const FrameLimits& limits) noexcept {
    const auto status=validate_view(input,limits);if(status!=Status::ok && status!=Status::unavailable)return status;
    if(!input.stamp.available)return Status::ok;
    if(const auto* value=std::get_if<NumericView>(&input.payload))return validate_values(*value,ValueDomain::AnyIeee,limits);
    const auto& structured=std::get<StructuredView>(input.payload);
    if(packet_contract(*structured.contract) && wled_protocol::validate_packet({reinterpret_cast<const std::uint8_t*>(structured.bytes.data()),structured.bytes.size()},{0,wled_protocol::packet_size})!=wled_protocol::Status::Ok)return Status::invalid_argument;
    return Status::ok;
}
Status IngressAcceptance::validate_payload() const noexcept {return validate_ingress_payload(input,limits);}
Status IngressAcceptance::validate_input() noexcept {
    actual=std::visit([](const auto& value)->std::optional<DataContract>{return value.contract?std::optional<DataContract>{*value.contract}:std::nullopt;},input.payload);
    if(!actual || !same_physical_contract(*actual,source_node.numeric_outputs[ingress_port]))return Status::incompatible_contract;
    {const auto status=declare_history();if(status!=Status::ok)return status;}
    {const auto status=validate_payload();if(status!=Status::ok)return status;}
    if(history_input && history_input->shape.rank==Rank::Vector && history_input->shape.axes[0]==Axis::Sample && input.stamp.available && input.stamp.has_sample_interval && input.stamp.sample_count!=std::get<NumericView>(input.payload).actual[0])return Status::incompatible_contract;
    return Status::ok;
}
void IngressAcceptance::detect_packet_gap(const FrameStamp& old) noexcept {
    if(!history_input || history_input->shape.rank!=Rank::Vector || history_input->shape.axes[0]!=Axis::Sample || !input.stamp.available || !old.available || !input.stamp.has_sample_interval || !old.has_sample_interval || input.stamp.producer_epoch!=old.producer_epoch || input.stamp.generation!=old.generation)return;

            if(old.sample_count>std::uint64_t(INT64_MAX) || old.sample_begin>INT64_MAX-std::int64_t(old.sample_count) ||
               input.stamp.sample_begin!=old.sample_begin+std::int64_t(old.sample_count))input.stamp.discontinuity=true;

}
Status IngressAcceptance::validate_marker(const FrameStamp& old) const noexcept {
        if(input.stamp.producer_epoch==old.producer_epoch && (input.stamp.generation<old.generation ||
            (input.stamp.generation==old.generation && (input.stamp.available || input.stamp.sequence) && input.stamp.sequence<=old.sequence)))return Status::would_block;
        for(std::size_t i=0;i<source_history.retired_count;++i)if(source_history.retired[i]==input.stamp.producer_epoch)return Status::would_block;
    return Status::ok;
}
bool IngressAcceptance::belongs_to_lane(std::size_t branch) const noexcept {
    while(nodes[branch].parent!=absent && nodes[branch].parent!=source_index)branch=nodes[branch].parent;
    return nodes[branch].parent!=source_index || nodes[branch].parent_port==ingress_port;
}
void IngressAcceptance::reset_descendant(std::size_t index) noexcept {
    // A source boundary invalidates retained rows. Compatible graph edits use
    // the separate preparation continuity path and preserve their histories.
    // Fourier joins fence a retained opposite plane by interval and epoch.
    if(paired_processing(nodes[index].operation))states[index].pending_discontinuity=true;
    else {
        clear_node_state(nodes[index],states[index]);
        if(nodes[index].operation==ProcessingOperation::History)stamp_state(states[index],empty_history_stamp(input.stamp));
    }
}
bool IngressAcceptance::history_source(std::size_t branch) const noexcept {
    if(nodes[branch].operation!=ProcessingOperation::History)return false;
    while(nodes[branch].parent!=absent && nodes[branch].parent!=source_index)branch=nodes[branch].parent;
    return nodes[branch].parent==source_index && nodes[branch].parent_port==ingress_port;
}
void IngressAcceptance::retire_epoch(std::uint64_t epoch) noexcept {
    if(input.stamp.producer_epoch==epoch)return;
    if(std::find(source_history.retired.begin(),source_history.retired.begin()+source_history.retired_count,epoch)!=source_history.retired.begin()+source_history.retired_count)return;
    source_history.retired[source_history.retired_next]=epoch;
    source_history.retired_next=(source_history.retired_next+1)%source_history.retired.size();
    source_history.retired_count=std::min(source_history.retired_count+1,source_history.retired.size());
}
bool IngressAcceptance::reset_history_on_gap() const noexcept {
    return source_node.node.kind==domain::NodeKind::AudioSource &&
        history_input && history_input->shape.rank==Rank::Vector &&
        history_input->shape.axes[0]==Axis::Sample && input.stamp.has_sample_interval;
}
void IngressAcceptance::reset_descendants(const FrameStamp& old) noexcept {
    const bool new_session=input.stamp.producer_epoch!=old.producer_epoch || input.stamp.generation!=old.generation;
    if(!new_session && !input.stamp.discontinuity)return;
    const bool reset_history=new_session || reset_history_on_gap();
    // A network delivery gap resets in-flight transforms. Completed remote
    // history still belongs to the same provider until its session changes.
    for(std::size_t index=0;index<nodes.size();++index){
        // A source is its own clock, but its ingress lanes own separate state.
        if(index==source_index)continue;
        if(!((nodes[index].clock==source_index && belongs_to_lane(index)) || history_source(index)))continue;
        if(!reset_history && nodes[index].operation==ProcessingOperation::History)states[index].pending_discontinuity=true;
        else reset_descendant(index);
    }
}
Status IngressAcceptance::retain_external_history() noexcept {
    if(external_history){
        source_history.history_origin_valid=true;
        source_history.provider=provider_progress;
        source_history.progress=std::size_t(real_filled);source_history.row_ordinal=*history_ordinal;
        auto previous_owner=source_history.ingress_owner;source_history.ingress_owner=std::move(retention_owner);source_history.owned_ingress=*owned;
    }
    return Status::ok;
}
Status IngressAcceptance::retain_history() noexcept {
    const auto retained=retain_external_history();if(retained!=Status::ok)return retained;
    if(!external_history && input.stamp.available && history_input && (history_input->shape.rank==Rank::Matrix || history_input->semantic==Semantic::History)){
        source_history.clear();
    }
    return Status::ok;
}
std::optional<FrameStamp> IngressAcceptance::last_local_stamp() const noexcept {
    return source_history.local_stamp;
}
void IngressAcceptance::initialize_history_lineage() noexcept {
    for(std::size_t index=0;index<nodes.size();++index)
        if(history_source(index) && !states[index].numeric_marker && !states[index].progress)stamp_state(states[index],empty_history_stamp(input.stamp));
}

Status IngressAcceptance::establish_session() noexcept {
    const auto local=last_local_stamp();
    if(local)detect_packet_gap(*local);
    else if(source_state.source_markers[ingress_port])detect_packet_gap(source_state.source_stamps[ingress_port]);
    if(source_state.source_markers[ingress_port])return resume_session();
    if(local)reset_descendants(*local);
    initialize_history_lineage();
    return Status::ok;
}

Status IngressAcceptance::resume_session() noexcept {
    const auto& old=source_state.source_stamps[ingress_port];
    {const auto status=validate_marker(old);if(status!=Status::ok)return status;}
    reset_descendants(old);retire_epoch(old.producer_epoch);
    if(input.stamp.producer_epoch!=old.producer_epoch || input.stamp.generation!=old.generation) {
        clear_source_port_state(source_node,source_state,ingress_port);
        input.stamp.discontinuity=true;
    }
    return Status::ok;
}

Status IngressAcceptance::accept() noexcept {
    {const auto status=validate_input();if(status!=Status::ok)return status;}
    {const auto status=establish_session();if(status!=Status::ok)return status;}
    return retain_history();
}
}
