#include "history_publication.h"
#include "preparation_support.h"
#include "history_execution.h"
#include <algorithm>
#include <utility>

namespace dataflow_runtime::detail {
std::size_t history_port_count(const PlanNode& node) noexcept {
    if(node.operation!=ProcessingOperation::Sink)return node.numeric_outputs.size();
    if(node.scalar_view())return node.endpoint_plan->inputs.size();
    const auto* input=std::get_if<NumericContract>(&node.numeric_input);
    return input && (input->semantic==Semantic::History || input->shape.rank==Rank::Matrix)?1:0;
}
std::size_t history_port_slot(const PlanNode& node,PortId port) noexcept {
    if(node.operation!=ProcessingOperation::Sink)return port<node.numeric_outputs.size()?std::size_t(port):absent;
    if(!node.scalar_view())return port==0 && history_port_count(node)?0:absent;
    for(std::size_t at=0;at<node.endpoint_plan->inputs.size();++at)if(node.endpoint_plan->inputs[at].port==port)return at;
    return absent;
}
std::uint64_t history_owner_generation(const PlanNode& node,const State& state,PortId port) noexcept {
    const auto slot=history_port_slot(node,port);return slot<state.history_generations.size()?state.history_generations[slot]:0;
}
graph_core::frames::HistoryStorageRevision direct_history_storage(const PlanNode& node,PortId port,std::uint64_t generation) noexcept {
    if(node.operation==ProcessingOperation::History && port==0 && generation && generation!=UINT64_MAX)
        return {node.node.id,port,generation};
    return {};
}
std::uint64_t history_owner_version(const PlanNode& node,const State& state,PortId port) noexcept {
    const auto slot=history_port_slot(node,port);return slot<state.history_versions.size()?state.history_versions[slot]:0;
}
bool history_state_usable(const State& state) noexcept {
    return std::find(state.history_generations.begin(),state.history_generations.end(),UINT64_MAX)==state.history_generations.end() &&
        std::find(state.history_versions.begin(),state.history_versions.end(),UINT64_MAX)==state.history_versions.end();
}
namespace {
NumericView empty_history_view(const PlanNode& node,const State& state) noexcept {
    const auto& contract=std::get<NumericContract>(node.numeric_outputs[0]);const auto& buffer=state.numeric_outputs[0];
    NumericView value{&contract,buffer.storage(),buffer.planes,{state.frames,buffer.actual[1]},{buffer.actual[0],state.oldest,{}},{}};
    for(std::size_t axis=0;axis<2;++axis)if(!buffer.coordinates[axis].empty())
        value.coordinates.axes[axis]=std::span<const std::byte>(buffer.coordinates[axis]).subspan(axis?0:state.oldest*8,value.actual[axis]*8);
    select_filled_history(node,state,value);
    return value;
}
}
Status initialize_empty_history(const PlanNode& node,const State& state,PortId port,DataFrameView& output,
    std::uint64_t* filled,std::uint64_t* ordinal) noexcept {
    if(node.operation!=ProcessingOperation::History || port || state.numeric_marker || state.progress || state.row_ordinal || state.numeric_outputs.empty())return Status::incompatible_contract;
    auto value=empty_history_view(node,state);
    const auto& clock=value.contract->clock;
    const bool known=!clock.domain.empty() && clock.tick_seconds.numerator>0 && clock.tick_seconds.denominator>0;
    const auto stamp=empty_history_stamp(state.numeric_stamp,known);
    if(!known){value.storage={};value.coordinates={};value.planes={};}
    if(filled)*filled=0;
    if(ordinal)*ordinal=0;
    output={stamp,value};return known?Status::ok:Status::unavailable;
}
bool history_metadata_bytes(const PlanNode& node,const FrameLimits& limits,std::size_t& bytes) noexcept {
    const auto count=history_port_count(node);std::size_t element=sizeof(HistoryPublication)+2*sizeof(std::uint64_t)+sizeof(std::vector<char>)+sizeof(std::vector<PlaneLayout>)+sizeof(std::size_t);
    std::size_t planes=0;if(!numeric_mul(limits.max_planes,sizeof(PlaneLayout),planes) || !numeric_add(element,planes))return false;
    if(!numeric_add(element,limits.max_string_bytes) || !numeric_mul(count,element,bytes))return false;
    std::size_t source=0;
    if(node.operation==ProcessingOperation::Source || node.operation==ProcessingOperation::Mixer)
        if(!numeric_mul(node.numeric_outputs.size(),sizeof(SourceHistoryState),source) || !numeric_add(bytes,source))return false;
    return true;
}
void prepare_history_metadata(const PlanNode& node,State& state,const FrameLimits& limits) {
    const auto count=history_port_count(node);
    state.history_sources.resize(count);state.history_versions.resize(count,0);state.history_generations.resize(count,1);
    state.history_streams.resize(count);state.history_stream_sizes.resize(count,0);
    state.history_planes.resize(count);for(auto& planes:state.history_planes)planes.resize(limits.max_planes);
    for(auto& stream:state.history_streams)stream.resize(limits.max_string_bytes);
    if(node.operation==ProcessingOperation::Source || node.operation==ProcessingOperation::Mixer)state.source_histories.resize(node.numeric_outputs.size());
}
namespace {
bool offset_in(std::span<const std::byte> view,std::span<const std::byte> storage,std::size_t& offset) noexcept {
    if(view.empty()){offset=0;return true;}
    const auto address=reinterpret_cast<std::uintptr_t>(view.data()),base=reinterpret_cast<std::uintptr_t>(storage.data());
    if(storage.empty() || address<base || address-base>storage.size() || view.size()>storage.size()-(address-base))return false;
    offset=std::size_t(address-base);return true;
}
class PublicationCapture {
    const PlanNode& node;
    State& state;
    const PortId port;
    const DataFrameView& frame;
    const NumericView& value;
    const NumericView* input;
    HistoryPublication result;
    PortIdentity endpoint() const noexcept {return {node.node.id,port};}
    bool source() const noexcept {return node.operation==ProcessingOperation::Source && port<state.source_histories.size() && state.source_histories[port].history_origin_valid;}
    NumericView source_view() const noexcept {
        const auto& history=state.source_histories[port];
        if(!history.owned_ingress)return {};
        const auto view=history.owned_ingress.view();const auto* numeric=std::get_if<NumericView>(&view.payload);
        return numeric?*numeric:NumericView{};
    }
    void content() noexcept {
        if(node.operation==ProcessingOperation::History){result.origin=endpoint();result.row_ordinal=state.row_ordinal;result.filled=state.progress;result.known=true;}
        if(!source())return;
        const auto& history=state.source_histories[port];
        result.origin=endpoint();result.row_ordinal=history.row_ordinal;result.filled=history.progress;result.known=true;
    }
    void own_storage() noexcept {
        result.storage=endpoint();result.storage_generation=history_owner_generation(node,state,port);result.storage_version=0;
        result.source_storage=false;
    }
    void storage() noexcept {
        if(source() && offset_in(value.storage,source_view().storage,result.storage_offset)) {
            own_storage();result.source_storage=true;return;
        }
        if(port<state.numeric_outputs.size() && offset_in(value.storage,std::as_const(state.numeric_outputs[port]).storage(),result.storage_offset)) {
            own_storage();return;
        }
        if(value.semantic_silence && result.storage.node>=0){result.storage_offset=input_storage_offset;return;}
        if(!input || !offset_in(value.storage,input->storage,result.storage_offset)){result.known=false;return;}
        result.storage_offset+=input_storage_offset;
    }
    const std::size_t input_storage_offset;
    void snapshot_metadata(DeliveryStamp delivery,std::uint64_t causal) noexcept {
        result.stamp=frame.stamp;result.stamp.stream_id={};result.delivery=delivery;result.causal_ticket=causal;
        result.actual=value.actual;result.capacity=value.ring.capacity;result.oldest=value.ring.oldest;
        result.storage_size=value.storage.size();result.semantic_silence=value.semantic_silence;result.plane_count=value.planes.size();
    }
    void coordinates(std::size_t axis) noexcept {
        const auto bytes=value.coordinates.axes[axis];result.coordinate_sizes[axis]=bytes.size();
        if(bytes.empty()){result.coordinates[axis]={-1,0};return;}
        const auto base=source()?source_view().coordinates.axes[axis]:port<state.numeric_outputs.size()?std::span<const std::byte>(state.numeric_outputs[port].coordinates[axis]):std::span<const std::byte>{};
        if(offset_in(bytes,base,result.coordinate_offsets[axis])) {
            result.coordinates[axis]=endpoint();result.coordinate_generations[axis]=history_owner_generation(node,state,port);result.coordinate_versions[axis]=0;return;
        }
        std::size_t added=0;
        if(!input || !offset_in(bytes,input->coordinates.axes[axis],added)){result.known=false;return;}
        result.coordinate_offsets[axis]+=added;
    }
    void own_mask(PortIdentity owner,bool source_mask) noexcept {
        result.mask=owner;result.mask_generation=history_owner_generation(node,state,owner.port);
        result.mask_version=0;result.source_mask=source_mask;
    }
    bool route_mask(std::span<const std::byte> bytes) noexcept {
        for(std::size_t at=0;at<state.route_masks.size();++at)if(offset_in(bytes,state.route_masks[at],result.mask_offset)) {
            const auto id=node.scalar_view() && at<node.endpoint_plan->inputs.size()?node.endpoint_plan->inputs[at].port:PortId(at);
            own_mask({node.node.id,id},false);return true;
        }
        return false;
    }
    void mask() noexcept {
        const auto bytes=value.ring.silence_mask;result.mask_size=bytes.size();
        if(bytes.empty()){result.mask={-1,0};return;}
        if(route_mask(bytes))return;
        if(source() && offset_in(bytes,source_view().ring.silence_mask,result.mask_offset)) {
            own_mask(endpoint(),true);return;
        }
        std::size_t added=0;
        if(!input || !offset_in(bytes,input->ring.silence_mask,added)){result.known=false;return;}
        result.mask_offset+=added;
    }
public:
    PublicationCapture(const PlanNode& plan,State& context,PortId output,const DataFrameView& publication,
        const DataFrameView& incoming,HistoryPublication inherited) noexcept
        :node(plan),state(context),port(output),frame(publication),value(std::get<NumericView>(publication.payload)),
         input(std::get_if<NumericView>(&incoming.payload)),result(inherited),input_storage_offset(inherited.storage_offset){}
    HistoryPublication capture(DeliveryStamp delivery,std::uint64_t causal) noexcept {
        content();if(!result.known)return result;
        snapshot_metadata(delivery,causal);
        if(!frame.stamp.available) {
            result.storage={-1,0};result.mask={-1,0};result.coordinates={PortIdentity{-1,0},PortIdentity{-1,0}};
            result.storage_size=0;result.mask_size=0;result.coordinate_sizes={};
            return result;
        }
        storage();coordinates(0);coordinates(1);mask();return result;
    }
};
void resolve_version(PortIdentity endpoint,std::uint64_t generation,std::uint64_t version,HistoryPublication& publication) noexcept {
    if(publication.storage==endpoint){publication.storage_generation=generation;publication.storage_version=version;}
    if(publication.mask==endpoint){publication.mask_generation=generation;publication.mask_version=version;}
    for(std::size_t axis=0;axis<2;++axis)if(publication.coordinates[axis]==endpoint) {
        publication.coordinate_generations[axis]=generation;publication.coordinate_versions[axis]=version;
    }
}
}
HistoryPublication capture_history_publication(const PlanNode& node,State& state,PortId port,const DataFrameView& frame,
    const DataFrameView& input,HistoryPublication inherited,DeliveryStamp delivery,std::uint64_t causal) noexcept {
    const auto* numeric=std::get_if<NumericView>(&frame.payload);
    if(!numeric || !numeric->contract)return {};
    const auto* incoming=std::get_if<NumericView>(&input.payload);
    const bool materialized_history=node.materialize_stride && inherited.known && incoming && incoming->ring.capacity;
    if(frame.stamp.available && numeric->contract->shape.rank==Rank::Matrix && !numeric->ring.capacity && !materialized_history) {
        HistoryPublication dense;dense.dense=true;return dense;
    }
    if(numeric->contract->semantic!=Semantic::History && !numeric->ring.capacity && !materialized_history)return {};
    return PublicationCapture(node,state,port,frame,input,inherited).capture(delivery,causal);
}
namespace {
void store_history_publication(State& state,std::size_t slot,const HistoryPublication& publication,
    std::string_view stream,std::span<const PlaneLayout> planes) noexcept {
    state.history_sources[slot]=publication;state.history_stream_sizes[slot]=stream.size();
    std::copy(stream.begin(),stream.end(),state.history_streams[slot].begin());
    std::copy(planes.begin(),planes.end(),state.history_planes[slot].begin());
}
}
Status commit_history_publication(const PlanNode& node,State& state,PortId port,HistoryPublication& publication,std::string_view stream,std::span<const PlaneLayout> planes,bool advance_version) noexcept {
    const auto slot=history_port_slot(node,port);
    if(!publication.known && !publication.dense &&
       (slot>=state.history_sources.size() || (!state.history_sources[slot].known && !state.history_sources[slot].dense)))return Status::ok;
    if(slot>=state.history_sources.size() || stream.size()>state.history_streams[slot].size())return Status::exhausted;
    if(planes.size()>state.history_planes[slot].size())return Status::exhausted;
    auto& version=state.history_versions[slot];
    if(advance_version) {if(version==UINT64_MAX)return Status::exhausted;++version;}
    resolve_version({node.node.id,port},history_owner_generation(node,state,port),version,publication);
    store_history_publication(state,slot,publication,stream,planes);return Status::ok;
}
Status preflight_history_publication(const PlanNode& node,const State& state,PortId port,HistoryPublication publication,
    std::string_view stream,std::span<const PlaneLayout> planes,HistoryPublicationCommitPlan& plan) noexcept {
    plan={};const auto slot=history_port_slot(node,port);
    if(!publication.known && !publication.dense &&
        (slot>=state.history_sources.size() || (!state.history_sources[slot].known && !state.history_sources[slot].dense)))return Status::ok;
    if(slot>=state.history_sources.size() || slot>=state.history_versions.size() || slot>=state.history_generations.size() || slot>=state.history_streams.size() ||
        slot>=state.history_planes.size() || slot>=state.history_stream_sizes.size())return Status::exhausted;
    if(stream.size()>state.history_streams[slot].size() || planes.size()>state.history_planes[slot].size())return Status::exhausted;
    if(state.history_versions[slot]==UINT64_MAX)return Status::exhausted;
    plan={slot,state.history_versions[slot]+1,publication,stream,planes};return Status::ok;
}
void apply_history_publication(const PlanNode& node,State& state,PortId port,const HistoryPublicationCommitPlan& plan,
    HistoryPublication& publication) noexcept {
    publication=plan.publication;if(plan.slot==absent)return;
    state.history_versions[plan.slot]=plan.next_version;
    resolve_version({node.node.id,port},history_owner_generation(node,state,port),plan.next_version,publication);
    store_history_publication(state,plan.slot,publication,plan.stream,plan.planes);
}
} // namespace dataflow_runtime::detail
