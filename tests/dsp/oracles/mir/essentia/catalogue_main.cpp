// Author default-construction catalogue. This is not numerical oracle parity.
#include "mir_reference_ports/essentia/native_processor.h"
#include "native_kiss_backend.h"
#include <iostream>
using namespace mir_reference_ports::essentia;
int main(int argc,char** argv) {
    std::size_t failures=0;
    const ExecutionOptions options{mir_fourier::make_native_kiss_backend(1048576)};
    const auto names=(argc==2 && std::string(argv[1])=="--stages") ? available_stages() : available_methods();
    for(const auto& name:names) {
        try {
            const auto stage=make_processor(name,{},options);
            const auto description=stage->description();
            std::cout<<name<<" inputs";
            for(const auto& port:description.inputs) std::cout<<" "<<port;
            std::cout<<" outputs";
            for(const auto& port:description.outputs) std::cout<<" "<<port;
            std::cout<<'\n';
        } catch(const std::exception& error) {
            std::cout<<name<<" ERROR "<<error.what()<<'\n';++failures;
        }
    }
    return failures ? 1 : 0;
}
