#include "history_publication.h"
#include <optional>

namespace dataflow_runtime::detail {
namespace {
const NumericContract* endpoint_contract(const PlanNode& node,PortId port) noexcept {
    if(node.operation!=ProcessingOperation::Sink)
        return port<node.numeric_outputs.size()?std::get_if<NumericContract>(&node.numeric_outputs[port]):nullptr;
    if(!node.scalar_view())return port==0?std::get_if<NumericContract>(&node.numeric_input):nullptr;
    for(const auto& input:node.endpoint_plan->inputs)if(input.port==port)return std::get_if<NumericContract>(&input.contract);
    return nullptr;
}
bool history_contract(const NumericContract& contract) noexcept {
    return contract.semantic==Semantic::History || contract.shape.rank==Rank::Matrix;
}
bool slice(std::span<const std::byte> source,std::size_t offset,std::size_t size,std::span<const std::byte>& output) noexcept {
    if(offset>source.size() || size>source.size()-offset)return false;
    output=source.subspan(offset,size);return true;
}
std::optional<NumericView> source_view(const State& state,PortId port) noexcept {
    if(port>=state.source_histories.size() || !state.source_histories[port].owned_ingress)return {};
    const auto frame=state.source_histories[port].owned_ingress.view();
    const auto* value=std::get_if<NumericView>(&frame.payload);
    return value?std::optional<NumericView>(*value):std::nullopt;
}
class OwnerViews {
    // Content origin is deliberately independent of the owners of the bytes.
    std::span<const PlanNode> nodes;
    std::span<const State> states;
    std::size_t owner(PortIdentity endpoint,std::uint64_t generation,std::uint64_t version) const noexcept {
        const auto at=index(nodes,endpoint.node);
        if(at==absent || at>=states.size() || history_port_slot(nodes[at],endpoint.port)==absent)return absent;
        return history_owner_generation(nodes[at],states[at],endpoint.port)==generation &&
            history_owner_version(nodes[at],states[at],endpoint.port)==version?at:absent;
    }
public:
    OwnerViews(std::span<const PlanNode> plan,std::span<const State> context) noexcept:nodes(plan),states(context){}
    bool storage(const HistoryPublication& publication,NumericView& output) const noexcept {
        const auto at=owner(publication.storage,publication.storage_generation,publication.storage_version);
        if(at==absent)return false;
        const auto port=publication.storage.port;const auto& state=states[at];
        if(nodes[at].operation==ProcessingOperation::Source && publication.source_storage){
            const auto value=source_view(state,port);
            return value && slice(value->storage,publication.storage_offset,publication.storage_size,output.storage);
        }
        return port<state.numeric_outputs.size() &&
            slice(state.numeric_outputs[port].storage(),publication.storage_offset,publication.storage_size,output.storage);
    }
    bool coordinates(const HistoryPublication& publication,std::size_t axis,NumericView& output) const noexcept {
        if(!publication.coordinate_sizes[axis])return true;
        const auto endpoint=publication.coordinates[axis];
        const auto at=owner(endpoint,publication.coordinate_generations[axis],publication.coordinate_versions[axis]);
        if(at==absent)return false;
        const auto& state=states[at];
        if(nodes[at].operation==ProcessingOperation::Source){
            const auto value=source_view(state,endpoint.port);
            return value && slice(value->coordinates.axes[axis],publication.coordinate_offsets[axis],publication.coordinate_sizes[axis],output.coordinates.axes[axis]);
        }
        return endpoint.port<state.numeric_outputs.size() && slice(state.numeric_outputs[endpoint.port].coordinates[axis],
            publication.coordinate_offsets[axis],publication.coordinate_sizes[axis],output.coordinates.axes[axis]);
    }
    bool mask(const HistoryPublication& publication,NumericView& output) const noexcept {
        if(!publication.mask_size)return true;
        const auto at=owner(publication.mask,publication.mask_generation,publication.mask_version);
        if(at==absent)return false;
        const auto& state=states[at];
        if(publication.source_mask){
            const auto value=source_view(state,publication.mask.port);
            return value && slice(value->ring.silence_mask,publication.mask_offset,publication.mask_size,output.ring.silence_mask);
        }
        const auto slot=history_port_slot(nodes[at],publication.mask.port);
        return slot<state.route_masks.size() && slice(state.route_masks[slot],publication.mask_offset,publication.mask_size,output.ring.silence_mask);
    }
};
void discard_borrowed_payload(NumericView& view) noexcept {
    view.storage={};view.planes={};view.coordinates={};view.ring.silence_mask={};
}
class PublicationQuery {
    const State& state;
    const std::size_t slot;
    const NumericContract& contract;
    const HistoryPublication& publication;
    const OwnerViews owners;
    bool metadata(FrameStamp& stamp,NumericView& value) const noexcept {
        if(slot>=state.history_streams.size() || slot>=state.history_stream_sizes.size() || slot>=state.history_planes.size())return false;
        const auto size=state.history_stream_sizes[slot];
        if(size>state.history_streams[slot].size() || publication.plane_count>state.history_planes[slot].size())return false;
        stamp.stream_id={state.history_streams[slot].data(),size};
        value.planes=std::span<const PlaneLayout>(state.history_planes[slot]).first(publication.plane_count);return true;
    }
public:
    PublicationQuery(std::span<const PlanNode> nodes,std::span<const State> states,std::size_t at,
        const NumericContract& declared,std::size_t endpoint_slot) noexcept
        :state(states[at]),slot(endpoint_slot),contract(declared),
         publication(state.history_sources[slot]),owners(nodes,states){}
    Status read(DataFrameView& output,std::uint64_t* filled,std::uint64_t* ordinal) const noexcept {
        if(filled)*filled=publication.filled;
        if(ordinal)*ordinal=publication.row_ordinal;
        auto stamp=publication.stamp;
        NumericView view{&contract,{}, {},publication.actual,{publication.capacity,publication.oldest,{}},{},publication.semantic_silence};
        const bool fresh=metadata(stamp,view) && owners.storage(publication,view) &&
            owners.coordinates(publication,0,view) && owners.coordinates(publication,1,view) && owners.mask(publication,view);
        if(!fresh || !stamp.available){stamp.available=false;discard_borrowed_payload(view);}
        output={stamp,view};return stamp.available?Status::ok:Status::unavailable;
    }
};
bool empty_forwarder(const PlanNode& node) noexcept {
    return node.operation==ProcessingOperation::Sink || node.operation==ProcessingOperation::Gate ||
        node.operation==ProcessingOperation::Switch || node.operation==ProcessingOperation::Splitter ||
        node.operation==ProcessingOperation::InputSelector ||
        (node.operation==ProcessingOperation::Converter && node.identity_bypass);
}
struct EmptyParent {std::size_t node=absent;PortId port=0;};
EmptyParent empty_parent(const PlanNode& node,PortId port) noexcept {
    if(!empty_forwarder(node))return {};
    if(!node.endpoint_plan || (node.operation==ProcessingOperation::Sink && !node.scalar_view()))return {node.parent,node.parent_port};
    EmptyParent result;std::size_t found=0;
    for(const auto& input:node.endpoint_plan->inputs){
        if(input.parent==absent || (node.operation==ProcessingOperation::Sink && input.port!=port))continue;
        result={input.parent,input.parent_port};++found;
    }
    return found==1?result:EmptyParent{};
}
std::optional<Status> direct_empty_history(const PlanNode& node,const State& state,PortId port,const NumericContract& requested,
    DataFrameView& output,std::uint64_t* filled,std::uint64_t* ordinal,graph_core::frames::HistoryStorageRevision* storage) noexcept {
    if(port!=0 || state.row_ordinal || state.progress)return {};
    const auto status=initialize_empty_history(node,state,port,output,filled,ordinal);
    if(status!=Status::ok && status!=Status::unavailable)return {};
    if(auto* value=std::get_if<NumericView>(&output.payload))value->contract=&requested;
    if(storage && status==Status::ok)*storage=direct_history_storage(node,port,history_owner_generation(node,state,port));
    return status;
}
std::optional<Status> reset_empty_publication(std::span<const PlanNode> nodes,std::span<const State> states,
    const HistoryPublication& publication,const NumericContract& requested,DataFrameView& output,
    std::uint64_t* filled,std::uint64_t* ordinal,graph_core::frames::HistoryStorageRevision* storage) noexcept {
    // Only the recorded storage locator can establish this reset transition;
    // a newer content origin cannot invalidate an independent snapshot.
    const auto at=index(nodes,publication.storage.node);
    if(at==absent || nodes[at].operation!=ProcessingOperation::History || publication.storage.port!=0)return {};
    const auto& node=nodes[at];const auto& state=states[at];
    if(state.numeric_marker || history_owner_generation(node,state,publication.storage.port)==publication.storage_generation)return {};
    return direct_empty_history(node,state,publication.storage.port,requested,output,filled,ordinal,
        publication.storage==publication.origin?storage:nullptr);
}
graph_core::frames::HistoryStorageRevision published_storage(std::span<const PlanNode> nodes,
    const HistoryPublication& publication) noexcept {
    if(publication.storage!=publication.origin)return {};
    const auto at=index(nodes,publication.storage.node);
    return at==absent?graph_core::frames::HistoryStorageRevision{}:
        direct_history_storage(nodes[at],publication.storage.port,publication.storage_generation);
}
Status published_history(std::span<const PlanNode> nodes,std::span<const State> states,std::size_t at,
    const NumericContract& contract,std::size_t slot,DataFrameView& output,std::uint64_t* filled,std::uint64_t* ordinal,
    graph_core::frames::HistoryStorageRevision* storage) noexcept {
    const auto& publication=states[at].history_sources[slot];
    if(const auto empty=reset_empty_publication(nodes,states,publication,contract,output,filled,ordinal,storage))return *empty;
    const auto status=PublicationQuery(nodes,states,at,contract,slot).read(output,filled,ordinal);
    if(storage && status==Status::ok)*storage=published_storage(nodes,publication);
    return status;
}
std::optional<Status> empty_history(std::span<const PlanNode> nodes,std::span<const State> states,std::size_t at,PortId port,
    const NumericContract& requested,DataFrameView& output,std::uint64_t* filled,std::uint64_t* ordinal,
    graph_core::frames::HistoryStorageRevision* storage) noexcept {
    // No publication exists. Follow only an unambiguous compiled empty binding.
    for(std::size_t step=0;step<nodes.size() && at<nodes.size();++step){
        const auto& node=nodes[at];const auto& state=states[at];
        if(node.operation==ProcessingOperation::History)return direct_empty_history(node,state,port,requested,output,filled,ordinal,storage);
        const auto slot=history_port_slot(node,port);
        if(slot<state.history_sources.size() && state.history_sources[slot].known)return {};
        const auto parent=empty_parent(node,port);at=parent.node;port=parent.port;
    }
    return {};
}
Status unpublished(const PlanNode& node,const State& state,PortId port,const NumericContract& contract,
    DataFrameView& output,std::uint64_t* filled,std::uint64_t* ordinal) noexcept {
    auto stamp=node.operation==ProcessingOperation::Source && port<state.source_stamps.size()?state.source_stamps[port]:state.numeric_stamp;
    stamp.available=false;NumericView view;view.contract=&contract;
    if(filled)*filled=0;
    if(ordinal)*ordinal=0;
    output={stamp,view};return Status::unavailable;
}
Status query_unpublished_history(std::span<const PlanNode> nodes,std::span<const State> states,std::size_t requested,PortId port,
    const NumericContract& contract,DataFrameView& output,std::uint64_t* filled,std::uint64_t* ordinal,
    graph_core::frames::HistoryStorageRevision* storage) noexcept {
    DataFrameView empty;std::uint64_t empty_filled=0,empty_ordinal=0;
    if(const auto status=empty_history(nodes,states,requested,port,contract,empty,&empty_filled,&empty_ordinal,storage)){
        output=empty;if(filled)*filled=empty_filled;if(ordinal)*ordinal=empty_ordinal;return *status;
    }
    return unpublished(nodes[requested],states[requested],port,contract,output,filled,ordinal);
}
}
Status query_history_publication(std::span<const PlanNode> nodes,std::span<const State> states,std::size_t requested,PortId port,
    DataFrameView& output,std::uint64_t* filled,std::uint64_t* ordinal,graph_core::frames::HistoryStorageRevision* storage) noexcept {
    if(requested>=nodes.size() || states.size()!=nodes.size())return Status::invalid_argument;
    const auto& node=nodes[requested];const auto& state=states[requested];
    const auto* contract=endpoint_contract(node,port);
    if(!contract || !history_contract(*contract))return Status::incompatible_contract;
    const auto slot=history_port_slot(node,port);
    if(slot<state.history_sources.size() && state.history_sources[slot].dense)return Status::incompatible_contract;
    if(slot<state.history_sources.size() && state.history_sources[slot].known)
        return published_history(nodes,states,requested,*contract,slot,output,filled,ordinal,storage);
    return query_unpublished_history(nodes,states,requested,port,*contract,output,filled,ordinal,storage);
}
}
