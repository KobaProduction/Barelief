// Test-only full native aubio source observer; declared typed axes are explicit.
#include <mir_classical_ports/aubio/pitch.h>
#include <mir_classical_ports/aubio/onset.h>
#include <mir_classical_ports/aubio/notes.h>
#include <mir_classical_ports/aubio/spectral.h>
#include <mir_classical_ports/aubio/fourier.h>
#include "typed_observer_io.h"
#include "typed_observer_writer.h"
#include "observer_matrix.h"
#include <algorithm>
#include <iostream>
#include "aubio_observer_settings.h"
namespace {
using namespace mir_classical_ports::aubio;
struct PcmRows {std::vector<std::vector<float>> frames;std::vector<float> confidence;};
void pitch_step(PcmRows& rows,PitchPipeline& pitch,std::span<const float> frame){float out=0;if(!pitch.process_hop(frame,out))throw std::runtime_error("pitch rejected");rows.frames.push_back({out});rows.confidence.push_back(pitch.confidence());}
void notes_step(PcmRows& rows,NotesPipeline& notes,std::span<const float> frame){std::array<float,3> out;if(!notes.process_hop(frame,out))throw std::runtime_error("notes rejected");rows.frames.emplace_back(out.begin(),out.end());}
void onset_step(PcmRows& rows,OnsetPipeline& onset,std::span<const float> frame){OnsetObservation out;if(!onset.process_hop_source(frame,out))throw std::runtime_error("onset rejected");rows.frames.push_back({out.onset.peak_position});}
template<class Stage,class Step> PcmRows pcm_rows(Stage& stage,Step step,const std::vector<float>& pcm,std::size_t hop){PcmRows rows;for(std::size_t pos=0;pos<pcm.size();pos+=hop)step(rows,stage,std::span<const float>(pcm.data()+pos,hop));return rows;}
OnsetPipeline onset_stage(const Settings& s){
    OnsetConfig config;config.spectrum={unsigned(s.n),unsigned(s.hop)};config.sample_rate=s.fs;
    if(!onset_source_config(s.variant,config))throw std::runtime_error("unknown onset");OouraBackendFactory fft(std::size_t(s.n)*4);OnsetPipeline result;
    if(!result.prepare_source(config,&fft))throw std::runtime_error("onset preparation rejected");return result;
}
PcmRows capture_pcm(const Settings& s,const std::vector<float>& input){
    if(s.family=="pitch"){PitchPipeline stage(s.variant,s.n,s.hop,s.fs);return pcm_rows(stage,pitch_step,input,s.hop);}
    if(s.family=="notes"){NotesPipeline stage(s.n,s.hop,s.fs);return pcm_rows(stage,notes_step,input,s.hop);}
    auto onset=onset_stage(s);return pcm_rows(onset,onset_step,input,s.hop);
}
void pcm(const Settings& s,const std::vector<float>& input,mir_observer_v2::Writer& writer,const std::string& prefix){
    if(s.hop<1 || input.size()%s.hop)throw std::runtime_error("whole PCM hops required");auto rows=capture_pcm(s,input);
    if(s.family=="pitch")writer.write("confidence",rows.confidence);writer.finish();mir_classical_observer::matrix(prefix,"frames",rows.frames,s.family=="notes"?3:1);
}
bool statistic_method(std::string_view name,SpectralStatistic& method){
    static constexpr std::string_view names[]={"centroid","spread","skewness","kurtosis","slope","decrease","rolloff"};auto at=std::find(std::begin(names),std::end(names),name);
    if(at==std::end(names))return false;method=SpectralStatistic(at-std::begin(names));return true;
}
std::vector<float> statistics(SpectralStatistic method,const std::vector<float>& mag,std::size_t bins){
    std::vector<float> values;for(std::size_t pos=0;pos<mag.size();pos+=bins){float out=0;if(!spectral_statistic(method,{mag.data()+pos,bins},out))throw std::runtime_error("statistic rejected");values.push_back(out);}return values;
}
void descriptor_step(OnsetDescriptor& stage,std::span<const float> mag,std::span<const float> phase,std::vector<float>& values){
    float out=0;if(!stage.process_source(mag,phase,out))throw std::runtime_error("descriptor rejected");values.push_back(out);
}
std::vector<float> descriptors(const Settings& s,const std::vector<float>& mag,const std::vector<float>& phase,std::size_t bins){
    SpectralStatistic statistic;if(statistic_method(s.variant,statistic))return statistics(statistic,mag,bins);
    rhythm_reference_ports::OnsetRecipe method;if(!onset_method(s.variant,method))throw std::runtime_error("unknown descriptor");OnsetDescriptor stage;
    if(!stage.prepare(bins,method))throw std::runtime_error("descriptor preparation rejected");std::vector<float> values;
    for(std::size_t pos=0;pos<mag.size();pos+=bins)descriptor_step(stage,{mag.data()+pos,bins},{phase.data()+pos,bins},values);return values;
}
struct PolarRows {std::vector<std::vector<float>> first,first_phase,second,second_phase;};
void tss_step(PolarRows& rows,TransientSteadySeparation& stage,std::span<const float> mag,std::span<const float> phase){
    std::vector<float> tm(mag.size()),tp(mag.size()),sm(mag.size()),sp(mag.size());if(!stage.process(mag,phase,tm,tp,sm,sp))throw std::runtime_error("TSS rejected");
    rows.first.push_back(tm);rows.first_phase.push_back(tp);rows.second.push_back(sm);rows.second_phase.push_back(sp);
}
void whitening_step(PolarRows& rows,AdaptiveWhitening& stage,std::span<const float> mag,std::span<const float> phase){
    std::vector<float> out(mag.size());if(!stage.process_source(mag,out))throw std::runtime_error("whitening rejected");rows.first.push_back(out);rows.first_phase.emplace_back(phase.begin(),phase.end());
}
PolarRows tss_rows(const Settings& s,const std::vector<float>& mag,const std::vector<float>& phase,std::size_t bins){
    TransientSteadySeparation stage(s.n,s.hop);PolarRows rows;for(std::size_t pos=0;pos<mag.size();pos+=bins)tss_step(rows,stage,{mag.data()+pos,bins},{phase.data()+pos,bins});return rows;
}
PolarRows whitening_rows(const Settings& s,const std::vector<float>& mag,const std::vector<float>& phase,std::size_t bins){
    AdaptiveWhitening stage;rhythm_reference_ports::SpectralWhiteningConfig config;config.frame_period_s=float(s.hop)/float(s.fs);
    if(!stage.prepare_source(bins,config))throw std::runtime_error("whitening preparation rejected");PolarRows rows;
    for(std::size_t pos=0;pos<mag.size();pos+=bins)whitening_step(rows,stage,{mag.data()+pos,bins},{phase.data()+pos,bins});return rows;
}
void write_polar(const PolarRows& rows,bool tss,std::size_t bins,const std::string& prefix){
    mir_classical_observer::matrix(prefix,tss?"transient_norm":"whitened_norm",rows.first,bins);mir_classical_observer::matrix(prefix,tss?"transient_phas":"whitened_phas",rows.first_phase,bins);
    if(tss){mir_classical_observer::matrix(prefix,"steady_norm",rows.second,bins);mir_classical_observer::matrix(prefix,"steady_phas",rows.second_phase,bins);}
}
void spectral(const Settings& s,const std::vector<float>& mag,const std::vector<float>& phase,mir_observer_v2::Writer& writer,const std::string& prefix){
    auto bins=std::size_t(s.n/2+1);if(mag.size()%bins || mag.size()!=phase.size())throw std::runtime_error("spectral extent mismatch");
    if(s.family=="specdesc"){writer.write("descriptor",descriptors(s,mag,phase,bins));return;}
    bool tss=s.family=="tss";auto rows=tss?tss_rows(s,mag,phase,bins):whitening_rows(s,mag,phase,bins);writer.finish();write_polar(rows,tss,bins,prefix);
}
}
int main(int argc,char** argv){
    try{
        if(argc!=9)throw std::runtime_error("FAMILY VARIANT N H FS INPUT_F32 PHASE_F32_OR_DASH PREFIX");Settings s{argv[1],argv[2],std::stoi(argv[3]),std::stoi(argv[4]),std::stoi(argv[5])};
        auto input=mir_observer::read_vector<float>(argv[6]);mir_observer_v2::Writer writer(argv[8]);
#ifdef MIR_AUBIO_GRAPH_OBSERVER
        const auto phase=std::string_view(argv[7])=="-"?std::vector<float>{}:mir_observer::read_vector<float>(argv[7]);
        mir_aubio_graph_observer::capture(s,input,phase,writer,argv[8]);
#else
        if(std::string(argv[7])=="-")pcm(s,input,writer,argv[8]);else spectral(s,input,mir_observer::read_vector<float>(argv[7]),writer,argv[8]);
#endif
        writer.finish();return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 21;}
}
