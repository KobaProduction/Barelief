// SPDX-License-Identifier: AGPL-3.0-or-later
#include <mir_classical_bindings/factories.h>
#include <mir_classical_ports/libxtract/pipeline.h>
#include "parameters.h"
namespace mir_classical_bindings {
namespace {
using namespace detail;namespace x=mir_classical_ports::libxtract;
using Function=int(*)(const double*,int,const void*,double*);
struct Entry {std::string_view name;Function function;std::size_t arguments;int output_factor;};
constexpr Entry entries[]={
    {"peak_spectrum",x::xtract_peak_spectrum,2,2},{"harmonic_spectrum",x::xtract_harmonic_spectrum,2,1},
    {"flatness",x::xtract_flatness,0,0},{"flatness_db",x::xtract_flatness_db,1,0},{"tonality",x::xtract_tonality,1,0},
    {"noisiness",x::xtract_noisiness,2,0},{"spectral_centroid",x::xtract_spectral_centroid,0,0},{"spread",x::xtract_spread,1,0},
    {"rolloff",x::xtract_rolloff,2,0},{"spectral_slope",x::xtract_spectral_slope,0,0},{"spectral_entropy",x::xtract_spectral_entropy,0,0},
    {"spectral_inharmonicity",x::xtract_spectral_inharmonicity,1,0},{"tristimulus_1",x::xtract_tristimulus_1,1,0},
    {"tristimulus_2",x::xtract_tristimulus_2,1,0},{"tristimulus_3",x::xtract_tristimulus_3,1,0},{"smoothness",x::xtract_smoothness,0,0},
    {"hps",x::xtract_hps,1,0},{"f0",nullptr,1,0},{"failsafe_f0",nullptr,1,0},{"wavelet_f0",nullptr,1,0},{"mcleod_f0",nullptr,1,0}};
const Entry& entry(std::string_view kind){auto name=suffix(kind,"mir.libxtract.");for(const auto& item:entries)if(item.name==name)return item;reject("unknown LibXtract function");}
class Processor final:public FrameProcessorWithoutFlush {
public:
    Processor(const Entry& e,const Settings& s):entry_(e){
        int n=setting<std::int32_t>(s,"spectrum_size",0);if(n && pipeline_.initialize_spectrum(n)!=x::XTRACT_SUCCESS)reject("spectrum init rejected");
        if(setting<bool>(s,"initialize_wavelet",false))pipeline_.initialize_wavelet();
    }
    std::vector<Output> advance(std::span<const NamedValue> values,Event) override {
        const auto& data=input<Float64Vector>(values,"data");const auto& args=input<Float64Vector>(values,"argv");
        if(data.size()>INT_MAX || (!args.empty() && args.size()<entry_.arguments))reject("native pointer extent unsafe");
        std::vector<double> result(entry_.output_factor?data.size()*entry_.output_factor:1,0.);
        const void* argv=args.empty()?nullptr:args.data();int status=call(data,argv,result.data());
        std::vector<Output> outputs;outputs.push_back(scalar("status",std::int32_t(status)));
        if(entry_.output_factor)outputs.push_back(indexed("result",std::move(result)));else outputs.push_back(scalar("result",result[0]));return outputs;
    }
    void reset_native() override {reject("LibXtract has separate init/free lifecycle; recreate or explicit initialize settings");}
private:
    int call(const Float64Vector& data,const void* argv,double* out){
        int n=int(data.size());if(entry_.function)return entry_.function(data.data(),n,argv,out);
        if(entry_.name=="f0")return pipeline_.f0(data.data(),n,argv,out);
        if(entry_.name=="mcleod_f0")return pipeline_.mcleod_f0(data.data(),n,argv,out);
        if(entry_.name=="wavelet_f0")return pipeline_.wavelet_f0(data.data(),n,argv,out);
        return pipeline_.failsafe_f0(data.data(),n,argv,out);
    }
    Entry entry_;x::PcmPipeline pipeline_;
};
class Family final:public Factory {
public:
    MethodDescription describe(std::string_view kind) const override {
        const auto& e=entry(kind);return description(kind,"libxtract","xtract_"+std::string(e.name),"92721a48382c7d46418ae284b618e8b52aed2e61",
            {{"data",ValueType::Float64Vector},{"argv",ValueType::Float64Vector}},{{"status",ValueType::Int32},{"result",e.output_factor?ValueType::Float64Vector:ValueType::Float64}},e.name=="wavelet_f0" || e.name=="failsafe_f0");
    }
    std::unique_ptr<mir_native_runtime::Processor> create(std::string_view kind,const Settings& s) const override {return std::make_unique<Processor>(entry(kind),s);}
};
}
std::vector<mir_native_runtime::Registration> libxtract_registrations(){
    auto factory=std::make_shared<Family>();std::vector<mir_native_runtime::Registration> result;
    for(const auto& item:entries)result.push_back({"mir.libxtract."+std::string(item.name),factory});return result;
}
}
