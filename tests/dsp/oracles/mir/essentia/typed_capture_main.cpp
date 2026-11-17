#include "typed_capture_case.h"
int main(int argc,char** argv) {
    try {
        const auto config=parse(argc,argv);
        auto stage=make_processor(config.method,config.parameters,
            {mir_fourier::make_native_kiss_backend(1048576)});
        for(const auto& [name,value]:config.inputs) stage->set_input(name,value);
        stage->compute();write(config,*stage);return 0;
    } catch(const mir_essentia_native::EssentiaException& error) {
        std::cerr<<"EssentiaException: "<<error.what()<<'\n';return 20;
    } catch(const std::exception& error) {
        std::cerr<<"ObserverFailure: "<<error.what()<<'\n';return 21;
    }
}
