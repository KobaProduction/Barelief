#include "mir_test_cases.h"
#include <rhythm_reference_ports/pcm_onset_sequence.h>
#include <native_kiss_backend.h>
#include <array>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <new>
#include "test_aligned_allocation.h"
#include <string>
#ifdef MIR_TEST_SOURCE_OOURA
#include <mir_classical_ports/aubio/fourier.h>
#endif
namespace {std::atomic<bool> no_alloc=false;}
void* operator new(std::size_t n) {if(no_alloc)std::abort();if(auto p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p) noexcept {std::free(p);}void operator delete[](void* p) noexcept {std::free(p);}
void operator delete(void* p,std::size_t) noexcept {std::free(p);}void operator delete[](void* p,std::size_t) noexcept {std::free(p);}
void* operator new(std::size_t n,std::align_val_t a){if(no_alloc)std::abort();if(auto p=test_allocation::allocate_aligned(n,std::size_t(a)))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n,std::align_val_t a){return ::operator new(n,a);}
void operator delete(void* p,std::align_val_t) noexcept {test_allocation::deallocate_aligned(p);}void operator delete[](void* p,std::align_val_t) noexcept {test_allocation::deallocate_aligned(p);}
void operator delete(void* p,std::size_t,std::align_val_t) noexcept {test_allocation::deallocate_aligned(p);}void operator delete[](void* p,std::size_t,std::align_val_t) noexcept {test_allocation::deallocate_aligned(p);}
namespace {
using namespace rhythm_reference_ports;
void check(bool v){if(!v)std::abort();}
void same(std::span<const float> a,std::span<const float> b){check(a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin()));}
std::array<float,8> frame(unsigned n){std::array<float,8> x;for(unsigned i=0;i<x.size();++i)x[i]=std::sin(float(n*8+i)*.33f)+float((n+i)%5==0);return x;}
class ProfileFactory final:public dsp_kernels::FourierBackendFactory {
    std::shared_ptr<const mir_fourier::NativeFourierBackendFactory> delegate_;
    std::string id_;
public:
    explicit ProfileFactory(std::string id,std::size_t limit=64):delegate_(mir_fourier::make_native_kiss_backend(limit)),id_(std::move(id)){}
    const char* id() const noexcept override {return id_.c_str();}
    bool supports_ieee() const noexcept override {return true;}
    bool query(dsp_kernels::FourierBackendRequest request,dsp_kernels::FourierBackendResources& output) const noexcept override {return delegate_->query(request,output);}
    std::unique_ptr<dsp_kernels::FourierBackend> prepare(dsp_kernels::FourierBackendRequest request) const override {return delegate_->prepare(request);}
};
void owned_profile_identity(){
    dsp_kernels::PreparedFourierBackend a,b;
    dsp_kernels::FourierBackendResources bound,unlabelled;auto plain=mir_fourier::make_native_kiss_backend(64);
    const std::string name="test-only-distinct-source-profile-identity-with-cold-owned-storage";
    {
        ProfileFactory factory(name,32),second_factory(name,64);check(plain->query({32},unlabelled));
        check(a.query({32},factory,bound) && a.prepare({32},factory) && b.prepare({32},second_factory));
        check(bound.owned_bytes==unlabelled.owned_bytes+name.size()+1 && a.workspace_bytes()<=bound.owned_bytes);
    }
    check(a.profile_id()==name && b.profile_id()==name);
    auto cold=a;check(cold.state_compatible(a) && cold.profile_id()==name);
    no_alloc=true;check(a.state_compatible(b));check(a.state_compatible(cold));no_alloc=false;
}
void profile_mismatch_atomic(){
    auto plain=mir_fourier::make_native_kiss_backend(64);ProfileFactory distinct("explicit-other-native-profile");
    PreparedHopSpectrum native,reference,other,builtin,compatible;
    auto same_profile=mir_fourier::make_native_kiss_backend(32);HopSpectrumConfig config;config.window_samples=32;config.hop_samples=8;
    check(native.prepare(config,{},plain.get()) && reference.prepare(config,{},plain.get()) && other.prepare(config,{},&distinct) && builtin.prepare(config) && compatible.prepare(config,{},same_profile.get()));
    std::array<float,17> actual,phase,expected,expected_phase;
    check(native.process_hop(frame(1),actual,phase) && reference.process_hop(frame(1),expected,expected_phase));
    no_alloc=true;check(compatible.copy_state_from(native));check(!native.copy_state_from(other));check(!native.copy_state_from(builtin));
    same(native.raw_pcm_history(),reference.raw_pcm_history());
    check(native.process_hop(frame(2),actual,phase) && reference.process_hop(frame(2),expected,expected_phase));
    same(actual,expected);same(phase,expected_phase);
    check(compatible.process_hop(frame(2),actual,phase));same(actual,expected);same(phase,expected_phase);no_alloc=false;
}
void ooura_profile_mismatch(){
#ifdef MIR_TEST_SOURCE_OOURA
    auto kiss=mir_fourier::make_native_kiss_backend(64);auto ooura=mir_classical_ports::aubio::make_ooura_backend(64);
    HopSpectrumConfig config;config.window_samples=32;config.hop_samples=8;
    PreparedHopSpectrum a,b,a_reference,b_reference;
    check(a.prepare_source(config,{},kiss.get()) && a_reference.prepare_source(config,{},kiss.get()));
    check(b.prepare_source(config,{},ooura.get()) && b_reference.prepare_source(config,{},ooura.get()));
    std::array<float,17> values,phase,expected,expected_phase;
    check(a.process_hop_source(frame(1),values,phase) && a_reference.process_hop_source(frame(1),expected,expected_phase));
    check(b.process_hop_source(frame(7),values,phase) && b_reference.process_hop_source(frame(7),expected,expected_phase));
    no_alloc=true;check(!a.copy_state_from(b) && !b.copy_state_from(a));
    check(a.process_hop_source(frame(2),values,phase) && a_reference.process_hop_source(frame(2),expected,expected_phase));same(values,expected);same(phase,expected_phase);
    check(b.process_hop_source(frame(8),values,phase) && b_reference.process_hop_source(frame(8),expected,expected_phase));same(values,expected);same(phase,expected_phase);no_alloc=false;
#endif
}
void hop_continuation(){
    auto provider=mir_fourier::make_native_kiss_backend(64);
    PreparedHopSpectrum a,b,mismatch;HopSpectrumConfig c;c.window_samples=14;c.hop_samples=8;
    check(a.prepare(c,{},provider.get()) && b.prepare(c,{},provider.get()));c.hop_samples=7;check(mismatch.prepare(c,{},provider.get()));
    std::array<float,8> am{},ap{},bm{},bp{};std::array<float,14> custom;custom.fill(.75f);
    for(unsigned n=0;n<5;++n)check(a.process_hop(frame(n),am,ap));
    check(a.set_window_coefficients(custom));check(a.process_hop(frame(5),am,ap));
    const auto bytes=b.workspace_bytes();no_alloc=true;
    check(!b.copy_state_from(mismatch));check(b.copy_state_from(a));
    check(b.workspace_bytes()==bytes);same(a.raw_pcm_history(),b.raw_pcm_history());same(a.complex_bins(),b.complex_bins());
    same(a.window_coefficients(),b.window_coefficients());same(a.transform_stage().transform_input,b.transform_stage().transform_input);
    for(unsigned n=6;n<12;++n){check(a.process_hop(frame(n),am,ap));check(b.process_hop(frame(n),bm,bp));same(am,bm);same(ap,bp);}
    b.restart();a.restart();check(b.copy_state_from(a));no_alloc=false;
}
void compare(const PcmOnsetObservation& a,const PcmOnsetObservation& b){
    check(a.descriptor==b.descriptor && a.peak.thresholded==b.peak.thresholded && a.peak.position==b.peak.position &&
        a.onset.sample==b.onset.sample && a.onset.detected==b.onset.detected && a.silent==b.silent);
}
void onset_continuation(OnsetRecipe method){
    auto provider=mir_fourier::make_native_kiss_backend(64);PcmOnsetSequenceConfig c;c.spectrum.window_samples=32;c.spectrum.hop_samples=8;c.sample_rate=8000;c.method=method;
    PreparedPcmOnsetSequence a,b,wrong;check(a.prepare(c,provider.get()) && b.prepare(c,provider.get()));
    c.sample_rate=16000;check(wrong.prepare(c,provider.get()));PcmOnsetObservation x,y;
    for(unsigned n=0;n<24;++n)check(a.process_hop(frame(n),x));
    check(a.set_threshold(.17f) && a.set_silence(-60) && a.set_delay_samples(17) && a.set_minimum_interval_samples(9));
    const auto bytes=b.workspace_bytes();no_alloc=true;
    check(!b.copy_state_from(wrong));check(b.descriptor()==0);check(b.copy_state_from(a));
    check(b.workspace_bytes()==bytes && b.threshold()==a.threshold() && b.last_onset_sample()==a.last_onset_sample());
    same(a.processed_magnitude(),b.processed_magnitude());same(a.whitening_peaks(),b.whitening_peaks());
    for(unsigned n=24;n<36;++n){check(a.process_hop(frame(n),x));check(b.process_hop(frame(n),y));compare(x,y);}
    a.reset();check(b.copy_state_from(a));check(a.process_hop(frame(36),x));check(b.process_hop(frame(36),y));compare(x,y);
    a.restart();check(b.copy_state_from(a));check(a.process_hop(frame(37),x));check(b.process_hop(frame(37),y));compare(x,y);no_alloc=false;
}
void mismatch_atomic(){
    PreparedHopSpectrum a,b,expected;HopSpectrumConfig c;c.window_samples=32;c.hop_samples=8;
    check(a.prepare(c) && expected.prepare(c));c.window_samples=16;check(b.prepare(c));std::array<float,17> am,ap,em,ep;
    check(a.process_hop(frame(1),am,ap) && expected.process_hop(frame(1),em,ep));no_alloc=true;
    check(!a.copy_state_from(b));check(a.process_hop(frame(2),am,ap) && expected.process_hop(frame(2),em,ep));same(am,em);same(ap,ep);no_alloc=false;
}
}
int main(int argc, char** argv) {
    return mir_test_cases::run(argc, argv, {
        {"--owned-backend-profile", [] { owned_profile_identity(); profile_mismatch_atomic(); ooura_profile_mismatch(); }},
        {"--hop-history-and-controls", [] { hop_continuation(); mismatch_atomic(); }},
        {"--onset-recipe-state", [] { for (unsigned recipe=0; recipe<9; ++recipe) onset_continuation(OnsetRecipe(recipe)); }}
    });
}
