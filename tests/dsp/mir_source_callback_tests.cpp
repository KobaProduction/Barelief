#include <rhythm_reference_ports/pcm_onset_sequence.h>
#include <native_kiss_backend.h>
#include <array>
#include <cstdio>
#include <cstdlib>
namespace {
using namespace rhythm_reference_ports;
void check(bool x){if(!x)std::exit(1);}
bool first(std::span<const float>,std::span<const float>,float& output) noexcept {output=71;return true;}
bool second(std::span<const float>,std::span<const float>,float& output) noexcept {output=72;return true;}
}
int main(){
    auto provider=mir_fourier::make_native_kiss_backend(32);PcmOnsetSequenceConfig config;
    config.spectrum.window_samples=32;config.spectrum.hop_samples=8;config.method=OnsetRecipe::Energy;config.source_descriptor=first;
    PreparedPcmOnsetSequence a,b,other;std::size_t bytes=0;
    check(a.storage_bytes_source(config,bytes,provider.get()) && a.prepare_source(config,provider.get()) && b.prepare_source(config,provider.get()) && a.workspace_bytes()<=bytes);
    std::array<float,8> pcm{1,2,3,4,5,6,7,8};PcmOnsetObservation output;
    check(!a.process_hop(pcm,output));for(float value:a.spectrum_stage().raw_pcm_history())check(value==0);
    check(a.process_hop_source(pcm,output) && output.descriptor==71);check(a.apply_default_parameters_source(OnsetRecipe::Complex));
    check(a.process_hop_source(pcm,output) && output.descriptor==71);check(b.copy_state_from(a));check(b.process_hop_source(pcm,output) && output.descriptor==71);
    config.source_descriptor=second;check(other.prepare_source(config,provider.get()));check(!b.copy_state_from(other) && b.descriptor()==71);
    std::puts("Native source descriptor extension: callback/preset separation, strict refusal, charged storage and atomic compatible state copy PASS");
}
