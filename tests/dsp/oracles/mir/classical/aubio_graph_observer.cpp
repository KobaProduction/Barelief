#include "aubio_observer_settings.h"
#include "graph_route_fixture.h"
#include "observer_matrix.h"
#include "typed_observer_writer.h"
#include <mir_native_execution/reference_registry.h>
#include <algorithm>
#include <numeric>

namespace mir_aubio_graph_observer {
namespace {
using namespace mir_classical_test;
struct Rows {
    std::array<std::vector<std::vector<float>>,6> floats;
    std::vector<std::uint32_t> samples;
};

struct CaptureFrame {
    const domain::ConfiguredProcessingNode& target;
    const FrameStamp& origin;
    Rows& rows;
    std::array<bool,6> seen{};
    bool refused=false;

    bool append(const NumericView& frame,std::size_t port) noexcept {
        if(frame.contract->dtype==DType::UInt32){
            std::uint32_t value=0;
            if(load_element(frame,{0,0,0},value)!=Status::ok)return false;
            rows.samples.push_back(value);
            return true;
        }
        auto& output=rows.floats[port].back();
        if(frame.actual[0]!=output.size())return false;
        for(std::size_t j=0;j<output.size();++j)
            if(load_element(frame,{0,j,0},output[j])!=Status::ok)return false;
        return true;
    }

