#include <dataflow_runtime/runtime.h>
#include <dsp_graph_adapters/factory.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
namespace {
using namespace signal_contracts;using namespace domain;using namespace dataflow_runtime;
void check(bool ok,const char* why){if(!ok){std::fprintf(stderr,"FAIL sequence clock: %s\n",why);std::exit(1);}}
constexpr std::size_t count=10000;
NumericRuntimeProfile profile(){return {{128,512,64,128,1048576,16777216,{1,1048576,8388608,1048576,4096,1048576}},
    {{33554432,33554432,33554432,1048576},0,134217728},{1048576,8,8388608,8388608,4194304},{true,true,true}};}
OwnedProcessingContract own(const NumericContract& c){OwnedProcessingContract o;check(own_processing_contract(c,profile().admission.frame,1048576,o)==Status::ok,"own contract");return o;}
struct Fixture {
    std::array<std::uint32_t,1> channels{0};NumericContract input,output;
    std::vector<float> values=std::vector<float>(count,.1f);
    std::vector<std::byte> coordinates=std::vector<std::byte>(count*8);
    std::array<std::vector<std::uint64_t>,2> indices{std::vector<std::uint64_t>(count),std::vector<std::uint64_t>(count)};
    PlaneLayout in_plane{0,{sizeof(float),sizeof(float)}},out_plane{0,{sizeof(std::uint64_t),0}};
    std::shared_ptr<const NumericOperationFactory> factory=dsp_graph_adapters::make_dsp_operation_factory();
    ConfiguredProcessingNode node;std::unique_ptr<PreparedNumericOperation> kernel;
    explicit Fixture(NumericLiteral declared,CoordinateMode mode=CoordinateMode::ExplicitFloat64LE,Ratio step={601,36000}){
        input.channel_order=channels;input.semantic=Semantic::Numeric;input.representation.alignment=alignof(float);
        input.shape={Rank::Matrix,{Axis::Time,Axis::Component},{{{0,count},{1,1}}}};
        input.coordinates[0]={mode,NumericUnit::Seconds,{0,1},step};
        output=input;output.dtype=DType::UInt64;output.coordinates={};output.representation.alignment=alignof(std::uint64_t);
        output.shape={Rank::Vector,{Axis::Declared,Axis::None},{{{0,count},{1,1}}}};
        node.id=2;node.kind="ActivationPeakMatrix";node.parameters=TransformProcessingParameters{{{"frame_rate",declared}}};
        node.inputs={{0,PortDirection::Input,own(input)}};node.outputs={{0,PortDirection::Output,own(output)},{1,PortDirection::Output,own(output)}};
    }
    Status prepare(){
        ResolvedProcessingNode resolved;resolved.id=node.id;resolved.kind=node.kind;resolved.parameters=&node.parameters;resolved.inputs=node.inputs;resolved.outputs=node.outputs;
        std::shared_ptr<const NumericOperationDescriptor> descriptor;
        const auto status=factory->describe(resolved,descriptor);return status==Status::ok?factory->prepare(std::move(descriptor),profile(),kernel):status;
    }
    void coordinate(std::size_t k,double value){const auto bits=std::bit_cast<std::uint64_t>(value);for(std::size_t b=0;b<8;++b)coordinates[k*8+b]=std::byte((bits>>(8*b))&255);}
    void grid(double step,double origin=0){for(std::size_t k=0;k<count;++k)coordinate(k,origin+double(k)*step);}
    Status run(std::size_t rows=count){
        NumericView view{&input,std::as_bytes(std::span(values)),{&in_plane,1},{rows,1}};
        if(input.coordinates[0].mode==CoordinateMode::ExplicitFloat64LE)view.coordinates.axes[0]=std::span(coordinates).first(rows*8);
        NumericOperationInput source{0,view,{},Status::ok,std::span(values).first(rows)};
        std::array<NumericOperationOutput,2> outputs;
        for(std::size_t k=0;k<2;++k){outputs[k].port=PortId(k);outputs[k].value={&output,std::as_writable_bytes(std::span(indices[k])),{&out_plane,1},{count,1}};}
        return kernel->process({&source,1},outputs,{});
    }
};
void explicit_clocks(){
    const double step=601./36000,rate=1/step;Fixture f(NumericLiteral{float(36000)/601});
    check(f.prepare()==Status::ok,"prepare fractional Float32 clock");
    for(const double origin:{0.,-3.25,1000000.}){f.grid(step,origin);check(f.run()==Status::ok,"10000 actual fractional rows at signed/large origins");}
    f.grid(step);check(f.run(1)==Status::ok && f.run(0)==Status::ok,"single row and available empty preserve readiness");
    f.coordinate(37,37*step+1e-6);check(f.run()==Status::invalid_argument,"nonuniform middle coordinate rejected without accumulated Float32 allowance");
    f.grid(step);f.coordinate(500,std::numeric_limits<double>::quiet_NaN());check(f.run()==Status::invalid_argument,"nonfinite middle rejected");
    f.grid(step);f.coordinate(500,499*step);check(f.run()==Status::invalid_argument,"duplicate clock coordinate rejected");
    f.grid(1/double(std::nextafter(float(rate),std::numeric_limits<float>::infinity())));check(f.run()==Status::invalid_argument,"adjacent Float32 rate outside declared rounding cell rejected");
    Fixture exact(NumericLiteral{rate});check(exact.prepare()==Status::ok,"prepare exact Float64 clock");exact.grid(step);check(exact.run()==Status::ok,"Float64 declaration preserves exact rate");
    exact.grid(1/double(float(rate)));check(exact.run()==Status::invalid_argument,"Float64 declaration does not acquire Float32 uncertainty");
}
void regular_clocks(){
    Fixture valid(NumericLiteral{float(36000)/601},CoordinateMode::Regular);check(valid.prepare()==Status::ok && valid.run()==Status::ok,"regular exact rational step matches rounded Float32 rate");
    Fixture bad(NumericLiteral{float(36000)/601},CoordinateMode::Regular,{600,36000});check(bad.prepare()!=Status::ok,"incompatible regular step rejected cold");
    Fixture integer(NumericLiteral{std::uint64_t{60}},CoordinateMode::Regular,{1,60});check(integer.prepare()==Status::ok && integer.run()==Status::ok,"legacy integer clock unchanged");
    Fixture wrong(NumericLiteral{60.000001},CoordinateMode::Regular,{1,60});check(wrong.prepare()!=Status::ok,"Float64 distinct clock is not silently rounded to Float32");
}
}
int main(){explicit_clocks();regular_clocks();std::puts("PASS typed sequence clocks: Float32 representation cell, exact Float64/integer, regular/explicit, long histories and invalid geometry");}
