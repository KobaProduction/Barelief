#include <rhythm_reference_ports/pcm_onset_sequence.h>
#include <native_kiss_backend.h>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string_view>
#include <windows.h>
extern "C" {
#include "types.h"
#include "cvec.h"
#include "fvec.h"
#include "spectral/specdesc.h"
#include "onset/peakpicker.h"
#include "onset/onset.h"
}
namespace {
using namespace rhythm_reference_ports;
void check(bool ok,int line){if(!ok){std::fprintf(stderr,"source check failed line %d\n",line);std::exit(1);}}
#define CHECK(x) check(bool(x),__LINE__)
void same(float a,float b){if((std::isnan(a)&&std::isnan(b)) || a==b)return;CHECK(std::isfinite(a)&&std::isfinite(b));if(std::abs(a-b)>2e-6f+1e-5f*std::abs(a)){std::fprintf(stderr,"float mismatch original %.9g native %.9g\n",a,b);std::exit(2);}}
struct Api {
    HMODULE lib;
    explicit Api(const char* path):lib(LoadLibraryA(path)){CHECK(lib);}
    ~Api(){FreeLibrary(lib);}
    template<class T> T load(const char* name){auto p=GetProcAddress(lib,name);CHECK(p);return reinterpret_cast<T>(p);}
};
void descriptors(Api& api){
    const auto create=api.load<decltype(&new_aubio_specdesc)>("new_aubio_specdesc");const auto destroy=api.load<decltype(&del_aubio_specdesc)>("del_aubio_specdesc");
    const auto process=api.load<decltype(&aubio_specdesc_do)>("aubio_specdesc_do");
    constexpr std::array names{"energy","hfc","complex","phase","wphase","mkl","kl","specflux","specdiff"};
    const float nan=std::numeric_limits<float>::quiet_NaN(),inf=std::numeric_limits<float>::infinity();
    for(unsigned method=0;method<names.size();++method){
        auto* original=create(names[method],8);CHECK(original);PreparedOnsetDescriptor port;CHECK(port.prepare(5,OnsetRecipe(method)));
        std::array<float,5> norm{.2f,1,2,-.3f,4},phase{.1f,.4f,-.2f,2,-2};float expected=0,actual=0;fvec_t output{1,&expected};cvec_t input{5,norm.data(),phase.data()};
        for(unsigned step=0;step<6;++step){
            const bool hist=method==3 || method==4 || method==8;
            if(step>=3){if(hist){norm.fill(0);phase.fill(nan);}else{norm={nan,inf,-inf,-0.f,1};phase.fill(inf);}}
            else for(auto& value:phase)value+=float(step)*.11f;
            process(original,&input,&output);CHECK(port.process_source(norm,phase,actual));same(expected,actual);
        }
        destroy(original);
    }
    // Nonfinite phase is defined when gated to zero; a reached NaN histogram
    // index conversion is original UB and receives an explicit narrow refusal.
    PreparedOnsetDescriptor phase;CHECK(phase.prepare(5,OnsetRecipe::Phase));std::array<float,5> mag{},angle;angle.fill(nan);float out=71;
    CHECK(phase.process_source(mag,angle,out));same(0,out);mag.fill(1);out=71;CHECK(!phase.process_source(mag,angle,out));CHECK(out==71);
}
void picker(Api& api){
    const auto create=api.load<decltype(&new_aubio_peakpicker)>("new_aubio_peakpicker");const auto destroy=api.load<decltype(&del_aubio_peakpicker)>("del_aubio_peakpicker");
    const auto process=api.load<decltype(&aubio_peakpicker_do)>("aubio_peakpicker_do");const auto set=api.load<decltype(&aubio_peakpicker_set_threshold)>("aubio_peakpicker_set_threshold");
    const auto thresholded=api.load<decltype(&aubio_peakpicker_get_thresholded_input)>("aubio_peakpicker_get_thresholded_input");
    const float inf=std::numeric_limits<float>::infinity(),nan=std::numeric_limits<float>::quiet_NaN();
    for(float threshold:{.1f,0.f,-1.f,inf,-inf,nan}){
        auto* original=create();CHECK(original);CHECK(set(original,threshold)==0);PreparedAubioPeakPicker port;CHECK(port.prepare_source() && port.set_threshold_source(threshold));
        float value=0,expected=0;fvec_t input{1,&value},output{1,&expected};AdaptivePeakObservation actual;
        for(unsigned step=0;step<24;++step){value=step<12?float(step%5==0)*3.f:step==12?inf:step==16?nan:float(step%3);process(original,&input,&output);
            CHECK(port.process_source(value,actual));same(expected,actual.position);same(thresholded(original)->data[0],actual.thresholded);}
        destroy(original);
    }
}
void source_clocks(){
    PreparedOnsetDecision native,strict;OnsetDecisionConfig config;config.hop_samples=1u<<30;config.delay_samples=0;config.minimum_interval_samples=0;
    CHECK(native.prepare(config) && strict.prepare(config));OnsetDecision a,b;
    for(unsigned i=0;i<4;++i){CHECK(native.process_source(0,true,a));CHECK(strict.process(0,true,b));}
    CHECK(native.process_source(1.f/float(config.hop_samples),false,a));CHECK(strict.process(1.f/float(config.hop_samples),false,b));
    CHECK(a.sample==1 && b.sample==UINT64_C(4294967297));
    config.hop_samples=2;config.delay_samples=8;CHECK(native.prepare(config));CHECK(native.last_sample_source()==UINT32_MAX-7);
    const auto last=native.last_sample_source();CHECK(!native.process_source(std::numeric_limits<float>::infinity(),false,a));CHECK(native.last_sample_source()==last);
    CHECK(native.process_source(std::numeric_limits<float>::infinity(),true,a));CHECK(a.peak_position==0);
}
void pcm(Api& api){
    const auto create=api.load<decltype(&new_aubio_onset)>("new_aubio_onset");const auto destroy=api.load<decltype(&del_aubio_onset)>("del_aubio_onset");
    const auto process=api.load<decltype(&aubio_onset_do)>("aubio_onset_do");const auto getlast=api.load<decltype(&aubio_onset_get_last)>("aubio_onset_get_last");
    const auto getdesc=api.load<decltype(&aubio_onset_get_descriptor)>("aubio_onset_get_descriptor");const auto reset=api.load<decltype(&aubio_onset_reset)>("aubio_onset_reset");
    auto* original=create("hfc",8,2,8);CHECK(original);auto provider=mir_fourier::make_native_kiss_backend(8);PcmOnsetSequenceConfig config;config.spectrum.window_samples=8;config.spectrum.hop_samples=2;config.sample_rate=8;
    PreparedPcmOnsetSequence port;CHECK(port.prepare_source(config,provider.get()));CHECK(port.last_onset_sample_source()==getlast(original));
    std::array<float,2> values{};float expected=0;fvec_t input{2,values.data()},output{1,&expected};PcmOnsetObservation actual;
    for(unsigned step=0;step<16;++step){
        values={std::sin(float(2*step)),std::sin(float(2*step+1))};if(step>=8)values[0]=std::numeric_limits<float>::quiet_NaN();
        if(step==6){reset(original);port.reset();CHECK(port.last_onset_sample_source()==getlast(original));}
        process(original,&input,&output);CHECK(port.process_hop_source(values,actual));same(expected,actual.onset.peak_position);same(getdesc(original),actual.descriptor);CHECK(port.last_onset_sample_source()==getlast(original));
    }
    destroy(original);
}void source_time_profile(Api& api){
    const auto create=api.load<decltype(&new_aubio_onset)>("new_aubio_onset");const auto destroy=api.load<decltype(&del_aubio_onset)>("del_aubio_onset");
    const auto delay=api.load<decltype(&aubio_onset_get_delay)>("aubio_onset_get_delay");const auto interval=api.load<decltype(&aubio_onset_get_minioi)>("aubio_onset_get_minioi");
    const auto set_delay=api.load<decltype(&aubio_onset_set_delay_s)>("aubio_onset_set_delay_s");const auto set_interval=api.load<decltype(&aubio_onset_set_minioi_s)>("aubio_onset_set_minioi_s");
    auto* original=create("complex",32,25,8);CHECK(original);auto provider=mir_fourier::make_native_kiss_backend(32);PcmOnsetSequenceConfig config;
    config.method=OnsetRecipe::Complex;config.spectrum.window_samples=32;config.spectrum.hop_samples=25;config.sample_rate=8;PreparedPcmOnsetSequence port;
    CHECK(port.prepare_source(config,provider.get()));CHECK(delay(original)==114 && port.delay_samples_source()==delay(original));
    CHECK(set_interval(original,-.0625f)==0 && port.set_minimum_interval_seconds_source(-.0625f));CHECK(interval(original)==0 && port.minimum_interval_samples_source()==0);
    CHECK(set_delay(original,-.03125f)==0 && port.set_delay_seconds_source(-.03125f));CHECK(delay(original)==0 && port.delay_samples_source()==0);
    CHECK(!port.set_delay_seconds_source(-.125f) && port.delay_samples_source()==0); // original reached cast UB is not executed
    OnsetDecisionConfig timing;CHECK(onset_decision_parameters_source(OnsetRecipe::FrequencyContent,243863,44100,timing));CHECK(timing.delay_samples==1048610);
    CHECK(port.apply_default_parameters_source(OnsetRecipe::Complex) && port.delay_samples_source()==114);
    CHECK(!port.prepare_source(config,nullptr));CHECK(port.delay_samples_source()==114); // unsupported backend refusal is atomic
    destroy(original);
}

}
int main(int argc,char** argv){CHECK(argc==2 || argc==3);Api original(argv[1]);
    const bool timing=argc==3 && std::string_view(argv[2])=="timing";
    if(!timing){descriptors(original);picker(original);}
    if(argc==2 || timing){source_clocks();source_time_profile(original);pcm(original);}
    std::puts("MIR native source: scoped descriptors/picker when selected, sourceIEEE onset/reset, UInt32 wrap/cast guards, strictC99 ROUND(-.5) and Double default-delay boundaries PASS");}
