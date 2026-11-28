#pragma once
#include "../support/numeric_transport_fixture.h"
#include "../support/owned_history_fixture.h"
#include <control/numeric_desktop_host.h>
#include <array>
#include <span>
#include <vector>

namespace owned_ingress_fixture {
using namespace transport_fixture;
inline NumericContract history_contract(std::size_t rows,std::size_t columns) {
    auto value=contract();value.semantic=Semantic::History;value.history_element=Semantic::Numeric;
    value.shape={Rank::Matrix,{Axis::Time,Axis::Declared},{ExtentBounds{0,rows},ExtentBounds{columns,columns}}};return value;
}
inline NumericContract clock_contract() {
    auto value=contract();value.semantic=Semantic::Numeric;
    value.shape={Rank::Vector,{Axis::Sample,Axis::None},{ExtentBounds{1,1},ExtentBounds{1,1}}};
    value.clock.sample_rate=120;value.clock.tick_seconds={1,120};return value;
}
inline domain::NumericProcessingGraph source_graph(std::string id,std::span<const NumericContract> contracts) {
    domain::ConfiguredProcessingNode source;source.id=0;source.kind="NetworkInput";
    for(std::size_t port=0;port<contracts.size();++port){
        domain::OwnedProcessingContract owner;
        require(domain::own_processing_contract(contracts[port],sdk_frame_limits(),16384,owner)==Status::ok,"own per-port ingress contract");
        source.outputs.push_back({domain::PortId(port),domain::PortDirection::Output,std::move(owner)});
    }
    domain::NumericProcessingGraph graph;graph.graph_id=std::move(id);graph.nodes.push_back(std::move(source));return graph;
}
inline EndpointIdentity endpoint(const domain::NumericProcessingGraph& graph,std::uint16_t port) {
    return {graph.graph_id,0,PortDirection::Output,port};
}
inline DeliveredNumericFrame retain(const EngineSnapshot& state,const EndpointIdentity& endpoint,const NumericContract& contract,const DataFrameView& frame) {
    auto arena=std::make_shared<history_fixture::Arena>();auto context=std::make_shared<NumericDeliveryContext>();
    context->endpoint=endpoint;context->retention_owner=arena;
    require(pipeline::own_processing_contract(contract,sdk_frame_limits(),16384,context->contract)==Status::ok,"own ingress delivery context");
    DeliveredNumericFrame result;result.context=std::move(context);result.delivery={state.graph_revision,state.epoch};result.status=SessionStatus::ok;
    require(pipeline::retain_frame(frame,sdk_frame_limits(),arena->values,arena->descriptors,result.frame)==Status::ok,"retain ingress delivery frame");return result;
}
inline std::vector<std::uint64_t> ring_values(std::size_t rows,std::size_t columns,std::uint64_t base,std::size_t oldest) {
    std::vector<std::uint64_t> values(rows*columns);
    for(std::size_t row=0;row<rows;++row)for(std::size_t column=0;column<columns;++column)
        values[((oldest+row)%rows)*columns+column]=base+row*columns+column;
    return values;
}
inline FrameStamp ingress_packet_stamp(const EngineSnapshot& state,std::uint64_t sequence,bool available,bool sampled,std::size_t rows) {
    auto stamp=feed_stamp(state,sequence);
    stamp.producer_epoch=777;
    stamp.timestamp_ticks=std::int64_t(sequence);
    stamp.available=available;
    stamp.has_sample_interval=sampled;
    stamp.sample_begin=std::int64_t(sequence);
    stamp.sample_count=rows;
    return stamp;
}
inline DeliveredNumericFrame packet(const EngineSnapshot& state,const EndpointIdentity& endpoint,const NumericContract& contract,
    std::uint64_t base,std::uint64_t sequence,bool available=true,std::size_t oldest=0) {
    const auto rows=std::size_t(contract.shape.extents[0].maximum),columns=std::size_t(contract.shape.extents[1].maximum);
    const auto values=ring_values(rows,columns,base,oldest);
    const auto stamp=ingress_packet_stamp(state,sequence,available,contract.shape.axes[0]==Axis::Sample,rows);
    const PlaneLayout plane{0,{columns*8,8}};
    NumericView view{&contract,available?std::as_bytes(std::span(values)):std::span<const std::byte>{},std::span(&plane,1),{rows,columns}};
    if(contract.semantic==Semantic::History)view.ring={rows,oldest,{}};
    return retain(state,endpoint,contract,{stamp,view});
}
inline void feed_owned(NumericDesktopHost& host,std::uint16_t port,const DeliveredNumericFrame& frame,
    std::optional<std::uint64_t> ordinal={},std::optional<std::uint64_t> filled={}) {
    auto status=host.feed_owned_frame(0,FrameLeaseAccess::lease(frame.frame),ordinal,frame.context->retention_owner,filled,port);
    if(status==graph_core::frames::Status::would_block)require(wait([&]{
        status=host.feed_owned_frame(0,FrameLeaseAccess::lease(frame.frame),ordinal,frame.context->retention_owner,filled,port);return status!=graph_core::frames::Status::would_block;
    }),"owned per-port ingress retries NotAccepted only");
    require(status==graph_core::frames::Status::ok,"owned per-port ingress accepted");
}
inline DeliveredNumericFrame query(NumericDesktopHost& host,const EndpointIdentity& endpoint,std::uint64_t ordinal,std::uint64_t filled) {
    DeliveredNumericFrame frame;std::uint64_t actual_ordinal=0,actual_filled=0;
    require(wait([&]{return host.query_numeric(endpoint,frame,&actual_ordinal,&actual_filled)==SessionStatus::ok && actual_ordinal==ordinal;}),"per-port owned query committed expected ordinal");
    require(actual_filled==filled,"per-port accepted occupancy preserved");return frame;
}
inline void verify(const DeliveredNumericFrame& frame,std::size_t rows,std::size_t columns,std::uint64_t base) {
    const auto view=std::get<NumericView>(pipeline::frame_view(frame.frame).payload);
    require(view.actual==std::array<std::size_t,2>{rows,columns} && view.ring.capacity==rows,"per-port exact ring geometry");
    for(std::size_t row=0;row<rows;++row)for(std::size_t column=0;column<columns;++column){
        std::uint64_t value=0;require(load_element(view,{0,row,column},value)==Status::ok && value==base+row*columns+column,"per-port exact owned payload");
    }
}
inline QJsonObject clock_state(NumericDesktopHost& host,std::uint16_t port) {
    const auto inputs=host.snapshot().diagnostics.value("external_inputs").toArray();
    for(const auto& entry:inputs)if(entry.toObject().value("port").toInt(-1)==port)return entry.toObject();return {};
}
}
