#include "node_state.h"

namespace dataflow_runtime::detail {
namespace {
void clear_history_values(const PlanNode& node,State& state) noexcept {
    auto& buffer=state.numeric_outputs[0];
    const auto& contract=std::get<NumericContract>(node.numeric_outputs[0]);
    state.frames=buffer.actual[0];
    MutableNumericView view{&contract,buffer.storage(),buffer.planes,buffer.actual,{buffer.actual[0],0,{}},{}};
    for(std::size_t axis=0;axis<2;++axis)if(!buffer.coordinates[axis].empty()){
        std::fill(buffer.coordinates[axis].begin(),buffer.coordinates[axis].end(),std::byte{0});
        view.coordinates.axes[axis]={buffer.coordinates[axis].data(),buffer.actual[axis]*8};}
    (void)fill_silence(view,{buffer.planes.size(),SIZE_MAX,SIZE_MAX,SIZE_MAX,SIZE_MAX,SIZE_MAX});
}

void clear_window_values(const PlanNode& node,State& state) noexcept {
    auto& buffer=state.numeric_outputs[0];const auto& contract=std::get<NumericContract>(node.numeric_outputs[0]);
    MutableNumericView value{&contract,buffer.storage(),buffer.planes,buffer.actual,{},{}};
    (void)fill_silence(value,{buffer.planes.size(),SIZE_MAX,SIZE_MAX,SIZE_MAX,SIZE_MAX,SIZE_MAX});
}
}
void clear_node_state(const PlanNode& node,State& state) noexcept {
    state.clear();
    if(node.operation==ProcessingOperation::Source)for(auto& frame:state.numeric_frames)frame={};
    if(node.node.kind==NodeKind::Window && !state.numeric_outputs.empty())clear_window_values(node,state);
    if(node.operation==ProcessingOperation::History && !state.numeric_outputs.empty())clear_history_values(node,state);
}
void stamp_state(State& state,const FrameStamp& stamp) noexcept {
    state.numeric_stamp=stamp;
    if(stamp.stream_id.size()>state.stream_storage.size()){state.numeric_stamp.available=false;state.numeric_stamp.stream_id={};return;}
    if(stamp.stream_id.empty())state.numeric_stamp.stream_id={};
    else {std::copy(stamp.stream_id.begin(),stamp.stream_id.end(),state.stream_storage.begin());
        state.numeric_stamp.stream_id={state.stream_storage.data(),stamp.stream_id.size()};}
}
namespace {
void clear_source_port_history(State& state,PortId port) noexcept {
    if(port<state.source_histories.size())state.source_histories[port].clear();
    if(port<state.history_sources.size())state.history_sources[port]={};
    if(port<state.history_generations.size() && state.history_generations[port]!=UINT64_MAX)++state.history_generations[port];
}
}
void clear_source_port_state(const PlanNode&,State& state,PortId port) noexcept {
    clear_source_port_history(state,port);
    if(port<state.numeric_frames.size())state.numeric_frames[port]={};
    if(port<state.source_markers.size())state.source_markers[port]=false;
    if(port<state.route_state.size())state.route_state[port]={};
    if(port<state.route_masks.size())std::fill(state.route_masks[port].begin(),state.route_masks[port].end(),std::byte{0});
}
FrameStamp empty_history_stamp(const FrameStamp& source,bool available) noexcept {
    FrameStamp stamp;stamp.available=available;stamp.discontinuity=true;
    stamp.producer_epoch=source.producer_epoch;stamp.generation=source.generation;
    stamp.epoch=source.epoch;stamp.graph_revision=source.graph_revision;stamp.stream_id=source.stream_id;
    return stamp;
}
std::size_t index(std::span<const PlanNode> nodes,NodeId id) noexcept {
    for(std::size_t i=0;i<nodes.size();++i)if(nodes[i].node.id==id)return i;
    return absent;
}
}
