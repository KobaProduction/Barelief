// Test-only full Rubber Band curve/classifier observation, including native reset.
#include <mir_classical_ports/rubber_band/analysis.h>
#include "typed_observer_io.h"
#include "typed_observer_writer.h"
#include <iostream>
#ifndef MIR_CLASSIFIER_SAMPLE_TYPE
#define MIR_CLASSIFIER_SAMPLE_TYPE double
#endif
namespace {
using ClassifierSample=MIR_CLASSIFIER_SAMPLE_TYPE;
using Classifier=mir_classical_ports::rubber_band::BasicBinClassifier<ClassifierSample>;
using namespace mir_classical_ports::rubber_band;
struct Observation {
    int bins;PercussiveAudioCurve curve64,curve32;Classifier classifier;
    std::vector<double> p64;std::vector<float> p32;std::vector<std::vector<std::int32_t>> classes;
    Observation(int n,int fs,int lag):bins(n/2+1),curve64({fs,n}),curve32({fs,n}),classifier({bins,5,lag,5,2.,2.}){}
    void classify(const double* input){
        std::vector<ClassifierSample> native(input,input+bins);std::vector<Classifier::Classification> results(bins);classifier.classify(native.data(),results.data());std::vector<std::int32_t> row;
        for(auto value:results)row.push_back(static_cast<std::int32_t>(value));classes.push_back(row);
    }
    void step(const double* input){std::vector<float> f(input,input+bins);p64.push_back(curve64.processDouble(input,256));p32.push_back(curve32.processFloat(f.data(),256));classify(input);}
    void reset(){curve64.reset();curve32.reset();classifier.reset();}
    void write(const char* prefix){mir_observer_v2::Writer writer(prefix);writer.write("percussiveDouble",p64);writer.write("percussiveFloat",p32);writer.write("classification",classes);writer.finish();}
};
void execute(int n,int fs,int lag,const std::vector<double>& mag,const char* prefix){
    Observation observation(n,fs,lag);for(std::size_t pos=0;pos<mag.size();pos+=observation.bins)observation.step(mag.data()+pos);
    observation.reset();observation.step(mag.data());observation.write(prefix);
}
}
int main(int argc,char** argv){
    try{
        if(argc!=6)throw std::runtime_error("N FS LAG INPUT_F64 PREFIX");int n=std::stoi(argv[1]),fs=std::stoi(argv[2]),lag=std::stoi(argv[3]);auto mag=mir_observer::read_vector<double>(argv[4]);
        if(n<=0 || mag.empty() || mag.size()%std::size_t(n/2+1))throw std::runtime_error("whole source spectrum columns required");execute(n,fs,lag,mag,argv[5]);return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 21;}
}
