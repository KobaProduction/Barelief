// Test-only local native Float32 window/FFT probe, no detector substitution.
#include "native_internal.h"
#include "typed_observer_io.h"
#include "typed_observer_writer.h"
#include "observer_matrix.h"
#include <iostream>
using namespace mir_classical_ports::aubio::detail;
struct Probe {
    fvec_t history,windowed;fvec_t* window;cvec_t spectrum;aubio_fft_t* fft;
    std::vector<std::vector<float>> histories,weighted,norms,phases;
    explicit Probe(unsigned n):history(n),windowed(n),window(new_aubio_window("hanning",n)),spectrum(n),fft(new_aubio_fft(n)){}
    ~Probe(){del_fvec(window);del_aubio_fft(fft);}
    void step(std::span<const float> hop){
        std::move(history.data+hop.size(),history.data+history.length,history.data);
        std::copy(hop.begin(),hop.end(),history.data+history.length-hop.size());
        for(unsigned i=0;i<history.length;++i)windowed.data[i]=window->data[i]*history.data[i];
        aubio_fft_do(fft,&windowed,&spectrum);
        histories.emplace_back(history.data,history.data+history.length);weighted.emplace_back(windowed.data,windowed.data+windowed.length);
        norms.emplace_back(spectrum.norm,spectrum.norm+spectrum.length);phases.emplace_back(spectrum.phas,spectrum.phas+spectrum.length);
    }
    void write(const std::string& prefix){
        {mir_observer_v2::Writer w(prefix);w.write("window",window->storage);w.finish();}
        mir_classical_observer::matrix(prefix,"history",histories,history.length);mir_classical_observer::matrix(prefix,"windowed",weighted,history.length);
        mir_classical_observer::matrix(prefix,"norm",norms,spectrum.length);mir_classical_observer::matrix(prefix,"phase",phases,spectrum.length);
    }
};
int main(int argc,char** argv){
    try{
        if(argc!=6)throw std::runtime_error("N H FRAMES INPUT_F32 PREFIX");
        unsigned n=std::stoul(argv[1]),h=std::stoul(argv[2]),frames=std::stoul(argv[3]);auto pcm=mir_observer::read_vector<float>(argv[4]);
        if(!h || h>n || frames>pcm.size()/h)throw std::runtime_error("invalid probe shape");
        Probe p(n);for(unsigned i=0;i<frames;++i)p.step({pcm.data()+i*h,h});p.write(argv[5]);return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 21;}
}
