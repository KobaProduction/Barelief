#include "mir_test_cases.h"
#include <mir_native_execution/publication.h>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
namespace {
namespace rt=mir_native_runtime;using namespace signal_contracts;
void check(bool ok,int line){if(!ok){std::fprintf(stderr,"publication check failed line %d\n",line);std::exit(1);}}
#define CHECK(x) check(bool(x),__LINE__)
constexpr FrameLimits limits{1,1024,65536,65536,256,8192};
struct Storage {
    NumericBufferContract contract;
    std::array<PlaneLayout,1> layout;std::vector<std::byte> bytes;
    dataflow_runtime::NumericOperationOutput output;
    Storage(DType type,Rank rank,std::size_t rows,std::size_t columns=1){
        const auto width=dtype_descriptor(type)->bytes;contract.dtype=type;contract.shape.rank=rank;
        contract.shape.extents={ExtentBounds{rows,rows},ExtentBounds{columns,columns}};
        layout[0]={0,{columns*width,width}};bytes.resize(rows*columns*width);
        output.value={&contract,bytes,layout,{1,1}};
    }
    template<class T>T read(std::size_t row=0,std::size_t column=0){T value;CHECK(load_element(output.value.view(),{0,row,column},value)==Status::ok);return value;}
};
void exact_dtypes(){
    Storage f64(DType::Float64,Rank::Vector,2);rt::Output values{"native",rt::Float64Vector{-0.,9007199254740991.},{}};
    CHECK(mir_native_execution::publish_numeric(values,{},f64.output,limits,ValueDomain::FiniteOnly)==Status::ok);
    CHECK(std::signbit(f64.read<double>()) && f64.read<double>(1)==9007199254740991.);
    Storage u32(DType::UInt32,Rank::Scalar,1);rt::Output clock{"clock",std::uint32_t(UINT32_MAX),{}};
    CHECK(mir_native_execution::publish_numeric(clock,{},u32.output,limits,ValueDomain::FiniteOnly)==Status::ok && u32.read<std::uint32_t>()==UINT32_MAX);
    CHECK(mir_native_execution::publish_numeric(clock,{},f64.output,limits,ValueDomain::FiniteOnly)==Status::incompatible_contract && f64.output.status==Status::unavailable);
    Storage i32(DType::Int32,Rank::Vector,2);rt::Output categorical{"notes",rt::Int32Vector{60,-1},{}};
    CHECK(mir_native_execution::publish_numeric(categorical,{},i32.output,limits,ValueDomain::FiniteOnly)==Status::ok && i32.read<std::int32_t>()==60 && i32.read<std::int32_t>(1)==-1);
}
void ieee_and_coordinates() {
    Storage storage(DType::Float64,Rank::Vector,2);
    rt::Output values{"native",rt::Float64Vector{-0.,std::numeric_limits<double>::infinity()},{}};
    CHECK(mir_native_execution::publish_numeric(values,{},storage.output,limits,ValueDomain::AnyIeee)==Status::ok &&
          std::isinf(storage.read<double>(1)));
    const auto prior=storage.bytes;
    CHECK(mir_native_execution::publish_numeric(values,{},storage.output,limits,ValueDomain::FiniteOnly)==Status::invalid_argument &&
          storage.output.status==Status::unavailable && storage.bytes==prior);
    values.axes={{"source-time","seconds",{.25,.75}}};
    CHECK(mir_native_execution::publish_numeric(values,{},storage.output,limits,ValueDomain::AnyIeee)!=Status::ok &&
          storage.output.status==Status::unavailable && storage.bytes==prior);
}
void structured_and_complex(){
    Storage rectangular(DType::Float32,Rank::Matrix,2,2);rt::Output ragged{"contours",rt::Float32Matrix{{1},{2,3}},{}};
    CHECK(mir_native_execution::publish_numeric(ragged,{},rectangular.output,limits,ValueDomain::AnyIeee)==Status::incompatible_contract);
    rt::Output values{"matrix",rt::Float32Matrix{{1,2},{3,4}},{}};CHECK(mir_native_execution::publish_numeric(values,{},rectangular.output,limits,ValueDomain::FiniteOnly)==Status::ok && rectangular.read<float>(1,0)==3);
    rt::Output complex{"complex",rt::Complex32Vector{{1,2},{3,-0.f}},{}};CHECK(mir_native_execution::publish_numeric(complex,{},rectangular.output,limits,ValueDomain::AnyIeee)==Status::ok);
    CHECK(rectangular.read<float>(0,1)==2 && std::signbit(rectangular.read<float>(1,1)));
    rt::Output label{"label",std::string("C:maj"),{}};CHECK(mir_native_execution::publish_numeric(label,{},rectangular.output,limits,ValueDomain::AnyIeee)==Status::incompatible_contract);
    // The typed callback retains exact strings/bools/raggedness; numeric publication never changes their category.
    CHECK(std::get<std::string>(label.value)=="C:maj" && std::get<rt::Float32Matrix>(ragged.value)[0].size()==1);
}
}
int main(int argc,char** argv) {
    return mir_test_cases::run(argc,argv,{
        {"--exact-physical-dtypes", exact_dtypes},
        {"--ieee-policy-and-axis-lease", ieee_and_coordinates},
        {"--complex-and-ragged", structured_and_complex},
    });
}
