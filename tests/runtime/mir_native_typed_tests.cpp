#include "mir_test_cases.h"
// SPDX-License-Identifier: MIT
#include <mir_native_runtime/registry.h>
#include <mir_reference_ports/source_catalogue.h>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
namespace {
namespace rt=mir_native_runtime;
void check(bool condition,int line){if(!condition){std::fprintf(stderr,"typed native check %d\n",line);std::exit(1);}}
#define CHECK(x) check(bool(x),__LINE__)
rt::EventGroups events() {
    rt::EventFeature feature;feature.has_timestamp=true;feature.timestamp={-1,-999999999};
    feature.has_duration=false;feature.duration={17,19};feature.values={-0.f,std::numeric_limits<float>::quiet_NaN()};feature.label=std::string("a\0b",3);
    return {{2,{}},{7,{feature,rt::EventFeature{}}}};
}
std::vector<rt::Value> prototypes() {
    return {float(1),double(1),std::int32_t(-2),true,std::string("x"),rt::Float32Vector{1},rt::Float64Vector{1},
        rt::Int32Vector{-1},rt::Utf8Vector{"a",""},rt::Float32Matrix{{1},{},{2,3}},rt::Complex32Vector{{1,2}},
        std::uint32_t(UINT32_MAX),rt::UInt32Vector{UINT32_MAX},rt::None{},rt::Float64Matrix{{1},{2,3}},
        rt::Int64Vector{INT64_MIN},rt::Int64Matrix{{1},{2,3}},rt::Float32Tensor{{2,1,2},{1,2,3,4}},
        rt::Float64Tensor{{},{9007199254740991.}},rt::Complex32Tensor{{1,2},{{1,2},{3,4}}},
        rt::Complex64Tensor{{2,1},{{1.+1e-12,2},{3,4}}},rt::BoolVector{{0,1}},rt::BoolTensor{{2,2},{0,1,1,0}},
        rt::Int64Tensor{{1},{INT64_MAX}},std::int64_t(INT64_MIN),rt::Complex64Vector{{1.+1e-12,2}},
        rt::Int32Tensor{{1},{INT32_MIN}},rt::Int32Matrix{{1},{2,3}},events()};
}
std::vector<rt::Axis> axes(const rt::Value& value,bool invalid) {
    std::vector<std::size_t> shape;CHECK(rt::value_shape(value,shape));std::vector<rt::Axis> result;
    for(auto extent:shape){std::vector<double> coordinates(extent);for(std::size_t i=0;i<extent;++i)coordinates[i]=double(i);result.push_back({"native","index",coordinates});}
    if(invalid)result.push_back({"extra","index",{}});
    return result;
}
class Echo final:public rt::Processor {
    bool axes_,invalid_;
public:
    Echo(bool include_axes,bool invalid):axes_(include_axes),invalid_(invalid){}
    std::vector<rt::Output> process(std::span<const rt::NamedValue> input,rt::Event) override {
        const auto& value=input.front().value;return {{"value",value,axes_?axes(value,invalid_):std::vector<rt::Axis>{}}};
    }
    void reset_native() override {}
};
class Factory final:public rt::Factory {
public:
    rt::MethodDescription describe(std::string_view kind) const override {return describe(kind,{});}
    rt::MethodDescription describe(std::string_view kind,const rt::Settings& settings) const override {
        rt::MethodDescription result;result.kind=kind;result.library="librosa";result.source_name="synthetic native type echo";
        result.revision=mir_reference_ports::source_pin(mir_reference_ports::SourceLibrary::Librosa)->revision;
        const auto found=settings.find("prototype");const auto type=found==settings.end()?rt::ValueType::Float32:rt::value_type(found->second);
        result.inputs={{"value",type}};result.outputs=result.inputs;return result;
    }
    std::unique_ptr<rt::Processor> create(std::string_view,const rt::Settings& settings) const override {
        return std::make_unique<Echo>(settings.contains("axes"),settings.contains("invalid_axes"));
    }
};
std::shared_ptr<const rt::Registry> registry() {
    const std::array entries{rt::Registration{"mir.librosa.fixture_echo",std::make_shared<Factory>()}};
    std::shared_ptr<const rt::Registry> result;CHECK(rt::Registry::create(entries,result).code==rt::Code::Ok);return result;
}
rt::Result echo(const rt::Value& value,const rt::Settings& extra={}) {
    auto settings=extra;settings["prototype"]=value;rt::Session session;
    CHECK(registry()->open("mir.librosa.fixture_echo",settings,{1000,1000,1},session).code==rt::Code::Ok);
    const std::array input{rt::NamedValue{"value",value}};
    return session.execute(input,rt::Event::EndOfStream);
}
void all_native_types() {
    const auto values=prototypes();
    for(std::size_t i=0;i<values.size();++i){
        const auto result=echo(values[i]);CHECK(result.error.code==rt::Code::Ok && result.outputs.size()==1);
        CHECK(rt::value_type(result.outputs[0].value)==rt::ValueType(i));CHECK(!rt::value_type_name(rt::ValueType(i)).empty());
    }
    CHECK(rt::value_type_name(rt::ValueType(999)).empty());
    const auto precise=echo(rt::Complex64Tensor{{1},{{1.+1e-12,-0.}}});
    const auto& data=std::get<rt::Complex64Tensor>(precise.outputs[0].value).data;
    CHECK(data[0].real()==1.+1e-12 && std::signbit(data[0].imag()));
}
void invalid_payloads() {
    const std::array<rt::Value,5> invalid{
        rt::Float32Tensor{{2,3},{1}},rt::Float64Tensor{{SIZE_MAX,2},{}},rt::BoolTensor{{1},{2}},
        rt::BoolVector{{0,2}},rt::Complex64Tensor{{},{}}};
    for(const auto& value:invalid){
        std::size_t count=917;CHECK(!rt::value_elements(value,count) && count==917);
        CHECK(echo(value).error.code==rt::Code::InvalidArgument);
    }
    const rt::Value empty=rt::Float32Tensor{{2,0,7},{}};std::size_t count=0;
    CHECK(rt::value_elements(empty,count) && count==3);CHECK(echo(empty).error.code==rt::Code::Ok);
}
void native_shapes_and_axes() {
    const rt::Value tensor=rt::Float64Tensor{{2,1,3},{1,2,3,4,5,6}};
    auto result=echo(tensor,{{"axes",true}});CHECK(result.error.code==rt::Code::Ok);
    CHECK(result.outputs[0].axes.size()==3 && result.outputs[0].axes[2].coordinates==std::vector<double>({0,1,2}));
    CHECK(echo(tensor,{{"axes",true},{"invalid_axes",true}}).error.code==rt::Code::InternalError);
    std::vector<std::size_t> shape;CHECK(rt::value_shape(rt::Float32Matrix{{1},{2,3}},shape));CHECK(shape==std::vector<std::size_t>({2}));
    CHECK(echo(rt::Float32Matrix{{1},{2,3}},{{"axes",true}}).error.code==rt::Code::Ok);
}
void native_event_groups() {
    const auto result=echo(events());CHECK(result.error.code==rt::Code::Ok);
    const auto& groups=std::get<rt::EventGroups>(result.outputs[0].value);
    CHECK(!groups.contains(0) && groups.at(2).empty() && groups.at(7).size()==2);
    const auto& feature=groups.at(7)[0];CHECK(feature.has_timestamp && !feature.has_duration);
    CHECK(feature.timestamp.sec==-1 && feature.timestamp.nsec==-999999999);
    CHECK(feature.duration.sec==17 && feature.duration.nsec==19 && feature.label==std::string("a\0b",3));
    CHECK(std::signbit(feature.values[0]) && std::isnan(feature.values[1]));
    const auto& empty=groups.at(7)[1];CHECK(!empty.has_timestamp && !empty.has_duration && empty.values.empty() && empty.label.empty());
    CHECK(echo(events(),{{"axes",true},{"invalid_axes",true}}).error.code==rt::Code::InternalError);
}
}
int main(int argc, char** argv) {
    return mir_test_cases::run(argc, argv, {
        {"--typed-payloads-and-shape", [] { all_native_types(); invalid_payloads(); native_shapes_and_axes(); }},
        {"--compound-event-presence", [] { native_event_groups(); }}
    });
}
