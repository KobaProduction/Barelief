// Test-only native Gist local C++ pipeline observer (GPL-3.0+).
#include <mir_classical_ports/gist/pipeline.h>
#include <native_kiss_backend.h>
#include "typed_observer_io.h"
#include "typed_observer_writer.h"
#include <map>
#include <iostream>
namespace {
template<class T> struct Observation {
    std::map<std::string,std::vector<T>> features;std::vector<std::vector<T>> spectrum;
    void append(mir_classical_ports::gist::Pipeline<T>& gist){
        features["rootMeanSquare"].push_back(gist.rootMeanSquare());features["peakEnergy"].push_back(gist.peakEnergy());features["zeroCrossingRate"].push_back(gist.zeroCrossingRate());
        features["spectralCentroid"].push_back(gist.spectralCentroid());features["spectralCrest"].push_back(gist.spectralCrest());features["spectralFlatness"].push_back(gist.spectralFlatness());
        features["spectralRolloff"].push_back(gist.spectralRolloff());features["spectralKurtosis"].push_back(gist.spectralKurtosis());features["energyDifference"].push_back(gist.energyDifference());
        features["spectralDifference"].push_back(gist.spectralDifference());features["spectralDifferenceHWR"].push_back(gist.spectralDifferenceHWR());features["complexSpectralDifference"].push_back(gist.complexSpectralDifference());
        features["highFrequencyContent"].push_back(gist.highFrequencyContent());features["pitch"].push_back(gist.pitch());
    }
    void step(mir_classical_ports::gist::Pipeline<T>& gist,std::span<const T> frame){if(!gist.process(frame))throw std::runtime_error("native process failure");spectrum.push_back(gist.getMagnitudeSpectrum());append(gist);}
    void write(const char* prefix){mir_observer_v2::Writer writer(prefix);for(const auto& item:features)writer.write(item.first,item.second);writer.write("magnitudeSpectrum",spectrum);writer.finish();}
};
template<class T> void execute(int n,int fs,const std::vector<T>& pcm,const char* prefix){
    auto provider=mir_fourier::make_native_kiss_backend(n);mir_classical_ports::gist::Pipeline<T> gist(n,fs,*provider);Observation<T> observation;
    for(std::size_t pos=0;pos<pcm.size();pos+=n)observation.step(gist,{pcm.data()+pos,std::size_t(n)});observation.write(prefix);
}
template<class T> int capture(int argc,char** argv){
    try{
        if(argc!=5)throw std::runtime_error("N FS INPUT PREFIX");int n=std::stoi(argv[1]),fs=std::stoi(argv[2]);auto pcm=mir_observer::read_vector<T>(argv[3]);
        if(n<1 || pcm.size()%n)throw std::runtime_error("whole original frames required");execute(n,fs,pcm,argv[4]);return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 21;}
}
}
int main(int argc,char** argv){if(argc!=6)return 21;std::string precision(argv[1]);if(precision=="float32")return capture<float>(argc-1,argv+1);if(precision=="float64")return capture<double>(argc-1,argv+1);return 21;}
