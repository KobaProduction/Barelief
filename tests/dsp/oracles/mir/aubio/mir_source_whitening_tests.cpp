#include <rhythm_reference_ports/spectral_whitening.h>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <windows.h>
extern "C" {
#include "types.h"
#include "cvec.h"
#include "spectral/awhitening.h"
}
namespace {
using namespace rhythm_reference_ports;
void check(bool v){if(!v)std::abort();}
bool equal(float a,float b){return (std::isnan(a)&&std::isnan(b)) || std::bit_cast<unsigned>(a)==std::bit_cast<unsigned>(b);}
struct Original {
    HMODULE library;decltype(&new_aubio_spectral_whitening) create;decltype(&del_aubio_spectral_whitening) destroy;
    decltype(&aubio_spectral_whitening_set_relax_time) relax;decltype(&aubio_spectral_whitening_set_floor) floor;
    decltype(&aubio_spectral_whitening_reset) reset;decltype(&aubio_spectral_whitening_do) process;
    explicit Original(const char* path):library(LoadLibraryA(path)){
        check(bool(library));create=load<decltype(create)>("new_aubio_spectral_whitening");destroy=load<decltype(destroy)>("del_aubio_spectral_whitening");
        relax=load<decltype(relax)>("aubio_spectral_whitening_set_relax_time");floor=load<decltype(floor)>("aubio_spectral_whitening_set_floor");
        reset=load<decltype(reset)>("aubio_spectral_whitening_reset");process=load<decltype(process)>("aubio_spectral_whitening_do");
    }
    template<class T>T load(const char* n){auto p=GetProcAddress(library,n);check(bool(p));return reinterpret_cast<T>(p);}
    ~Original(){FreeLibrary(library);}
};
void native_case(Original& api,float relax,float floor){
    auto* original=api.create(8,2,8);check(bool(original));PreparedSpectralWhitening port;SpectralWhiteningConfig c;c.frame_period_s=.25f;
    check(port.prepare_source(5,c));check(api.relax(original,relax)==0 && api.floor(original,floor)==0);
    check(port.set_relax_time_source(relax) && port.set_floor_source(floor));
    std::array<float,8> input{-.5f,-0.f,+0.f,std::numeric_limits<float>::infinity(),-std::numeric_limits<float>::infinity(),1,2,3},a{},b{},phase{};
    for(unsigned step=0;step<5;++step){
        if(step==2){api.reset(original);port.reset();input[0]=std::numeric_limits<float>::quiet_NaN();}
        a=input;const auto count=step==0?0u:step==1?3u:8u;cvec_t grain{count,a.data(),phase.data()};api.process(original,&grain);
        check(port.process_source(std::span(input).first(count),std::span(b).first(count)));
        for(unsigned i=0;i<count;++i)check(equal(a[i],b[i]));input[1]=float(step)-1;
    }
    api.destroy(original);
}
void strict_and_alias(){
    PreparedSpectralWhitening p;check(p.prepare(3));std::array<float,3> negative{-1,2,3},nan{1,std::numeric_limits<float>::quiet_NaN(),3},out{71,72,73};
    check(!p.set_relax_time(0) && !p.set_floor(-1) && !p.process(negative,out) && !p.process(nan,out));check(out[0]==71);
    check(p.set_floor_source(std::numeric_limits<float>::quiet_NaN()));check(!p.process(negative,out));
    std::array<float,4> overlap{1,2,3,4};check(!p.process_source(std::span(overlap).first(3),std::span(overlap).subspan(1,3)));check(overlap[0]==1 && overlap[1]==2);
    PreparedSpectralWhitening q;check(q.prepare_source(3));check(q.copy_state_from(p));check(std::isnan(q.floor()));
}
}
int main(int argc,char** argv){check(argc==2);Original original(argv[1]);const float inf=std::numeric_limits<float>::infinity(),nan=std::numeric_limits<float>::quiet_NaN();
    for(float relax:{250.f,0.f,-1.f,inf,-inf,nan})for(float floor:{.0001f,0.f,-0.f,-1.f,inf,-inf,nan})native_case(original,relax,floor);
    strict_and_alias();std::puts("MIR source whitening: 42 pinned-original IEEE control/state/prefix sequences, strict refusal and alias safety PASS");}
