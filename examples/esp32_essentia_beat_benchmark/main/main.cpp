// Research-only ESP32: same compensated spectrum, Essentia Flux -> Degara.
// No GUI, no whole PreparedGraph, no audio playback or hardware input.
// Differences from the PC replay are reported, not silently equated.
#include <dsp_kernels/dsp.h>
#include <dsp_kernels/spectral_descriptors.h>
#include <rhythm_reference_ports/beat_interval_summary.h>
#include "billboard_gain_36k.h"
#include "degara_block.h"
#include "regional_band_layout.h"
#include <sdkconfig.h>
#include <esp_cpu.h>
#include <esp_heap_caps.h>
#include <esp_rom_sys.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <span>
#include <type_traits>
#include <memory>
#include <new>

#define OUTSIDE_SPEEX
#define RANDOM_PREFIX qtvis_speex
#define SPEEX_FIXED_POINT 1
#include "vendor/speex_resampler.h"
extern "C" {
std::size_t qtvis_speex_coefficient_bytes(const SpeexResamplerState*);
std::size_t qtvis_speex_state_bytes(const SpeexResamplerState*);
}
#ifndef BEAT_COMPACT
#define BEAT_COMPACT 0
#endif
#ifndef BEAT_NOTES
#define BEAT_NOTES 0
#endif
#ifndef BEAT_MINIMAL_FLUX
#define BEAT_MINIMAL_FLUX 0
#endif
static_assert(BEAT_COMPACT==0 || BEAT_COMPACT==1);
static_assert(BEAT_MINIMAL_FLUX==0 || BEAT_MINIMAL_FLUX==1);
static_assert(BEAT_NOTES==0 || BEAT_NOTES==1);
static_assert(!BEAT_NOTES || BEAT_COMPACT, "Note channels belong to the compact mode");

namespace {
constexpr unsigned Fin=48000, Fout=36000, N=4096, Bins=2049, Packet=256;
constexpr unsigned Fps=60, Bands=48, Notes=48, Block=480, Blocks=3;
constexpr unsigned History=512, TotalFrames=Block*Blocks, Useful=16000*N/Fout;
constexpr float Pi=3.14159265358979323846f;
constexpr unsigned HistoryChannels=BEAT_COMPACT ? (BEAT_NOTES ? Bands+Notes : Bands) : 0;
struct TimerSamples {
    std::array<std::uint32_t,512> ticks{};
    unsigned count=0;
    void add(std::uint32_t cycles) noexcept {if(count<ticks.size())ticks[count++]=cycles;}
    void print(const char* label,double mhz) const {
        if(!count){std::printf("STAGE %s count=0\n",label);return;}
        auto x=ticks;
        std::sort(x.begin(),x.begin()+count);
        const auto at=[&](unsigned percent){
            const unsigned index=(count*percent+99)/100;
            return double(x[index?index-1:0])/mhz;
        };
        std::printf("STAGE %s count=%u p50_us=%.3f p95_us=%.3f p99_us=%.3f max_us=%.3f\n",
            label,count,at(50),at(95),at(99),double(x[count-1])/mhz);
    }
};
struct Result {
    float bpm=0;
    unsigned ticks=0;
    std::uint32_t tracker_cycles=0;
    std::array<float,80> beats_s{};
    unsigned shown=0;
};
struct FrameTimes {
    std::uint32_t start, window=0, fft=0, amplitude=0, features=0, flux=0;
};
// This is precisely the absolute (not half-wave) unnormalized L1 Flux
// used by PreparedSpectralDescriptor with compensated_sum=false.
// A common implementation for BOTH comparison arms: only previous
// amplitudes are retained, never the unused complex-phase buffers.
struct MinimalFlux {
    std::array<float,BEAT_COMPACT?Bands:Bins> previous{};
    bool prepare(std::size_t count,const dsp_kernels::SpectralDescriptorConfig& c) const noexcept {
        return count==previous.size() &&
            c.method==dsp_kernels::SpectralDescriptor::Flux &&
            !c.half_wave && !c.compensated_sum &&
            c.aggregation==dsp_kernels::SpectralAggregation::Sum &&
            !c.mirror_spectrum && c.warmup_frames==0;
    }
    bool process_values(std::span<const float> frame,float& novelty) noexcept {
        if(frame.size()!=previous.size())return false;
        float sum=0.f;
        for(std::size_t i=0;i<previous.size();++i){
            if(!std::isfinite(frame[i]))return false;
            sum+=std::abs(frame[i]-previous[i]);
        }
        if(!std::isfinite(sum))return false;
        std::ranges::copy(frame,previous.begin());
        novelty=sum;
        return true;
    }
    std::size_t workspace_bytes() const noexcept {return 0;}
};
using FluxImplementation=std::conditional_t<BEAT_MINIMAL_FLUX,MinimalFlux,dsp_kernels::PreparedSpectralDescriptor>;
struct SpectrumRhythm {
    dsp_kernels::PreparedRfft fft;
    FluxImplementation flux;
    article_benchmark::DegaraBlock<Block, Fps> tracker;
    rhythm_reference_ports::PreparedBeatIntervalSummary summary;
    SpeexResamplerState* speex=nullptr;
    std::array<std::int16_t,N> pcm_ring{};
    std::array<float,N> hann_pcm{};
    std::array<float,N> fft_window{};
    std::array<float,2*Bins> complex{};
    std::array<float,BEAT_COMPACT?1:Bins> magnitudes{};
    std::array<std::uint8_t,HistoryChannels?History*HistoryChannels:1> history{};
    std::array<std::uint8_t,Useful+1> band_of{};
    std::array<std::uint16_t,Notes> note_bin{};
    std::array<float,Notes> note_fraction{};
    std::array<std::int16_t,Packet+4> resampled{};
    std::array<float,Bands> band_values{},decoded_bands{};
    std::array<float,Block> onset_history{},beat_seconds{};
    std::array<std::uint8_t,Block> beat_mask{};
    std::array<Result,Blocks> results{};
    TimerSamples frames,fft_times,amplitude_times,feature_times,flux_times,degara_times;
    std::uint64_t total_input=0,total_output=0,next_frame_end=N;
    unsigned frame_count=0,blocks_completed=0,clipped_codes=0,missed_deadlines=0;
    std::uint32_t maximum_frame_cycles=0;
    std::uint64_t pending_resampler_cycles=0;

