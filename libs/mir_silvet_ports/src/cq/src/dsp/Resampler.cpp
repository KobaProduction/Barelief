/* -*- c-basic-offset: 4 indent-tabs-mode: nil -*-  vi:set ts=8 sts=4 sw=4: */
/*
    Constant-Q library
    Copyright (c) 2013-2014 Queen Mary, University of London

    Permission is hereby granted, free of charge, to any person
    obtaining a copy of this software and associated documentation
    files (the "Software"), to deal in the Software without
    restriction, including without limitation the rights to use, copy,
    modify, merge, publish, distribute, sublicense, and/or sell copies
    of the Software, and to permit persons to whom the Software is
    furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be
    included in all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
    EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
    MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
    NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY
    CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
    CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
    WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

    Except as contained in this notice, the names of the Centre for
    Digital Music; Queen Mary, University of London; and Chris Cannam
    shall not be used in advertising or otherwise to promote the sale,
    use or other dealings in this Software without prior written
    authorization.
*/

#include <mir_silvet_ports/source_resampler.h>
#include <dsp_kernels/prepared_resampler.h>
#include <dsp_kernels/prepared_storage.h>
#include "KaiserWindow.h"
#include "SincWindow.h"
#include <bit>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace mir_silvet_ports::cq {
namespace {
using namespace dsp_kernels;
struct Shape {
    KaiserWindow::Parameters filter{};
    int input_spacing=0,output_spacing=0,initial_phase=0,fill=0,retained_capacity=0,latency=0;
    double peak_to_pole=0,scale=0;
};
bool initial_phase(Shape& shape) noexcept {
    const int half=shape.filter.length/2;
    shape.latency=int(std::ceil(double(shape.filter.length-half)/shape.output_spacing));
    const auto start=std::int64_t(half)+std::int64_t(shape.latency)*shape.output_spacing;
    if(start>INT32_MAX)return false;
    shape.initial_phase=int(start%shape.input_spacing);
    shape.fill=int(start/shape.input_spacing);
    // At the per-packet output limit, phase advances by at least the packet
    // length. An earlier stop leaves less than one current phase's filter.
    shape.retained_capacity=std::max(shape.fill,(shape.filter.length-1)/shape.input_spacing+1);
    return true;
}
bool filter_profile(Shape& shape,ResamplerStream64Config rates,std::uint32_t divisor,
                    double snr,double bandwidth) noexcept {
    const auto higher=std::max(shape.input_spacing,shape.output_spacing);
    if(!KaiserWindow::checked_parameters(snr,(bandwidth*2*M_PI)/higher,shape.filter))return false;
    // The source rounds to the next odd length before checking storage. In
    // particular, a representable zero raw length becomes one.
    shape.filter.length+=shape.filter.length%2==0;
    if(shape.filter.length<1)return false;
    shape.filter.length=std::min(200001,shape.filter.length);
    shape.peak_to_pole=rates.output_rate<rates.input_rate?higher/(1.0-bandwidth/2.0):higher;
    shape.scale=(double(rates.output_rate)/divisor)/shape.peak_to_pole;
    return initial_phase(shape);
}
bool geometry(ResamplerStream64Config rates,double snr,double bandwidth,Shape& out) noexcept {
    if(!rates.input_rate || !rates.output_rate || rates.input_rate>INT32_MAX || rates.output_rate>INT32_MAX)return false;
    const auto divisor=std::gcd(rates.input_rate,rates.output_rate);
    Shape shape;
    shape.input_spacing=int(rates.output_rate/divisor);
    shape.output_spacing=int(rates.input_rate/divisor);
    if(!filter_profile(shape,rates,divisor,snr,bandwidth))return false;
    out=shape;
    return true;
}
struct Phase {std::size_t first=0,length=0,next=0,drop=0;};
Phase phase_geometry(const Shape& shape,int phase,std::size_t first) noexcept {
    const auto residual=(phase-shape.output_spacing)%shape.input_spacing;
    const auto next=residual<0?residual+shape.input_spacing:residual;
    const auto drop=std::size_t(std::ceil(std::max(0.0,double(shape.output_spacing-phase))/shape.input_spacing));
    const auto length=phase<shape.filter.length?1+(shape.filter.length-1-phase)/shape.input_spacing:0;
    return {first,std::size_t(length),std::size_t(next),drop};
}
std::vector<double> filter_values(const Shape& shape) {
    KaiserWindow window(shape.filter);
    SincWindow sinc(shape.filter.length,shape.peak_to_pole*2);
    std::vector<double> values(shape.filter.length,1.0);
    sinc.cut(values.data());
    window.cut(values.data());
    return values;
}
bool output_bound(ResamplerStream64Config rates,std::size_t input,std::size_t& output) noexcept {
    if(input>INT32_MAX)return false;
    const double count=std::ceil(double(input)*rates.output_rate/rates.input_rate);
    if(count>INT32_MAX)return false;
    output=std::size_t(count);
    return true;
}
struct Joined {
    std::span<const double> retained,packet;
    std::size_t size() const noexcept {return retained.size()+packet.size();}
    double at(std::size_t index) const noexcept {
        return index<retained.size()?retained[index]:packet[index-retained.size()];
    }
};
struct Progress {std::size_t phase=0,consumed=0,outputs=0;};
class Polyphase final:public ResamplerBackend {
public:
    Polyphase(ResamplerStream64Config rates,Shape shape);
    static bool resource_requirements(const Shape&,ResamplerResources&) noexcept;
    bool process(std::span<const float>,std::size_t,std::size_t,std::span<float>,std::size_t,std::size_t& written) noexcept override {written=0;return false;}
    bool process_stream64(std::span<const double>,std::span<double>,std::size_t&) noexcept override;
    bool stream64_output_capacity(std::size_t count,std::size_t& bound) const noexcept override {return output_bound(rates_,count,bound);}
    std::uint32_t stream64_latency() const noexcept override {return std::uint32_t(shape_.latency);}
    void reset() noexcept override;
    bool copy_state_from(const ResamplerBackend&) noexcept override;
    ResamplerResources resources() const noexcept override;
private:
    bool compatible(const Polyphase&) const noexcept;
    bool measure(std::size_t total,std::size_t limit,Progress&) const noexcept;
    void emit(const Joined&,std::span<double>) const noexcept;
    double reconstruct(const Joined&,std::size_t origin,const Phase&) const noexcept;
    void build_coefficients();
    ResamplerStream64Config rates_;
    Shape shape_;
    std::vector<Phase> phases_;
    std::vector<double> coefficients_,retained_;
    std::size_t phase_=0,fill_=0;
};
Polyphase::Polyphase(ResamplerStream64Config rates,Shape shape):
    rates_(rates),shape_(shape),phases_(shape.input_spacing),coefficients_(shape.filter.length),
    retained_(shape.retained_capacity) {
    build_coefficients();
    reset();
}
void Polyphase::build_coefficients() {
    const auto filter=filter_values(shape_);
    std::size_t first=0;
    for(int i=0;i<shape_.input_spacing;++i){
        auto phase=phase_geometry(shape_,i,first);
        for(std::size_t tap=0;tap<phase.length;++tap)coefficients_[first+tap]=filter[tap*shape_.input_spacing+i];
        phases_[i]=phase;
        first+=phase.length;
    }
}
bool Polyphase::resource_requirements(const Shape& shape,ResamplerResources& result) noexcept {
    using namespace prepared_storage;
    if(std::size_t(shape.input_spacing)>std::vector<Phase>().max_size() ||
       std::size_t(shape.filter.length)>std::vector<double>().max_size() ||
       std::size_t(shape.retained_capacity)>std::vector<double>().max_size())return false;
    std::size_t coeff=0,state=0,owned=sizeof(Polyphase);
    if(!add_array(coeff,shape.input_spacing,sizeof(Phase)) || !add_array(coeff,shape.filter.length,sizeof(double)) ||
       !add_array(state,shape.retained_capacity,sizeof(double)) || !add_bytes(owned,coeff) || !add_bytes(owned,state))return false;
    result={owned,coeff,state};
    return true;
}
ResamplerResources Polyphase::resources() const noexcept {
    const auto coeff=phases_.capacity()*sizeof(Phase)+coefficients_.capacity()*sizeof(double);
    const auto state=retained_.capacity()*sizeof(double);
    return {sizeof(*this)+coeff+state,coeff,state};
}
void Polyphase::reset() noexcept {
    phase_=shape_.initial_phase;
    fill_=shape_.fill;
    std::fill_n(retained_.begin(),fill_,0.);
}
bool Polyphase::compatible(const Polyphase& other) const noexcept {
    const auto bits=[](double value){return std::bit_cast<std::uint64_t>(value);};
    return rates_==other.rates_ && shape_.filter.length==other.shape_.filter.length &&
        bits(shape_.filter.beta)==bits(other.shape_.filter.beta) && bits(shape_.scale)==bits(other.shape_.scale) &&
        bits(shape_.peak_to_pole)==bits(other.shape_.peak_to_pole);
}
bool Polyphase::copy_state_from(const ResamplerBackend& source) noexcept {
    const auto* other=dynamic_cast<const Polyphase*>(&source);
    if(!other || !compatible(*other))return false;
    if(this==other)return true;
    phase_=other->phase_;
    fill_=other->fill_;
    std::copy_n(other->retained_.begin(),fill_,retained_.begin());
    return true;
}
bool Polyphase::measure(std::size_t total,std::size_t limit,Progress& progress) const noexcept {
    progress={phase_,0,0};
    while(progress.outputs<limit){
        const auto& phase=phases_[progress.phase];
        const auto available=total-progress.consumed;
        if(phase.length>available)break;
        if(phase.drop>available)return false;
        progress.consumed+=phase.drop;
        progress.phase=phase.next;
        ++progress.outputs;
    }
    return total-progress.consumed<=retained_.size();
}
double Polyphase::reconstruct(const Joined& input,std::size_t origin,const Phase& phase) const noexcept {
    double value=0.;
    for(std::size_t tap=0;tap<phase.length;++tap)value+=input.at(origin+tap)*coefficients_[phase.first+tap];
    return shape_.scale*value;
}
void Polyphase::emit(const Joined& input,std::span<double> output) const noexcept {
    auto phase_index=phase_;
    std::size_t origin=0;
    for(auto& sample:output){
        const auto& phase=phases_[phase_index];
        sample=reconstruct(input,origin,phase);
        origin+=phase.drop;
        phase_index=phase.next;
    }
}
bool Polyphase::process_stream64(std::span<const double> input,std::span<double> output,std::size_t& written) noexcept {
    written=0;
    std::size_t limit=0;
    if(!output_bound(rates_,input.size(),limit) || limit>output.size() || input.size()>SIZE_MAX-fill_)return false;
    const Joined joined{std::span(retained_).first(fill_),input};
    Progress progress;
    if(!measure(joined.size(),limit,progress))return false;
    emit(joined,output.first(progress.outputs));
    fill_=joined.size()-progress.consumed;
    for(std::size_t i=0;i<fill_;++i)retained_[i]=joined.at(progress.consumed+i);
    phase_=progress.phase;
    written=progress.outputs;
    return true;
}
class Factory final:public ResamplerBackendFactory {
    double snr_,bandwidth_;
public:
    std::size_t execution_participants() const noexcept override {return 1;}
    bool execution_any_worker() const noexcept override {return true;}
    Factory(double snr,double bandwidth):snr_(snr),bandwidth_(bandwidth) {}
    std::unique_ptr<ResamplerBackend> prepare(const ResamplerConfig&) const override {return {};}
    bool query_stream64(const ResamplerStream64Config& rates,ResamplerResources& output) const noexcept override {
        Shape shape;
        return geometry(rates,snr_,bandwidth_,shape) && Polyphase::resource_requirements(shape,output);
    }
    std::unique_ptr<ResamplerBackend> prepare_stream64(const ResamplerStream64Config& rates) const override {
        Shape shape;
        ResamplerResources bound;
        if(!geometry(rates,snr_,bandwidth_,shape) || !Polyphase::resource_requirements(shape,bound))return {};
        return std::make_unique<Polyphase>(rates,shape);
    }
};
}
std::unique_ptr<const dsp_kernels::ResamplerBackendFactory> source_resampler_factory(double snr,double bandwidth) {
    return std::make_unique<Factory>(snr,bandwidth);
}
struct Resampler::State {
    Factory factory;
    PreparedResampler prepared;
    State(int source,int target,double snr,double bandwidth):factory(snr,bandwidth) {
        if(source<1 || target<1 || !prepared.prepare_stream64({std::uint32_t(source),std::uint32_t(target)},factory))
            throw std::invalid_argument("Silvet source resampler geometry");
    }
    std::size_t bound(int count) const {
        std::size_t result=0;
        if(count<0 || !prepared.stream64_output_capacity(std::size_t(count),result))
            throw std::invalid_argument("Silvet source resampler packet geometry");
        return result;
    }
};
Resampler::Resampler(int source,int target):Resampler(source,target,100,0.02) {}
Resampler::Resampler(int source,int target,double snr,double bandwidth):state_(std::make_unique<State>(source,target,snr,bandwidth)) {}
Resampler::~Resampler()=default;
int Resampler::getLatency() const {return int(state_->prepared.stream64_latency());}
int Resampler::process(const double* input,double* output,int count) {
    const auto capacity=state_->bound(count);
    std::size_t written=0;
    if(!state_->prepared.process_stream64({input,std::size_t(count)},{output,capacity},written))
        throw std::invalid_argument("Silvet source resampler packet rejected");
    return int(written);
}
std::vector<double> Resampler::process(const double* input,int count) {
    std::vector<double> output(state_->bound(count));
    output.resize(process(input,output.data(),count));
    return output;
}
std::vector<double> Resampler::resample(int source,int target,const double* input,int count) {
    Resampler filter(source,target);
    const auto limit=filter.state_->bound(count);
    const auto latency=std::size_t(filter.getLatency());
    const auto padding_size=std::ceil((double(latency)*source)/target);
    if(padding_size>INT32_MAX)throw std::invalid_argument("Silvet source resampler padding");
    const std::vector<double> padding(std::size_t(padding_size),0.);
    auto result=filter.process(input,count);
    auto tail=filter.process(padding.data(),int(padding.size()));
    result.insert(result.end(),tail.begin(),tail.end());
    if(result.size()<latency)throw std::invalid_argument("Silvet source resampler latency");
    const auto available=std::min(limit,result.size()-latency);
    return {result.begin()+latency,result.begin()+latency+available};
}
}
