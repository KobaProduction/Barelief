#include "runtime_internal.h"

namespace dataflow_runtime {
namespace {
class Buffers {
    const NumericBufferAllocationCallback callback_;
    void* const user_;
    domain::NodeId node_;
public:
    Buffers(NumericBufferAllocationCallback callback,void* user,domain::NodeId node):callback_(callback),user_(user),node_(node){}
    void allocation(std::string_view role,const void* data,std::size_t bytes,domain::PortId port=0,bool owned=true) const {
        if(bytes && data)callback_(user_,{node_,port,role,data,bytes,owned});
    }
    template<class T> void vector(std::string_view role,const std::vector<T>& data,domain::PortId port=0) const {
        allocation(role,data.data(),data.capacity()*sizeof(T),port);
    }
    void output(const detail::NumericBuffer& buffer,domain::PortId port) const {
        vector("output-bytes",buffer.bytes,port);vector("output-floats",buffer.floats,port);vector("output-planes",buffer.planes,port);
        vector("output-coordinate-0",buffer.coordinates[0],port);vector("output-coordinate-1",buffer.coordinates[1],port);
        if(buffer.silence)allocation("shared-silence",buffer.silence->data(),buffer.silence->capacity(),port);
    }
    void signal(const detail::State& state) const {
        vector("signal-left",state.left);vector("signal-values",state.values);vector("signal-coefficients",state.coefficients);vector("signal-pcm",state.pcm);
        vector("signal-left-q15",state.left_pcm16);vector("signal-values-q15",state.values_pcm16);vector("signal-pcm-q15",state.pcm16);vector("frequencies",state.frequencies);
    }
    void scratch(const detail::State& state) const {
        vector("numeric-scratch",state.numeric_scratch);vector("gather-payload",state.gather_payload);vector("gather-metadata",state.gather_metadata);vector("gather-scratch",state.gather_scratch);
        vector("input-gather-payload",state.input_gather_payload);vector("input-gather-metadata",state.input_gather_metadata);vector("input-gather-scratch",state.input_gather_scratch);
    }
    void metadata(const detail::State& state) const {
        vector("output-descriptors",state.numeric_outputs);vector("output-frames",state.numeric_frames);vector("row-planes",state.row_planes);
        vector("stream-storage",state.stream_storage);vector("source-stamps",state.source_stamps);vector("route-state",state.route_state);
        for(std::size_t i=0;i<state.route_masks.size();++i)vector("route-mask",state.route_masks[i],domain::PortId(i));
    }
    void state(const detail::State& state) const {
        signal(state);scratch(state);metadata(state);output(state.numeric_zero,65535);
        for(std::size_t i=0;i<state.numeric_outputs.size();++i)output(state.numeric_outputs[i],domain::PortId(i));
        if(state.owned_ingress){const auto frame=state.owned_ingress.view();
            if(const auto* value=std::get_if<signal_contracts::NumericView>(&frame.payload))allocation("pinned-external-ingress",value->storage.data(),value->storage.size(),0,false);}
    }
};
}
void PreparedGraph::inspect_numeric_buffers(const RuntimeContext& context,NumericBufferAllocationCallback callback,void* user) const {
    if(!callback || !impl_ || !context.impl_ || context.impl_->plan!=this || context.has_pending_tasks())return;
    for(std::size_t i=0;i<impl_->nodes.size();++i)Buffers(callback,user,impl_->nodes[i].node.id).state(context.impl_->states[i]);
}
}
