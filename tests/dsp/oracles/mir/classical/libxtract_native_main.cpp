// Test-only observer for all local LibXtract components, native Double and statuses.
#include <mir_classical_ports/libxtract/features.h>
#include <mir_classical_ports/libxtract/pipeline.h>
#include "typed_observer_io.h"
#include "typed_observer_writer.h"
#include <map>
#include <iostream>
#include <sstream>
#include <iomanip>
using namespace mir_classical_ports::libxtract;
namespace {
using Function=int(*)(const double*,int,const void*,double*);
const std::map<std::string,Function> functions={
    {"peak_spectrum",xtract_peak_spectrum},{"harmonic_spectrum",xtract_harmonic_spectrum},
    {"flatness",xtract_flatness},{"flatness_db",xtract_flatness_db},{"tonality",xtract_tonality},
    {"noisiness",xtract_noisiness},{"spectral_centroid",xtract_spectral_centroid},{"spread",xtract_spread},
    {"rolloff",xtract_rolloff},{"spectral_slope",xtract_spectral_slope},{"spectral_entropy",xtract_spectral_entropy},
    {"spectral_inharmonicity",xtract_spectral_inharmonicity},{"tristimulus_1",xtract_tristimulus_1},
    {"tristimulus_2",xtract_tristimulus_2},{"tristimulus_3",xtract_tristimulus_3},{"smoothness",xtract_smoothness},
    {"hps",xtract_hps},{"f0",xtract_f0},{"mcleod_f0",xtract_mcleod_f0}};
std::size_t output_size(std::string_view method,std::size_t n){if(method=="peak_spectrum")return 2*n;if(method=="harmonic_spectrum")return n;return 1;}
int call(PcmPipeline& state,const std::string& method,const std::vector<double>& data,const void* argv,double* out){
    if(method=="failsafe_f0")return state.failsafe_f0(data.data(),int(data.size()),argv,out);
    if(method=="wavelet_f0")return state.wavelet_f0(data.data(),int(data.size()),argv,out);return functions.at(method)(data.data(),int(data.size()),argv,out);
}
void write(const std::string& prefix,const std::vector<double>& output,std::int32_t status){
    mir_observer_v2::Writer writer(prefix);if(output.size()==1)writer.write("result",output[0]);else writer.write("result",output);writer.write("status",status);writer.finish();
}
void observe(PcmPipeline& state,const std::string& method,const std::string& data_path,const std::string& argv_path,const std::string& prefix){
    auto data=mir_observer::read_vector<double>(data_path);std::vector<double> args;if(argv_path!="-")args=mir_observer::read_vector<double>(argv_path);
    const void* argv=args.empty()?nullptr:args.data();std::vector<double> output(output_size(method,data.size()));auto status=call(state,method,data,argv,output.data());write(prefix,output,status);
}
void observe_row(PcmPipeline& state,const std::string& line){
    std::istringstream row(line);std::string method,data,args,prefix;row>>method>>std::quoted(data)>>std::quoted(args)>>std::quoted(prefix);
    if(!row)throw std::runtime_error("invalid batch row");observe(state,method,data,args,prefix);
}
void batch(PcmPipeline& state,const char* path){std::ifstream list(path);if(!list)throw std::runtime_error("batch list missing");std::string line;while(std::getline(list,line))observe_row(state,line);}
}
int main(int argc,char** argv){
    try{
        PcmPipeline state;state.initialize_spectrum(1024);state.initialize_wavelet();
        if(argc==5){observe(state,argv[1],argv[2],argv[3],argv[4]);return 0;}
        if(argc!=3 || std::string(argv[1])!="batch")throw std::runtime_error("METHOD DATA_F64 ARGV_F64_OR_DASH PREFIX | batch LIST");batch(state,argv[2]);return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 21;}
}
