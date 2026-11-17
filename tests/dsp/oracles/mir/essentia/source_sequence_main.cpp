// Test-only complete native source lifetime; separate from one-shot batch Session policy.
#include "typed_capture_case.h"
#include "capture_sequence.h"
void sequence(int argc,char** argv) {
    const auto config=sequence_config(argc,argv);
    const auto create=[&](){return make_processor(config.method,config.parameters,{mir_fourier::make_native_kiss_backend(1048576)});};
    auto source=create();std::ofstream calls(config.prefix+".presence");unsigned call=0;
    for(const auto& step:sequence_steps(argv[4])) {
        if(step.action=="reset"){source->reset();calls<<call++<<" reset 0 0\n";continue;}
        if(step.action=="recreate"){source=create();calls<<call++<<" recreate 0 0\n";continue;}
        if(step.action=="eof"){calls<<call++<<" transport_close_no_source_API 0 0\n";continue;}
        const auto request=sequence_case(config.method,config.prefix+".call"+std::to_string(call),step.arguments);
        for(const auto& [name,value]:request.inputs)source->set_input(name,value);
        source->compute();write(request,*source);
        const auto description=source->description();calls<<call<<" compute 0 "<<description.outputs.size();
        for(const auto& name:description.outputs)calls<<' '<<name<<':'<<source->output(name).index();
        calls<<'\n';++call;
    }
}
int main(int argc,char** argv) {
    try{sequence(argc,argv);return 0;}
    catch(const mir_essentia_native::EssentiaException& error){std::cerr<<"EssentiaException: "<<error.what()<<'\n';return 20;}
    catch(const std::exception& error){std::cerr<<"ObserverFailure: "<<error.what()<<'\n';return 21;}
}
