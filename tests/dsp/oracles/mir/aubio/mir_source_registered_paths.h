#pragma once
#include <mir_classical_bindings/factories.h>
#include <mir_native_runtime/registry.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <cstdio>
#include <memory>
extern "C" {
#include "types.h"
#include "fvec.h"
#include "cvec.h"
#include "spectral/specdesc.h"
#include "onset/onset.h"
}

namespace source_registered {
namespace native=mir_native_runtime;
using native::Float32Vector;

struct RoutePeer {
    virtual ~RoutePeer()=default;
    virtual void open(const native::MethodDescription& schema)=0;
    virtual mir_native_runtime::Result observe(unsigned frame,const native::MethodDescription& schema,
        std::span<const native::NamedValue> values,native::Event event,native::Session& port)=0;
};

inline native::Result observe(RoutePeer* peer,unsigned frame,native::Session& port,
                              std::span<const native::NamedValue> values,native::Event event){
    if(peer)return peer->observe(frame,port.description(),values,event,port);
    return port.execute(values,event);
}

inline void require(bool ok,const char* message){
    if(!ok)throw std::runtime_error(message);
}
inline void same(float expected,float actual){
    if(expected==actual || (std::isnan(expected) && std::isnan(actual)))return;
    require(std::isfinite(expected) && std::isfinite(actual) &&
        std::abs(expected-actual)<=2e-6f+1e-5f*std::abs(expected),"source Float32 output differs");
}

struct Metrics {
    std::array<double,6> maximum{};
    std::array<unsigned,6> finite{};

    void compare(std::size_t field,float expected,float actual) {
        same(expected,actual);
        if(std::isfinite(expected)){
            maximum[field]=std::max(maximum[field],std::abs(double(expected)-double(actual)));
            ++finite[field];
        }
    }

