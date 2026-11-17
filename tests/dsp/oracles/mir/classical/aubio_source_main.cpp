// Test-only source getters/control/reset capture; complete source onset pipeline.
#include <mir_classical_ports/aubio/onset.h>
#include <mir_classical_ports/aubio/fourier.h>
#include "typed_observer_io.h"
#include "typed_observer_writer.h"
#include <iostream>
namespace {
using namespace mir_classical_ports::aubio;
struct Rows {
    std::vector<float> onset,descriptor,thresholded,last_seconds,last_ms,threshold,silence,compression,whitening;
    std::vector<std::uint32_t> last_sample,delay,interval;
    std::vector<std::int32_t> kind;
    void append(const OnsetPipeline& s,float position,std::int32_t row_kind) {
        onset.push_back(position);descriptor.push_back(s.descriptor());thresholded.push_back(s.thresholded_descriptor());
        last_sample.push_back(s.last_onset_sample_source());last_seconds.push_back(s.last_onset_seconds_source());last_ms.push_back(s.last_onset_milliseconds_source());
        delay.push_back(s.delay_samples_source());interval.push_back(s.minimum_interval_samples_source());
        threshold.push_back(s.threshold());silence.push_back(s.silence_db());compression.push_back(s.compression_source());
        whitening.push_back(s.whitening_enabled()?1.f:0.f);kind.push_back(row_kind);
    }
    void write(const char* prefix) {
        mir_observer_v2::Writer w(prefix);w.write("onset",onset);w.write("descriptor",descriptor);w.write("thresholded",thresholded);
        w.write("last_sample",last_sample);w.write("last_seconds",last_seconds);w.write("last_milliseconds",last_ms);
        w.write("delay_samples",delay);w.write("minimum_interval_samples",interval);w.write("threshold",threshold);w.write("silence",silence);
        w.write("compression",compression);w.write("whitening",whitening);w.write("row_kind",kind);w.finish();
    }
};
void controls(OnsetPipeline& s,std::string_view profile) {
    if(profile=="default")return;
    if(profile!="custom")throw std::invalid_argument("unknown source control profile");
    if(!s.set_threshold_source(.2f) || !s.set_silence_source(-80.f) || !s.set_compression_source(2.5f) ||
       !s.set_whitening_source(2u) || !s.set_delay_samples_source(17u) || !s.set_minimum_interval_samples_source(0u))throw std::invalid_argument("source controls rejected");
}
OnsetPipeline prepare(const char* method,unsigned n,unsigned hop,unsigned fs,const char* profile) {
    OnsetConfig c;c.spectrum={n,hop};c.sample_rate=fs;
    if(!onset_source_config(method,c))throw std::invalid_argument("source method rejected");
    OouraBackendFactory factory(n);OnsetPipeline s;
    if(!s.prepare_source(c,&factory))throw std::invalid_argument("source preparation rejected");
    controls(s,profile);return s;
}
void execute(OnsetPipeline& s,std::span<const float> pcm,unsigned hop,std::size_t reset_at,const char* prefix) {
    if(!hop || pcm.empty() || pcm.size()%hop)throw std::invalid_argument("complete nonempty source hops required");
    Rows rows;rows.append(s,0,0);
    for(std::size_t i=0;i<pcm.size()/hop;++i){
        if(i==reset_at){s.reset();rows.append(s,0,2);}
        OnsetObservation out;if(!s.process_hop_source(pcm.subspan(i*hop,hop),out))throw std::runtime_error("source hop rejected");
        rows.append(s,out.onset.peak_position,1);
    }
    rows.write(prefix);
}
}
int main(int argc,char** argv) {
    try {
        if(argc!=9)throw std::invalid_argument("METHOD N H FS INPUT_F32 PREFIX RESET_AT PROFILE");
        unsigned n=std::stoul(argv[2]),hop=std::stoul(argv[3]),fs=std::stoul(argv[4]);
        auto s=prepare(argv[1],n,hop,fs,argv[8]);auto pcm=mir_observer::read_vector<float>(argv[5]);
        execute(s,pcm,hop,std::stoull(argv[7]),argv[6]);return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 21;}
}