    bool init() {
        int error=0;
        speex=speex_resampler_init(1,Fin,Fout,5,&error);
        if(!speex || error!=RESAMPLER_ERR_SUCCESS){std::printf("PREPARE_FAIL speex code=%d\n",error);return false;}
        return prepare_fft() && prepare_bands() && prepare_notes() && prepare_tracking();
    }
    bool prepare_fft() {
        if(!fft.prepare(N,false,dsp_kernels::PreparedRfft::Split::Automatic)){
            std::printf("PREPARE_FAIL fft\n");return false;
        }
        for(unsigned i=0;i<N;++i)
            hann_pcm[i]=(.5f-.5f*std::cos(2*Pi*float(i)/float(N)))/32768.f;
        return true;
    }
    bool prepare_bands() {
        const auto layout=article_benchmark::make_regional_band_layout<Bands,Useful>(double(Fout)/N);
        if(layout.nonempty!=Bands || layout.min_bins==0){std::printf("PREPARE_FAIL bands\n");return false;}
        band_of=layout.bin_group;
        const auto covered=unsigned(std::ranges::count_if(std::span(band_of).subspan(1),
            [](unsigned band){return band<Bands;}));
        if(covered!=1816){std::printf("PREPARE_FAIL coverage=%u\n",covered);return false;}
        std::printf("BAND_LAYOUT covered=%u excluded=%u checksum=%08x\n",
            covered,Useful-covered,unsigned(layout.checksum));
        return true;
    }
    bool prepare_notes() {
        if constexpr (BEAT_NOTES) {
            for(unsigned j=0;j<Notes;++j){
                const double hz=440*std::pow(2.,(double(j)-21.)/12.);
                const double k=hz*N/Fout;
                note_bin[j]=std::uint16_t(k);
                note_fraction[j]=float(k-note_bin[j]);
                if(note_bin[j]+1>=Bins)return false;
            }
        }
        return true;
    }
    bool prepare_tracking() {
        dsp_kernels::SpectralDescriptorConfig c;
        c.method=dsp_kernels::SpectralDescriptor::Flux;
        c.half_wave=false;
        c.aggregation=dsp_kernels::SpectralAggregation::Sum;
        c.compensated_sum=false;
        if(!flux.prepare(BEAT_COMPACT?Bands:Bins,c)){
            std::printf("PREPARE_FAIL flux\n");return false;
        }
        return prepare_beat_decoder();
    }
    bool prepare_beat_decoder() {
        if(!tracker.prepare()){
            std::printf("PREPARE_FAIL degara\n");
            return false;
        }
        if(!summary.prepare(Block)){
            std::printf("PREPARE_FAIL summary\n");
            return false;
        }
        return true;
    }
    float gain(unsigned bin) const noexcept {return article_benchmark::kBillboardGain36k[bin];}
    float amplitude(unsigned bin) const noexcept {
        const float re=complex[2*bin],im=complex[2*bin+1];
        const float endpoint=(bin==0 || bin==Bins-1)?0.5f:1.f;
        return std::sqrt(re*re+im*im)*(4.f/float(N))*endpoint*gain(bin);
    }
    std::uint8_t encode(float value) noexcept {
        if(value>=1.f)++clipped_codes;
        return std::uint8_t(std::lround(255*std::clamp(value,0.f,1.f)));
    }
    float band_power(unsigned k) const noexcept {
        const float re=complex[2*k],im=complex[2*k+1],g=gain(k);
        return (re*re+im*im)*g*g;
    }
    bool find_band_winners(std::span<std::uint16_t,Bands> winners) const {
        // Search corrected squared magnitudes; sqrt only the 48 winners.
        std::array<float,Bands> best_power{};
        for(unsigned k=1;k<=Useful;++k){
            const unsigned j=band_of[k];
            if(j>=Bands)continue;
            const float corrected=band_power(k);
            if(!std::isfinite(corrected) || corrected<0)return false;
            if(corrected>best_power[j]){best_power[j]=corrected;winners[j]=std::uint16_t(k);}
        }
        return true;
    }
    void write_band_codes(unsigned index,std::span<const std::uint16_t,Bands> winners) {
        for(unsigned j=0;j<Bands;++j){
            band_values[j]=winners[j]?amplitude(winners[j]):0.f;
            const auto code=encode(band_values[j]);
            decoded_bands[j]=float(code)/255.f;
            history[(index%History)*HistoryChannels+j]=code;
        }
    }
    void write_note_codes(unsigned index) {
        for(unsigned j=0;j<Notes;++j){
            const unsigned k=note_bin[j];
            const float t=note_fraction[j];
            const float value=(1-t)*amplitude(k)+t*amplitude(k+1);
            history[(index%History)*HistoryChannels+Bands+j]=encode(value);
        }
    }
    bool compact_features(unsigned index) {
        std::array<std::uint16_t,Bands> winners{};
        if(!find_band_winners(winners))return false;
        write_band_codes(index,winners);
        if constexpr (BEAT_NOTES)write_note_codes(index);
        return true;
    }
    std::size_t collect_beat_times() {
        std::size_t count=0;
        for(std::size_t i=0;i<beat_mask.size();++i)
            if(beat_mask[i])beat_seconds[count++]=float(i)*(1.f/Fps);
        return count;
    }
    bool finish_block() {
        const auto start=esp_cpu_get_cycle_count();
        if(!tracker.process(onset_history,beat_mask)){std::printf("PROCESS_FAIL degara block=%u\n",blocks_completed);return false;}
        const auto tick_count=collect_beat_times();
        if(!summary.process(std::span(beat_seconds).first(tick_count),0)){
            std::printf("PROCESS_FAIL beat_summary block=%u\n",blocks_completed);return false;
        }
        record_block(tick_count,esp_cpu_get_cycle_count()-start);
        return true;
    }
    void record_block(std::size_t tick_count,std::uint32_t spent) {
        degara_times.add(spent);
        auto& output=results[blocks_completed++];
        output.bpm=summary.bpm();
        output.ticks=unsigned(tick_count);
        output.tracker_cycles=spent;
        output.shown=std::min<unsigned>(tick_count,output.beats_s.size());
        std::copy_n(beat_seconds.begin(),output.shown,output.beats_s.begin());
    }
    void window_active_frame() {
        const unsigned start=unsigned(total_output)&(N-1);
        for(unsigned i=0;i<N;++i)
            fft_window[i]=float(pcm_ring[(start+i)&(N-1)])*hann_pcm[i];
    }
    bool prepare_frame_spectrum(FrameTimes& times) {
        window_active_frame();
        times.window=esp_cpu_get_cycle_count();
        if(!fft.process(fft_window,complex))return false;
        times.fft=esp_cpu_get_cycle_count();
        if constexpr (!BEAT_COMPACT){
            for(unsigned k=0;k<Bins;++k){
                magnitudes[k]=amplitude(k);
                if(!std::isfinite(magnitudes[k]) || magnitudes[k]<0)return false;
            }
        }
        times.amplitude=esp_cpu_get_cycle_count();
        return true;
    }
    bool record_onset(FrameTimes& times) {
        if constexpr (BEAT_COMPACT)if(!compact_features(frame_count))return false;
        times.features=esp_cpu_get_cycle_count();
        float novelty=0;
        const auto input=BEAT_COMPACT?std::span<const float>(decoded_bands):std::span<const float>(magnitudes);
        if(!flux.process_values(input,novelty))return false;
        if(!std::isfinite(novelty) || novelty<0)return false;
        onset_history[frame_count%Block]=novelty;
        times.flux=esp_cpu_get_cycle_count();
        return true;
    }
    bool emit_frame() {
        FrameTimes times{esp_cpu_get_cycle_count()};
        if(!prepare_frame_spectrum(times) || !record_onset(times))return false;
        if((frame_count+1)%Block==0 && !finish_block())return false;
        record_frame(times,esp_cpu_get_cycle_count());
        pending_resampler_cycles=0;
        ++frame_count;
        return true;
    }
    void record_frame(const FrameTimes& times,std::uint32_t end) {
        const std::uint32_t elapsed=end-times.start+std::uint32_t(pending_resampler_cycles);
        maximum_frame_cycles=std::max(maximum_frame_cycles,elapsed);
        if(double(elapsed)/esp_rom_get_cpu_ticks_per_us()>15000.)++missed_deadlines;
        if(frame_count>=Block){
            frames.add(elapsed);
            fft_times.add(times.fft-times.window);
            amplitude_times.add(times.amplitude-times.fft);
            feature_times.add(times.features-times.amplitude);
            flux_times.add(times.flux-times.features);
        }
    }
    bool process(std::span<const std::int16_t,Packet> input) {
        const auto start=esp_cpu_get_cycle_count();
        spx_uint32_t consumed=Packet,produced=resampled.size();
        if(speex_resampler_process_int(speex,0,input.data(),&consumed,
                                       resampled.data(),&produced)!=RESAMPLER_ERR_SUCCESS ||
           consumed!=Packet || produced>resampled.size())return false;
        pending_resampler_cycles+=esp_cpu_get_cycle_count()-start;
        total_input+=Packet;
        for(unsigned i=0;i<produced;++i){
            pcm_ring[unsigned(total_output)&(N-1)]=resampled[i];++total_output;
            if(total_output>=next_frame_end){
                if(!emit_frame())return false;
                next_frame_end=N+std::uint64_t(frame_count)*Fout/Fps;
            }
        }
        return true;
    }
};
SpectrumRhythm pipeline;
void packet(std::array<std::int16_t,Packet>& values,std::uint64_t& index){
    // Two 120-BPM attacks per second; identical deterministic input in A/B.
    for(auto& value:values){
        const std::uint64_t sample=index++;
        const float t=float(sample)/Fin;
        const unsigned phase=unsigned(sample%(Fin/2));
        const float decay=phase<4800?(1.f-float(phase)/4800.f):0.f;
        const float sound=.12f*decay*std::sin(2*Pi*110.f*t)+.025f*std::sin(2*Pi*440.f*t);
        value=std::int16_t(std::lround(std::clamp(sound,-1.f,1.f)*32767.f));
    }
}
void memory(const char* stage){
    constexpr auto internal=MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT;
    const auto total=heap_caps_get_total_size(internal);
    const auto free=heap_caps_get_free_size(internal);
    const auto largest=heap_caps_get_largest_free_block(internal);
    const auto minimum=heap_caps_get_minimum_free_size(internal);
    const auto psram=heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    const auto psram_free=heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    std::printf("MEMORY stage=%s internal_total=%u internal_free=%u internal_largest=%u "
        "internal_min_free=%u psram_total=%u psram_free=%u stack_free_bytes=%u "
        "static_pipeline=%u prepared_fft=%u prepared_flux=%u flux_previous_static=%u prepared_degara=%u "
        "prepared_summary=%u stored_history=%u\n",
        stage,unsigned(total),unsigned(free),unsigned(largest),unsigned(minimum),
        unsigned(psram),unsigned(psram_free),
        unsigned(uxTaskGetStackHighWaterMark(nullptr)),
        unsigned(sizeof(pipeline)),unsigned(pipeline.fft.workspace_bytes()),
        unsigned(pipeline.flux.workspace_bytes()),
        unsigned(BEAT_MINIMAL_FLUX?sizeof(MinimalFlux::previous):0),
        unsigned(pipeline.tracker.workspace_bytes()),
        unsigned(pipeline.summary.workspace_bytes()),unsigned(History*HistoryChannels));
}
bool run_packets(){
    std::array<std::int16_t,Packet> values{};
    std::uint64_t sample=0;
    for(unsigned p=0;p<6000 && pipeline.frame_count<TotalFrames;++p){
        packet(values,sample);
        if(!pipeline.process(values)){
            std::printf("BEAT_BENCH_FAIL packet=%u frame=%u\n",p,pipeline.frame_count);
            return false;
        }
        if((p&31)==0)vTaskDelay(1);
    }
    return true;
}
void print_block_results(){
    for(unsigned i=0;i<Blocks;++i){
        const auto& r=pipeline.results[i];
        std::printf("BEAT_RESULT block=%u bpm=%.6f ticks=%u degara_us=%.3f\n",
            i,r.bpm,r.ticks,double(r.tracker_cycles)/esp_rom_get_cpu_ticks_per_us());
        for(unsigned j=0;j<r.shown;++j)
            std::printf("BEAT_TICK block=%u local_s=%.9f\n",i,double(r.beats_s[j]));
    }
}
void print_summary(){
    const double mhz=double(esp_rom_get_cpu_ticks_per_us());
    pipeline.frames.print("frame_with_resampler_and_degara",mhz);
    pipeline.fft_times.print("fft",mhz);
    pipeline.amplitude_times.print("full_amplitudes",mhz);
    pipeline.feature_times.print("compact_bands_and_quant",mhz);
    pipeline.flux_times.print("flux",mhz);
    pipeline.degara_times.print("degara_block",mhz);
    std::printf("BEAT_BENCH_END frames=%u blocks=%u input=%llu output=%llu clipped_codes=%u "
        "deadline_misses_15ms=%u max_frame_us=%.3f history_bytes=%u "
        "counterfactual_full_history_80s=%u counterfactual_compact48_history_80s=%u\n",
        pipeline.frame_count,pipeline.blocks_completed,
        static_cast<unsigned long long>(pipeline.total_input),
        static_cast<unsigned long long>(pipeline.total_output),
        pipeline.clipped_codes,pipeline.missed_deadlines,
        double(pipeline.maximum_frame_cycles)/mhz,unsigned(History*HistoryChannels),
        unsigned(4800*Bins*4),unsigned(4800*Bands));
}
}
extern "C" void app_main(){
    std::printf("BEAT_BENCH_START variant=%s notes=%u cpu_mhz=%u pcm=48k_q15 "
        "resample=speex_q15_q5 fft=4096 hann=periodic hop=600 fps=60 "
        "flux=essentia_L1_absolute flux_impl=%s degara=40_208_bpm block_frames=480\n",
        BEAT_COMPACT?"compact48_uint8":"full2049_float32",unsigned(BEAT_NOTES),
        unsigned(esp_rom_get_cpu_ticks_per_us()),BEAT_MINIMAL_FLUX?"minimal":"generic");
    memory("before");
    if(!pipeline.init()){
        std::printf("BEAT_BENCH_FAIL prepare\n");
        return;
    }
    memory("prepared");
    if(!run_packets())return;
    memory("finished");
    if(pipeline.frame_count!=TotalFrames || pipeline.blocks_completed!=Blocks){
        std::printf("BEAT_BENCH_FAIL frames=%u blocks=%u\n",pipeline.frame_count,pipeline.blocks_completed);
        return;
    }
    print_block_results();
    print_summary();
}
