#pragma once

#include "mir_source_registered_paths.h"
#include "graph_route_fixture.h"
#include <numeric>

namespace source_registered {
namespace graph_test=mir_classical_test;
namespace routes=graph_test::routes;

class PreparedPeer final:public RoutePeer {
    using Profile=graph_test::NumericRuntimeProfile;
    using Executor=graph_test::GraphExecutor;
    static constexpr graph_test::AubioGeometry setup{512,128,44100};
    static constexpr auto divisor=std::gcd(setup.hop,setup.rate);
    static constexpr graph_test::Ratio interval{setup.hop/divisor,setup.rate/divisor};
    const std::size_t& allocations_;
    Profile profile_;
    domain::ConfiguredProcessingNode target_;
    std::unique_ptr<Executor> executor_;
    std::unique_ptr<graph_test::Buffers> buffers_;

    static Profile profile(){
        auto result=graph_test::profile();
        result.resources.maximum.stack_bytes=256*1024;
        result.kernels={4096,1,4096,4096,4096};
        const auto entries=mir_classical_graph::aubio_registrations();
        graph_test::check(mir_graph_adapters::install_mir_operations(result,entries)==graph_test::Status::ok,
                          "install actual source prepared routes");
        return result;
    }

    static graph_test::FrameStamp stamp(unsigned frame,const native::MethodDescription& schema){
        const bool onset=schema.kind.starts_with("mir.aubio.onset.");
        auto result=routes::stamp(frame,setup.hop,onset && frame>=21?2:1);
        result.discontinuity=onset && frame==21;
        return result;
    }

    void set_input(std::size_t lane,const native::NamedValue& value,const native::MethodDescription& schema){
        const auto& samples=std::get<Float32Vector>(value.value);
        auto& buffer=buffers_->in_data[lane];
        require(schema.inputs[lane].name==value.name && buffer.size()==samples.size(),"graph input port or size");
        std::copy(samples.begin(),samples.end(),buffer.begin());
    }

public:
    explicit PreparedPeer(const std::size_t& allocations):allocations_(allocations),profile_(profile()){}

    void open(const native::MethodDescription& schema) override {
        target_=graph_test::node(schema,profile_,setup);
        routes::annotate_ports(target_,schema,{"source-test",interval,setup.rate},profile_.admission.frame);
        buffers_=std::make_unique<graph_test::Buffers>(target_);
        executor_=std::make_unique<Executor>(profile_);
        application::PreparedExecution prepared;
        const auto graph=routes::definition(target_,interval);
        require(executor_->prepare_numeric(graph,{profile_.admission,profile_.resources},prepared)==graph_test::Status::ok,
                "prepare actual source GraphExecutor route");
        require(executor_->apply(std::move(prepared))==graph_test::Status::ok,"publish actual source graph");
    }

    native::Result observe(unsigned frame,const native::MethodDescription& schema,
                           std::span<const native::NamedValue> values,native::Event event,native::Session& port) override {
        require(values.size()==target_.inputs.size(),"graph operand count");
        for(std::size_t i=0;i<values.size();++i)set_input(i,values[i],schema);
        const auto time=stamp(frame,schema);
        auto result=port.execute(values,event,time);
        routes::match_graph_packet(*executor_,target_,*buffers_,schema,result,time,frame%2!=0,allocations_);
        return result;
    }
};
}
