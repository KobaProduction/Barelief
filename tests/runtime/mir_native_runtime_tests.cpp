#include "mir_test_cases.h"
#include <mir_native_runtime/registry.h>
#include <mir_reference_ports/source_catalogue.h>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
namespace {
namespace rt=mir_native_runtime;
void check(bool ok,int line){if(!ok){std::fprintf(stderr,"runtime check failed line %d\n",line);std::exit(1);}}
#define CHECK(x) check(bool(x),__LINE__)
std::vector<rt::Output> values(float count) {
    const float nan=std::numeric_limits<float>::quiet_NaN();
    return {{"f32",count,{}},{"f64",9007199254740991.,{}},{"i32",std::int32_t(-71),{}},{"bool",true,{}},
        {"utf8",std::string("note\0x",6),{}},{"vf32",rt::Float32Vector{-0.f,nan,2},{{"native-bin","Hz",{0,1,2}}}},
        {"vf64",rt::Float64Vector{1.,-0.},{}},{"vi32",rt::Int32Vector{-3,2},{}},{"utf8v",rt::Utf8Vector{"a","","b"},{}},
        {"ragged",rt::Float32Matrix{{1},{},{2,3}},{}},{"complex",rt::Complex32Vector{{1,2},{-0.f,nan}},{}},
        {"u32",std::uint32_t(UINT32_MAX),{}},{"vu32",rt::UInt32Vector{UINT32_MAX,0}, {}}};
}
class Processor final:public rt::Processor {
    float count_=0;bool bad_axes_=false;
public:
    explicit Processor(bool bad):bad_axes_(bad){}
    std::vector<rt::Output> process(std::span<const rt::NamedValue> inputs,rt::Event event) override {
        if(inputs.empty() && event==rt::Event::EndOfStream)return {};
        count_+=1;const auto input=std::get<float>(inputs.front().value);
        if(input<0)throw rt::SourceError("FixtureError","explicit source rejection after native state advancement");
        auto result=values(count_);
        if(bad_axes_)result[5].axes[0].coordinates[1]=std::numeric_limits<double>::quiet_NaN();
        return result;
    }
    void reset_native() override {count_=0;}
};
class Factory final:public rt::Factory {
public:
    rt::MethodDescription describe(std::string_view kind) const override {
        rt::MethodDescription d;d.kind=kind;d.library="aubio";d.source_name="test-only synthetic typed fixture";
        d.revision=mir_reference_ports::source_pin(mir_reference_ports::SourceLibrary::Aubio)->revision;
        d.inputs={{"input",rt::ValueType::Float32}};for(const auto& v:values(0))d.outputs.push_back({v.name,rt::value_type(v.value)});
        d.mode=kind.ends_with("batch")?rt::Mode::IndependentBatch:rt::Mode::ContinuingStream;d.native_reset=rt::NativeReset::DelegateOnly;return d;
    }
    std::unique_ptr<rt::Processor> create(std::string_view,const rt::Settings& settings) const override {
        if(settings.contains("fail"))throw rt::SourceError("ConfigurationError","test-only create failure");
        return std::make_unique<Processor>(settings.contains("bad_axes"));
    }
};
std::shared_ptr<const rt::Registry> registry() {
    auto factory=std::make_shared<Factory>();std::array registrations{rt::Registration{"mir.aubio.fixture_continuing",factory},rt::Registration{"mir.aubio.fixture_batch",factory}};
    std::shared_ptr<const rt::Registry> result;CHECK(rt::Registry::create(registrations,result).code==rt::Code::Ok);return result;
}
constexpr rt::Limits limits{100,100,20};
std::array<rt::NamedValue,1> input(float x=0){return {rt::NamedValue{"input",x}};}
void types_and_transport(){
    auto registry=::registry();rt::Session session;CHECK(registry->open("mir.aubio.fixture_continuing",{},limits,session).code==rt::Code::Ok);
    std::string stream="owned-stream";signal_contracts::FrameStamp stamp;stamp.stream_id=stream;stamp.sequence=71;stamp.epoch=9;stamp.timestamp_ticks=-5;stamp.sample_count=3;
    auto result=session.execute(input(),rt::Event::Continue,stamp);stream.assign("changed");CHECK(result.error.code==rt::Code::Ok && result.outputs.size()==13);
    CHECK(result.stamp.view().stream_id=="owned-stream" && result.stamp.view().sequence==71 && result.stamp.view().timestamp_ticks==-5);
    CHECK(std::get<double>(result.outputs[1].value)==9007199254740991. && std::get<std::uint32_t>(result.outputs[11].value)==UINT32_MAX);
    CHECK(std::get<std::string>(result.outputs[4].value)==std::string("note\0x",6));CHECK(std::get<rt::Float32Matrix>(result.outputs[9].value)[1].empty());
    const auto& f=std::get<rt::Float32Vector>(result.outputs[5].value);CHECK(std::signbit(f[0]) && std::isnan(f[1]));
    registry.reset();CHECK(session.execute(input(),rt::Event::Continue).error.code==rt::Code::Ok);
}
void lifecycle(){
    auto registry=::registry();rt::Session stream,batch;CHECK(registry->open("mir.aubio.fixture_continuing",{},limits,stream).code==rt::Code::Ok);
    auto failure=stream.execute(input(-1),rt::Event::Continue);CHECK(failure.error.code==rt::Code::SourceRejected && failure.error.source_class=="FixtureError" && failure.outputs.empty());
    auto next=stream.execute(input(),rt::Event::BatchComplete);CHECK(std::get<float>(next.outputs[0].value)==2); // no invented rollback/reset
    CHECK(stream.execute({},rt::Event::EndOfStream).outputs.empty());CHECK(stream.execute(input(),rt::Event::Continue).error.code==rt::Code::Closed);
    CHECK(stream.reset_native().code==rt::Code::Ok);CHECK(std::get<float>(stream.execute(input(),rt::Event::Continue).outputs[0].value)==1);
    CHECK(registry->open("mir.aubio.fixture_batch",{},limits,batch).code==rt::Code::Ok);CHECK(batch.execute(input(),rt::Event::Continue).error.code==rt::Code::InvalidArgument);
    CHECK(batch.execute(input(),rt::Event::BatchComplete).error.code==rt::Code::Ok);CHECK(batch.reset_native().code==rt::Code::Ok);
    CHECK(batch.execute(input(),rt::Event::BatchComplete).error.code==rt::Code::Closed);CHECK(batch.recreate().code==rt::Code::Ok);
    CHECK(std::get<float>(batch.execute(input(),rt::Event::EndOfStream).outputs[0].value)==1);
}
void atomicity_and_rejections(){
    auto registry=::registry();auto prior=registry;auto factory=std::make_shared<Factory>();std::array duplicate{rt::Registration{"mir.aubio.fixture_batch",factory},rt::Registration{"mir.aubio.fixture_batch",factory}};
    CHECK(rt::Registry::create(duplicate,registry).code==rt::Code::InvalidArgument && registry==prior);
    std::array wrong{rt::Registration{"mir.essentia.wrong_owner",factory}};CHECK(rt::Registry::create(wrong,registry).code==rt::Code::InvalidArgument && registry==prior);
    rt::Session session;CHECK(registry->open("mir.aubio.fixture_continuing",{},limits,session).code==rt::Code::Ok);
    CHECK(registry->open("mir.unknown",{},limits,session).code==rt::Code::UnknownKind);
    CHECK(registry->open("mir.aubio.fixture_continuing",{{"fail",true}},limits,session).code==rt::Code::SourceRejected);
    std::array badtype{rt::NamedValue{"input",std::uint32_t(UINT32_MAX)}};CHECK(session.execute(badtype,rt::Event::Continue).error.code==rt::Code::InvalidArgument);
    CHECK(std::get<float>(session.execute(input(),rt::Event::Continue).outputs[0].value)==1);
    CHECK(registry->open("mir.aubio.fixture_continuing",{{"bad_axes",true}},limits,session).code==rt::Code::Ok);
    auto result=session.execute(input(),rt::Event::Continue);CHECK(result.error.code==rt::Code::InternalError && result.outputs.empty());
    CHECK(registry->open("mir.aubio.fixture_continuing",{},rt::Limits{0,100,20},session).code==rt::Code::Ok);CHECK(session.execute(input(),rt::Event::Continue).error.code==rt::Code::InvalidArgument);
}
struct Capture {unsigned calls=0;rt::Result last;};
void observe(void* context,const rt::MethodDescription& method,const rt::Result& result){auto& capture=*static_cast<Capture*>(context);CHECK(method.kind=="mir.aubio.fixture_continuing");++capture.calls;capture.last=result;}
void observation(){auto registry=::registry();rt::Session session;Capture capture;CHECK(registry->open("mir.aubio.fixture_continuing",{},limits,session).code==rt::Code::Ok);session.observe(observe,&capture);
    session.execute(input(),rt::Event::Continue);session.execute(input(-1),rt::Event::Continue);CHECK(capture.calls==2 && capture.last.error.code==rt::Code::SourceRejected && capture.last.outputs.empty());}
}
int main(int argc, char** argv) {
    return mir_test_cases::run(argc, argv, {
        {"--typed-transport-and-owned-clock", [] { types_and_transport(); }},
        {"--reset-recreate-and-eof", [] { lifecycle(); }},
        {"--atomic-refusal-and-observation", [] { atomicity_and_rejections(); observation(); }}
    });
}