    void report(const native::MethodDescription& schema) const {
        for(std::size_t i=0;i<schema.outputs.size();++i){
            std::printf("METRIC %s %s %u %.17g\n",schema.kind.c_str(),schema.outputs[i].name.c_str(),finite[i],maximum[i]);
        }
    }
};
inline native::Session session(const native::Registry& registry,std::string kind,unsigned frame,unsigned hop,unsigned rate){
    native::Session state;
    const native::Settings controls{{"frame_size",std::uint32_t(frame)},{"hop_size",std::uint32_t(hop)},{"sample_rate",std::uint32_t(rate)}};
    require(registry.open(kind,controls,{4096,4096,8},state).code==native::Code::Ok,"registered Aubio route did not open");
    return state;
}
inline float field(const native::Result& result,std::size_t i,std::string_view name){
    require(i<result.outputs.size() && result.outputs[i].name==name,"defined output port missing");
    return std::get<float>(result.outputs[i].value);
}
template<class Api> struct OnsetApi {
    decltype(&new_aubio_onset) construct;
    decltype(&del_aubio_onset) destroy;
    decltype(&aubio_onset_do) advance;
    decltype(&aubio_onset_reset) reset;
    decltype(&aubio_onset_get_descriptor) descriptor;
    decltype(&aubio_onset_get_thresholded_descriptor) thresholded;
    decltype(&aubio_onset_get_last) sample;
    decltype(&aubio_onset_get_last_s) seconds;
    decltype(&aubio_onset_get_last_ms) milliseconds;
    explicit OnsetApi(Api& api):
        construct(api.template load<decltype(construct)>("new_aubio_onset")),
        destroy(api.template load<decltype(destroy)>("del_aubio_onset")),
        advance(api.template load<decltype(advance)>("aubio_onset_do")),
        reset(api.template load<decltype(reset)>("aubio_onset_reset")),
        descriptor(api.template load<decltype(descriptor)>("aubio_onset_get_descriptor")),
        thresholded(api.template load<decltype(thresholded)>("aubio_onset_get_thresholded_descriptor")),
        sample(api.template load<decltype(sample)>("aubio_onset_get_last")),
        seconds(api.template load<decltype(seconds)>("aubio_onset_get_last_s")),
        milliseconds(api.template load<decltype(milliseconds)>("aubio_onset_get_last_ms")){}
};

inline float changing_sample(double time){
    constexpr std::array<double,6> frequencies{122,166,212,268,322,396};
    double result=0;
    for(std::size_t i=0;i<frequencies.size();++i)
        result+=.11*std::sin(2*std::numbers::pi*(frequencies[i]*time+double(i+1)*15*time*time));
    return float(result);
}
inline Float32Vector pcm(unsigned frame){
    Float32Vector samples(128);
    if(frame%7>=4)return samples;
    for(std::size_t i=0;i<samples.size();++i)
        samples[i]=changing_sample(double(frame*samples.size()+i)/44100.);
    return samples;
}
template<class Api> void onset_packet(const OnsetApi<Api>& source,aubio_onset_t* original,native::Session& port,
                                     unsigned frame,RoutePeer* peer,Metrics& errors){
    auto samples=pcm(frame);
    float position=0;
    fvec_t in{uint_t(samples.size()),samples.data()},out{1,&position};
    source.advance(original,&in,&out);
    const std::array values{native::NamedValue{"pcm",samples}};
    const auto got=observe(peer,frame,port,values,native::Event::Continue);
    require(got.error.code==native::Code::Ok && got.outputs.size()==6,"registered onset output shape");
    const float actual=field(got,0,"onset");
    require((actual>0)==(position>0),"onset event presence");
    errors.compare(0,position,actual);
    errors.compare(1,source.descriptor(original),field(got,1,"descriptor"));
    errors.compare(2,source.thresholded(original),field(got,2,"thresholded"));
    require(got.outputs[3].name=="last_sample" && std::get<std::uint32_t>(got.outputs[3].value)==source.sample(original),
        "onset UInt32 sample clock");
    ++errors.finite[3];
    errors.compare(4,source.seconds(original),field(got,4,"last_seconds"));
    errors.compare(5,source.milliseconds(original),field(got,5,"last_milliseconds"));
}

inline void finish_onset(native::Session& port,const char* method,const Metrics& errors) {
    const auto eof=port.execute({},native::Event::EndOfStream);
    require(eof.error.code==native::Code::Ok && eof.outputs.empty(),"onset must not synthesize an EOF frame");
    std::printf("PASS mir.aubio.onset.%s 42x6 ports\n",method);
    errors.report(port.description());
}

template<class Api> void onset(const OnsetApi<Api>& source,const native::Registry& registry,const char* method,
                              RoutePeer* peer=nullptr){
    auto* raw=source.construct(method,512,128,44100);
    require(raw,"original Aubio onset constructor rejected defined geometry");
    auto original=std::unique_ptr<aubio_onset_t,decltype(source.destroy)>(raw,source.destroy);
    auto port=session(registry,"mir.aubio.onset."+std::string(method),512,128,44100);
    if(peer)peer->open(port.description());
    Metrics errors;
    for(unsigned frame=0;frame<42;++frame){
        if(frame==21){
            source.reset(raw);
            require(port.reset_native().code==native::Code::Ok,"onset native reset");
        }
        onset_packet(source,raw,port,frame,peer,errors);
    }
    finish_onset(port,method,errors);
}

template<class Api> struct DescriptorApi {
    decltype(&new_aubio_specdesc) construct;
    decltype(&del_aubio_specdesc) destroy;
    decltype(&aubio_specdesc_do) advance;
    explicit DescriptorApi(Api& api):
        construct(api.template load<decltype(construct)>("new_aubio_specdesc")),
        destroy(api.template load<decltype(destroy)>("del_aubio_specdesc")),
        advance(api.template load<decltype(advance)>("aubio_specdesc_do")){}
};
inline Float32Vector spectrum(unsigned step,bool phase){
    Float32Vector row(257);
    for(std::size_t i=0;i<row.size();++i){
        const auto val=changing_sample(.0003*double(i)+.0001*step);
        row[i]=phase?val:.03f+std::abs(val);
    }
    return row;
}
template<class Api> void descriptor_packet(const DescriptorApi<Api>& source,aubio_specdesc_t* original,
                       native::Session& port,unsigned step,bool stat,RoutePeer* peer,Metrics& errors){
    auto mag=spectrum(step,false),phase=spectrum(step,true);
    cvec_t in{uint_t(mag.size()),mag.data(),phase.data()};
    float expected=0;
    fvec_t out{1,&expected};
    source.advance(original,&in,&out);
    const std::array values{native::NamedValue{"magnitude",mag},native::NamedValue{"phase",phase}};
    const auto event=stat?native::Event::BatchComplete:native::Event::Continue;
    const auto got=observe(peer,step,port,std::span(values).first(stat?1:2),event);
    require(got.error.code==native::Code::Ok && got.outputs.size()==1,"registered descriptor output shape");
    errors.compare(0,expected,field(got,0,"descriptor"));
}
template<class Api> void descriptor(const DescriptorApi<Api>& source,const native::Registry& registry,const char* method,
                                   bool stat,RoutePeer* peer=nullptr){
    auto* raw=source.construct(method,512);
    require(raw,"original Aubio descriptor constructor rejected defined geometry");
    auto original=std::unique_ptr<aubio_specdesc_t,decltype(source.destroy)>(raw,source.destroy);
    const auto kind=std::string(stat?"mir.aubio.statistics.":"mir.aubio.specdesc.")+method;
    auto port=session(registry,kind,512,128,44100);
    if(peer)peer->open(port.description());
    Metrics errors;
    for(unsigned step=0;step<15;++step){
        if(stat && step)require(port.recreate().code==native::Code::Ok,"reopen independent statistic batch");
        descriptor_packet(source,raw,port,step,stat,peer,errors);
    }
    std::printf("PASS %s 15x1 port\n",kind.c_str());
    errors.report(port.description());
}
template<class Api> void run(Api& api,bool statistics_only){
    std::shared_ptr<const native::Registry> registry;
    const auto entries=mir_classical_bindings::aubio_registrations();
    require(native::Registry::create(entries,registry).code==native::Code::Ok,"create actual Aubio Registry");
    OnsetApi onset_api(api);
    DescriptorApi descriptors(api);
    constexpr std::array methods{"energy","hfc","complex","phase","wphase","mkl","kl","specflux","specdiff","default","old_default","complexdomain"};
    constexpr std::array statistics{"centroid","spread","skewness","kurtosis","slope","decrease","rolloff"};
    if(statistics_only){
        for(auto name:statistics){onset(onset_api,*registry,name);descriptor(descriptors,*registry,name,true);}
    }else{
        for(auto name:methods){onset(onset_api,*registry,name);descriptor(descriptors,*registry,name,false);}
    }
}

template<class Api> void prepared_alias_and_statistic_routes(Api& api,const native::Registry& registry,RoutePeer& peer){
    const OnsetApi onset_api(api);
    const DescriptorApi descriptors(api);
    for(const auto* name:{"default","old_default","complexdomain"})descriptor(descriptors,registry,name,false,&peer);
    for(const auto* name:{"old_default","complexdomain"})onset(onset_api,registry,name,&peer);
    for(const auto* name:{"centroid","spread","skewness","kurtosis","slope","decrease","rolloff"}){
        onset(onset_api,registry,name,&peer);
        descriptor(descriptors,registry,name,true,&peer);
    }
}

template<class Api> void prepared_onset_routes(Api& api,const native::Registry& registry,RoutePeer& peer){
    const OnsetApi source(api);
    for(const auto* name:{"energy","hfc","complex","phase","wphase","mkl","kl","specflux","specdiff","default"})
        onset(source,registry,name,&peer);
}

template<class Api> void prepared_routes(Api& api,RoutePeer& peer,bool complete_onset_ports){
    std::shared_ptr<const native::Registry> registry;
    const auto entries=mir_classical_bindings::aubio_registrations();
    require(native::Registry::create(entries,registry).code==native::Code::Ok,"create actual Aubio Registry");
    if(complete_onset_ports)prepared_onset_routes(api,*registry,peer);
    else prepared_alias_and_statistic_routes(api,*registry,peer);
}
}
