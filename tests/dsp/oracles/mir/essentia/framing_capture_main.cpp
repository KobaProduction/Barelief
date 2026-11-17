// Test-only source-native frame recipe trace, including the empty terminal sentinel.
#include "typed_capture_case.h"
void frames(const Case& config) {
    auto source=make_processor("FrameCutter.native_noise",config.parameters,{mir_fourier::make_native_kiss_backend(1048576)});
    for(const auto& [name,value]:config.inputs)source->set_input(name,value);
    RealMatrix result;std::ofstream presence(config.prefix+".presence");unsigned call=0;
    for(;;) {
        source->compute();const auto frame=std::get<RealVector>(source->output("frame"));
        presence<<call++<<" compute 0 1 frame:4 size:"<<frame.size()<<'\n';
        if(frame.empty())break;result.push_back(frame);
    }
    mir_observer_v2::Writer writer(config.prefix);writer.write("frame",result);writer.finish();
}
int main(int argc,char** argv) {
    try{frames(parse(argc,argv));return 0;}
    catch(const mir_essentia_native::EssentiaException& error){std::cerr<<"EssentiaException: "<<error.what()<<'\n';return 20;}
    catch(const std::exception& error){std::cerr<<"ObserverFailure: "<<error.what()<<'\n';return 21;}
}