    static void output(void* raw,const NumericPortFrameView& event) noexcept {
        auto& self=*static_cast<CaptureFrame*>(raw);
        if(event.identity.node!=self.target.id || event.direction!=domain::PortDirection::Output)return;
        if(event.status==Status::unavailable)return;
        const auto port=std::size_t(event.identity.port);
        const auto* payload=std::get_if<NumericView>(&event.frame.payload);
        if(event.status!=Status::ok || port>=self.target.outputs.size() || self.seen[port] || !payload ||
           !payload->contract || !event.frame.stamp.available || !routes::same_origin(event.frame.stamp,self.origin) ||
           !self.append(*payload,port)){
            self.refused=true;
            return;
        }
        self.seen[port]=true;
    }
};

std::string kind(const Settings& s){
    auto id="mir.aubio."+s.family;
    if(s.family=="tss" || s.family=="spectral_whitening" || s.family=="peakpicker")return id;
    return id+"."+s.variant;
}

bool pcm(const Settings& s) noexcept {return s.family=="pitch" || s.family=="onset";}

AubioGeometry geometry(const Settings& s){
    check(s.n>0 && s.hop>0 && s.hop<=s.n && s.fs>0,"observer geometry");
    return {std::uint32_t(s.n),std::uint32_t(s.hop),std::uint32_t(s.fs)};
}

ClockContract clock(AubioGeometry g){
    auto divisor=std::gcd(g.hop,g.rate);
    return {"aubio-source-observation",{g.hop/divisor,g.rate/divisor},g.rate};
}

NumericRuntimeProfile graph_profile(){
    auto value=profile();
    value.admission.frame.max_elements=100000;
    value.resources.maximum.stack_bytes=256*1024;
    value.kernels={65536,1,65536,65536,65536};
    check(mir_native_execution::install_reference_graph_operations(value)==Status::ok,"install prepared audit profile");
    return value;
}

native::Session open(const Settings& s,AubioGeometry setup){
    std::shared_ptr<const native::Registry> registry;
    check(mir_native_execution::make_reference_registry(registry).code==native::Code::Ok,"open actual Registry");
    native::Session session;
    check(registry->open(kind(s),settings(setup),{100000,100000,8},session).code==native::Code::Ok,"typed method schema");
    return session;
}

void allocate_row(const domain::ConfiguredProcessingNode& target,Rows& rows){
    for(const auto& port:target.outputs){
        const auto contract=std::get<NumericContract>(port.contract.view());
        if(contract.dtype==DType::Float32)rows.floats[port.id].emplace_back(contract.shape.extents[0].minimum);
    }
}

void require_complete(const CaptureFrame& frame){
    const auto end=frame.seen.begin()+std::ptrdiff_t(frame.target.outputs.size());
    check(!frame.refused && std::all_of(frame.seen.begin(),end,[](bool x){return x;}),"graph omitted or changed a typed output");
}

void fill_observation_inputs(Buffers& inputs,const domain::ConfiguredProcessingNode& target,std::span<const float> first,
                             std::span<const float> second,std::size_t offset,std::size_t width){
    std::copy_n(first.begin()+std::ptrdiff_t(offset),width,inputs.in_data[0].begin());
    if(target.inputs.size()==2)std::copy_n(second.begin()+std::ptrdiff_t(offset),width,inputs.in_data[1].begin());
}

Rows observe(GraphExecutor& graph,const domain::ConfiguredProcessingNode& target,std::span<const float> first,
             std::span<const float> second,AubioGeometry setup,std::size_t width){
    Rows rows;
    Buffers inputs(target);
    const auto packets=first.size()/width;
    rows.samples.reserve(packets);
    for(std::size_t i=0;i<packets;++i){
        fill_observation_inputs(inputs,target,first,second,i*width,width);
        allocate_row(target,rows);
        const auto time=routes::stamp(i,setup.hop,1);
        CaptureFrame result{target,time,rows};
        for(std::size_t lane=0;lane<target.inputs.size();++lane)
            check(routes::send(graph,target,inputs,lane,time,{CaptureFrame::output,nullptr,nullptr,&result})==Status::ok,
                  "send exact original observation operand");
        require_complete(result);
    }
    return rows;
}

std::vector<float> collapse(const std::vector<std::vector<float>>& rows){
    std::vector<float> result;
    result.reserve(rows.size());
    for(const auto& row:rows){
        check(row.size()==1,"expected scalar row");
        result.push_back(row.front());
    }
    return result;
}

void emit_onset_extra(const std::string& prefix,const Rows& rows){
    mir_observer_v2::Writer evidence(prefix+".graph-sidecar");
    evidence.write("descriptor",collapse(rows.floats[1]));
    evidence.write("thresholded",collapse(rows.floats[2]));
    evidence.write("last_sample",rows.samples);
    evidence.write("last_seconds",collapse(rows.floats[4]));
    evidence.write("last_milliseconds",collapse(rows.floats[5]));
    evidence.finish();
}

void emit_spectral(const Settings& s,const Rows& rows,std::size_t bins,const std::string& prefix){
    const bool tss=s.family=="tss";
    mir_classical_observer::matrix(prefix,tss?"transient_norm":"whitened_norm",rows.floats[0],bins);
    mir_classical_observer::matrix(prefix,tss?"transient_phas":"whitened_phas",rows.floats[1],bins);
    if(tss){
        mir_classical_observer::matrix(prefix,"steady_norm",rows.floats[2],bins);
        mir_classical_observer::matrix(prefix,"steady_phas",rows.floats[3],bins);
    }
}

void emit(const Settings& s,const Rows& rows,std::size_t width,mir_observer_v2::Writer& writer,const std::string& prefix){
    if(s.family=="specdesc"){
        writer.write("descriptor",collapse(rows.floats[0]));
        return;
    }
    if(s.family=="pitch")writer.write("confidence",collapse(rows.floats[1]));
    writer.finish();
    if(pcm(s))mir_classical_observer::matrix(prefix,"frames",rows.floats[0],1);
    else emit_spectral(s,rows,width,prefix);
    if(s.family=="onset")emit_onset_extra(prefix,rows);
}

}
void capture(const Settings& s,std::span<const float> first,std::span<const float> phase,
             mir_observer_v2::Writer& writer,const std::string& prefix){
    check(s.family!="notes","aubio notes is a cold-only operation");
    const auto setup=geometry(s);
    const auto width=pcm(s)?setup.hop:setup.bins();
    check(!first.empty() && first.size()%width==0,"observer input must contain complete source frames");
    const auto p=graph_profile();
    const auto schema=open(s,setup);
    auto target=node(schema.description(),p,setup);
    check(target.inputs.size()==1 || phase.size()==first.size(),"exact paired polar frame count");
    const auto timer=clock(setup);
    routes::annotate_ports(target,schema.description(),timer,p.admission.frame);
    GraphExecutor graph(p);
    graph_core::PreparedExecution plan;
    check(graph.prepare_numeric(routes::definition(target,timer.tick_seconds),{p.admission,p.resources},plan)==Status::ok,
          "prepare selected Aubio route");
    check(graph.apply(std::move(plan))==Status::ok,"activate selected Aubio route");
    emit(s,observe(graph,target,first,phase,setup,width),width,writer,prefix);
}
}
