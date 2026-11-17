#include "mir_test_cases.h"
#include <mir_native_execution/essentia_factory.h>
#include <native_kiss_backend.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
namespace {
namespace rt=mir_native_runtime;namespace es=mir_reference_ports::essentia;
void check(bool ok,int line){if(!ok){std::fprintf(stderr,"Essentia runtime check failed line %d\n",line);std::exit(1);}}
#define CHECK(x) check(bool(x),__LINE__)
struct Environment {
    es::ExecutionOptions options{mir_fourier::make_native_kiss_backend(65536)};
    std::shared_ptr<const rt::Registry> registry;
    Environment(){auto factory=mir_native_execution::make_essentia_reference_factory(options);auto registrations=mir_native_execution::essentia_reference_registrations(factory);
        CHECK(rt::Registry::create(registrations,registry).code==rt::Code::Ok);}
};
constexpr rt::Limits limits{200000,200000,8};
struct Capture {unsigned successes=0,errors=0;std::size_t output_elements=0;};
void observe(void* p,const rt::MethodDescription&,const rt::Result& result){auto& c=*static_cast<Capture*>(p);if(result.error.code!=rt::Code::Ok){++c.errors;return;}++c.successes;
    for(const auto& output:result.outputs){std::size_t n=0;CHECK(rt::value_elements(output.value,n));c.output_elements+=n;}}
void compare_tuning_output(const rt::Result& result,const es::NativeProcessor& direct,const std::string& name) {
    const auto field=std::find_if(result.outputs.begin(),result.outputs.end(),[&](const auto& output){return output.name==name;});
    CHECK(field!=result.outputs.end());
    CHECK(std::get<float>(field->value)==std::get<float>(direct.output(name)));
}
void continuing(Environment& environment){
    rt::Session session;CHECK(environment.registry->open("mir.essentia.tuning_frequency",{},limits,session).code==rt::Code::Ok);Capture captured;session.observe(observe,&captured);
    auto direct=es::make_processor("TuningFrequency",{},environment.options);std::array inputs{rt::NamedValue{"frequencies",rt::Float32Vector{443,886,1329}},rt::NamedValue{"magnitudes",rt::Float32Vector{1,.5f,.3f}}};
    for(unsigned step=0;step<4;++step){
        auto& frequencies=std::get<rt::Float32Vector>(inputs[0].value);frequencies[0]+=1;direct->set_input("frequencies",frequencies);direct->set_input("magnitudes",std::get<rt::Float32Vector>(inputs[1].value));direct->compute();
        signal_contracts::FrameStamp stamp;stamp.sequence=step;stamp.stream_id="tuning";
        auto result=session.execute(inputs,rt::Event::Continue,stamp);CHECK(result.error.code==rt::Code::Ok && result.outputs.size()==2);
        compare_tuning_output(result,*direct,"tuningFrequency");
        compare_tuning_output(result,*direct,"tuningCents");
    }
    CHECK(session.execute({},rt::Event::EndOfStream).outputs.empty());CHECK(session.execute(inputs,rt::Event::Continue).error.code==rt::Code::Closed);
    CHECK(session.reset_native().code==rt::Code::Ok);direct->reset();direct->set_input("frequencies",std::get<rt::Float32Vector>(inputs[0].value));direct->set_input("magnitudes",std::get<rt::Float32Vector>(inputs[1].value));direct->compute();
    auto restarted=session.execute(inputs,rt::Event::BatchComplete);
    CHECK(restarted.error.code==rt::Code::Ok && restarted.outputs.size()==2);
    compare_tuning_output(restarted,*direct,"tuningFrequency");
    compare_tuning_output(restarted,*direct,"tuningCents");
    CHECK(captured.successes==6 && captured.errors==1); // 4steps + emptyEOF + delegated resetstep; closed call observed
}
void melody(Environment& environment){
    rt::Float32Vector audio(11025);for(std::size_t i=0;i<audio.size();++i)audio[i]=.5f*std::sin(float(i)*2.f*3.14159265358979323846f*440.f/44100.f);
    auto direct=es::make_processor("PitchMelodia",{},environment.options);direct->set_input("signal",audio);direct->compute();
    rt::Session session;CHECK(environment.registry->open("mir.essentia.pitch_melodia",{},limits,session).code==rt::Code::Ok);Capture captured;session.observe(observe,&captured);
    std::array inputs{rt::NamedValue{"signal",audio}};CHECK(session.execute(inputs,rt::Event::Continue).error.code==rt::Code::InvalidArgument);
    signal_contracts::FrameStamp stamp;stamp.sample_count=audio.size();stamp.has_sample_interval=true;stamp.stream_id="source-native-melodia";
    auto result=session.execute(inputs,rt::Event::EndOfStream,stamp);CHECK(result.error.code==rt::Code::Ok && result.outputs.size()==2);
    CHECK(std::get<rt::Float32Vector>(result.outputs[0].value)==std::get<es::RealVector>(direct->output("pitch")));
    CHECK(std::get<rt::Float32Vector>(result.outputs[1].value)==std::get<es::RealVector>(direct->output("pitchConfidence")));
    CHECK(captured.output_elements>0 && result.stamp.view().sample_count==11025);CHECK(session.execute(inputs,rt::Event::EndOfStream).error.code==rt::Code::Closed);
    CHECK(session.recreate().code==rt::Code::Ok);CHECK(session.execute(inputs,rt::Event::BatchComplete).error.code==rt::Code::Ok);
    CHECK(environment.registry->open("mir.essentia.pitch_melodia",{{"sampleRate",rt::Float64Vector{44100}}},limits,session).code==rt::Code::SourceRejected);
}
}
int main(int argc, char** argv) {
    return mir_test_cases::run(argc, argv, {
        {"--tuning-continuity", [] { Environment environment; continuing(environment); }},
        {"--pitch-melodia-complete-batch", [] { Environment environment; melody(environment); }}
    });
}
