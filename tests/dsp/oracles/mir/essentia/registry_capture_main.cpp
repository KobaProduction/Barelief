// Test-only actual cold Registry/Session capture; no algorithm implementations.
#include "typed_capture_case.h"
#include <mir_native_execution/reference_registry.h>
#include <native_pocketfft_service.h>
#include "capture_sequence.h"
namespace {
namespace rt=mir_native_runtime;
void require_ok(const rt::Error& error) {
    if(error.code==rt::Code::SourceRejected)throw rt::SourceError(error.source_class,error.message);
    if(error.code!=rt::Code::Ok)throw std::runtime_error(error.message);
}
rt::Settings settings(const Parameters& values) {
    rt::Settings result;
    for(const auto& [name,value]:values)
        result.emplace(name,std::visit([](const auto& item)->rt::Value{return item;},value));
    return result;
}
rt::Session open_source(const Case& config) {
    std::shared_ptr<const rt::Registry> registry;
    require_ok(mir_native_execution::make_reference_registry(mir_fourier::make_native_kiss_backend(1048576),
        mir_fourier::make_pocketfft_native_service(1048576),registry));
    rt::Session session;
    for(const auto& entry:registry->catalogue()) {
        if(entry.library!="essentia" || entry.source_name!=config.method)continue;
        require_ok(registry->open(entry.kind,settings(config.parameters),{4000000,4000000,16},session));
        return session;
    }
    throw std::runtime_error("Essentia method has no executable registration");
}
std::vector<rt::NamedValue> transport(const Case& config) {
    std::vector<rt::NamedValue> values;
    for(const auto& [name,value]:config.inputs)
        values.push_back({name,std::visit([](const auto& item)->rt::Value{return item;},value)});
    return values;
}
void save_outputs(const rt::Result& result,const std::string& prefix) {
    mir_observer_v2::Writer writer(prefix);
    for(const auto& output:result.outputs)std::visit([&](const auto& item) {
        using T=std::decay_t<decltype(item)>;
        if constexpr(std::is_same_v<T,ComplexVector>)write_complex(writer,output.name,item);
        else if constexpr(std::is_constructible_v<Value,T>)writer.write(output.name,item);
        else throw std::runtime_error("Unsupported exact registry capture type");
    },output.value);
    writer.finish();
}
void membership(std::ofstream& out,unsigned call,const rt::Result& result) {
    out<<call<<' '<<static_cast<unsigned>(result.event)<<' '<<static_cast<unsigned>(result.error.code)<<' '<<result.outputs.size();
    for(const auto& value:result.outputs)out<<' '<<value.name<<':'<<rt::value_type_name(rt::value_type(value.value));
    out<<'\n';
}
bool reset_session(rt::Session& session,std::string_view action,std::ofstream& calls,unsigned& call) {
    if(action=="reset")require_ok(session.reset_native());
    else if(action=="recreate")require_ok(session.recreate());
    else return false;
    calls<<call++<<' '<<action<<" 0 0\n";
    return true;
}
void sequence(int argc,char** argv) {
    const auto config=sequence_config(argc,argv);
    auto session=open_source(config);
    std::ofstream calls(config.prefix+".presence");unsigned call=0;
    for(const auto& step:sequence_steps(argv[4])) {
        if(reset_session(session,step.action,calls,call))continue;
        const auto inputs=transport(sequence_case(config.method,config.prefix,step.arguments));
        const auto result=session.execute(inputs,step.action=="eof"?rt::Event::EndOfStream:rt::Event::Continue);
        membership(calls,call,result);
        require_ok(result.error);
        if(step.action!="eof")save_outputs(result,config.prefix+".call"+std::to_string(call));
        ++call;
    }
}
void run(const Case& config) {
    auto session=open_source(config);
    const auto inputs=transport(config);
    const auto result=session.execute(inputs,rt::Event::BatchComplete);
    std::ofstream calls(config.prefix+".presence");membership(calls,0,result);
    require_ok(result.error);
    save_outputs(result,config.prefix);
    if(session.description().mode==rt::Mode::ContinuingStream)membership(calls,1,session.execute({},rt::Event::EndOfStream));
}
}
int main(int argc,char** argv) {
    try {if(argc>1 && std::string(argv[1])=="sequence")sequence(argc,argv);else run(parse(argc,argv));return 0;}
    catch(const mir_native_runtime::SourceError& error){std::cerr<<error.source_class()<<": "<<error.what()<<'\n';return 20;}
    catch(const std::exception& error){std::cerr<<"ObserverFailure: "<<error.what()<<'\n';return 21;}
}
