#include <rhythm_replay/replay.h>
#include <QCoreApplication>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <stdexcept>

namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
QByteArray contents(const QString& path) {
    QFile file(path);require(file.open(QIODevice::ReadOnly),"Read replay evidence");return file.readAll();
}
void wave_header(QDataStream& out,unsigned rate,unsigned samples) {
    out.writeRawData("RIFF",4);out<<quint32(36+2*samples);out.writeRawData("WAVEfmt ",8);
    out<<quint32(16)<<quint16(1)<<quint16(1);
    out<<quint32(rate)<<quint32(rate*2)<<quint16(2)<<quint16(16);
    out.writeRawData("data",4);out<<quint32(samples*2);
}
float test_sample(unsigned sample,unsigned rate) {
    const double time=double(sample)/rate;
    const double envelope=sample%(rate/2)<rate/16?1.:.05;
    double value=0;
    for(unsigned tone=0;tone<8;++tone)
        value+=.02*envelope*std::sin(2*std::numbers::pi*((tone+1)*167.+7*std::sin(time))*time+.13*tone);
    return float(value);
}
QString write_audio(const QString& root,unsigned rate,unsigned samples,bool silent=false) {
    const auto path=root+"/input.wav";QFile file(path);require(file.open(QIODevice::WriteOnly),"Write test WAV");
    QDataStream stream(&file);stream.setByteOrder(QDataStream::LittleEndian);wave_header(stream,rate,samples);
    for(unsigned i=0;i<samples;++i)stream<<qint16(silent?0:std::lround(test_sample(i,rate)*32767));
    require(stream.status()==QDataStream::Ok,"Write complete test PCM");return path;
}
QByteArray event_observations(const QString& root) {
    QByteArray result;
    const auto lines=contents(root+"/events.csv").split('\n');
    for(const auto& line:lines){
        if(line.isEmpty() || line.startsWith("stream,"))continue;
        auto fields=line.split(',');require(fields.size()==7,"Event schema");fields.removeAt(4);
        result+=fields.join(',')+'\n';
    }
    return result;
}
QByteArray reference_observations(const QString& root,bool silent=false) {
    QByteArray result;
    constexpr std::array methods{"spectral_flux","complex_difference","phase_deviation","high_frequency_content","mel_flux","max_filter_flux"};
    std::uint64_t ordinal=0;
    const auto lines=contents(root+"/reference_envelopes.csv").split('\n');
    for(const auto& line:lines){
        if(line.isEmpty() || line.startsWith("method,"))continue;
        auto fields=line.split(',');require(fields.size()==11,"Reference envelope CSV schema");
        require(fields[0]==methods[ordinal%methods.size()] && fields[1].toULongLong()==ordinal/methods.size()+1,
            "Reference envelopes use source-window and declared method order");
        ++ordinal;
        require(fields[2].toUInt()==44100 && fields[4].toUInt()==2048,"Reference sample clock and complete FFT window");
        require(fields[3].toLongLong()==qint64(fields[1].toULongLong()-1)*512,"Fixed hop is independent of packet and baseline cadence");
        require(fields[8].toDouble()>=fields[7].toDouble(),"Source readiness never precedes window end");
        const auto value=fields[10].toDouble();require(std::isfinite(value) && (!silent || value==0),"Finite raw envelopes and silent zeros");
        fields.removeAt(8);result+=fields.join(',')+'\n';
    }
    return result;
}
void equal_reference_observations(const QString& first,const QString& second) {
    const auto expected=reference_observations(first),actual=reference_observations(second);
    if(expected==actual)return;
    const auto a=expected.split('\n'),b=actual.split('\n');
    for(qsizetype row=0;row<std::min(a.size(),b.size());++row)if(a[row]!=b[row]){
        std::fprintf(stderr,"Reference envelope mismatch row=%lld\nexpected=%s\nactual=%s\n",
            static_cast<long long>(row),a[row].constData(),b[row].constData());break;
    }
    std::fprintf(stderr,"Reference envelope line counts: %lld/%lld\n",static_cast<long long>(a.size()),static_cast<long long>(b.size()));
    require(false,"Native descriptors and source times are packet invariant");
}
void verify_reference_trace(const QString& first,const QString& second) {
    const auto summary=QJsonDocument::fromJson(contents(first+"/summary.json")).object().value("reference").toObject();
    require(summary.value("hop_samples").toInt()==512 && !summary.value("center").toBool(),"Recorded native causal configuration");
    const auto samples=summary.value("pcm_samples").toInt(),frames=summary.value("frames").toInt();
    require(frames==1+(samples-2048)/512 && summary.value("methods").toArray().size()==6,"Six native descriptors per complete window");
    const auto stages=summary.value("trace").toArray();require(stages.size()==5,"Explicit optional intermediate trace");
    for(const auto& item:stages){
        const auto stage=item.toObject();const auto name=stage.value("file").toString();
        const auto data=contents(first+'/'+name);
        require(data.size()==stage.value("frames").toInteger()*stage.value("width").toInteger()*4,"Binary Float32 dimensions and no text header");
        require(data==contents(second+'/'+name),"Complete reference PCM/FFT/Mel/dB is invariant to packet partitions");
    }
    equal_reference_observations(first,second);
}
void verify_fourier_phases(const QString& directory,bool silent=false) {
    const auto magnitudes=contents(directory+"/tempograms.csv").split('\n');
    const auto phases=contents(directory+"/fourier_phases.csv").split('\n');
    require(phases.size()==magnitudes.size() && phases[0].endsWith("phase_rad"),"Every exported magnitude has a matched explicit phase");
    bool nonzero=false;
    for(qsizetype row=1;row<phases.size();++row){
        if(phases[row].isEmpty())continue;
        const auto phase=phases[row].split(','),magnitude=magnitudes[row].split(',');
        require(phase.size()==7 && magnitude.size()==7,"Phase CSV schema");
        for(int field=0;field<6;++field)require(phase[field]==magnitude[field],"Phase shares source timestamp, occupancy, bin and Hz");
        const auto value=phase[6].toDouble();
        require(std::isfinite(value) && std::abs(value)<=3.141593,"Finite phase in radians");
        if(silent || magnitude[6].toDouble()==0)require(value==0,"Zero complex bin has zero phase");
        nonzero=nonzero || std::abs(value)>.01;
    }
    require(silent || nonzero,"Changing tones exercise nontrivial Fourier phase");
}
void packet_partition_and_short_tail() {
    QTemporaryDir temporary;require(temporary.isValid(),"Temporary replay fixture");
    constexpr unsigned rate=44100,samples=3*rate+17;
    const auto audio=write_audio(temporary.path(),rate,samples);
    const auto first=temporary.path()+"/packet256",second=temporary.path()+"/packet64";
    const auto a=rhythm_replay::run({audio,first,1024,60,true}),b=rhythm_replay::run({audio,second,64,60,true});
    if(!a.success || !b.success)std::fprintf(stderr,"replay errors: %s / %s\n",qPrintable(a.error),qPrintable(b.error));
    require(a.success && b.success,"Both packet partitions complete");
    require(a.input_samples==samples && b.input_samples==samples,"Short final packet is retained without padding");
    require(a.source_rate==rate && b.source_rate==rate,"Native Fs is explicit");
    if(a.analysis_frames!=180 || b.analysis_frames!=180)
        std::fprintf(stderr,"Replay cadence mismatch: stream=compact_float:1007 expected=180 formula=floor(%u*60/%u)=%llu packet_a=1024 actual_a=%llu input_a=%llu Fs_a=%u packet_b=64 actual_b=%llu input_b=%llu Fs_b=%u\n",
            samples,rate,static_cast<unsigned long long>(std::uint64_t(samples)*60/rate),
            static_cast<unsigned long long>(a.analysis_frames),static_cast<unsigned long long>(a.input_samples),a.source_rate,
            static_cast<unsigned long long>(b.analysis_frames),static_cast<unsigned long long>(b.input_samples),b.source_rate);
    require(a.analysis_frames==180 && b.analysis_frames==180,"Only complete cadence deadlines produce frames");
    verify_reference_trace(first,second);
    require(contents(first+"/features.csv")==contents(second+"/features.csv"),"Shared frontend values and source times are packet invariant");
    require(contents(first+"/tempograms.csv")==contents(second+"/tempograms.csv"),"Production Fourier snapshots are packet invariant");
    require(contents(first+"/fourier_phases.csv")==contents(second+"/fourier_phases.csv"),"Fourier phase and its source time are packet invariant");
    require(contents(first+"/correlations.csv")==contents(second+"/correlations.csv"),"Linear correlation snapshots are packet invariant");
    require(contents(first+"/tempo_candidates.csv")==contents(second+"/tempo_candidates.csv"),"Refined evidence is packet invariant");
    require(event_observations(first)==event_observations(second),"Onsets are packet invariant; readiness is separate");
    require(!event_observations(first).isEmpty(),"Eight changing tones exercise detected attacks");
    verify_fourier_phases(first);
}
void verify_silent_correlations(const QString& directory) {
    const auto lines=contents(directory+"/correlations.csv").split('\n');unsigned rows=0;
    for(const auto& line:lines){
        if(line.isEmpty() || line.startsWith("window,"))continue;
        const auto fields=line.split(',');require(fields.size()==7,"Correlation CSV schema");
        require(fields[6].toDouble()==0,"Silent ACF has no support");
        require(std::abs(fields[5].toDouble()-fields[4].toDouble()/45)<1e-12,"Explicit 45 Hz ACF lag coordinates");
        require(fields[3].toUInt()==fields[1].toUInt(),"ACF occupancy paired by matching sequence");++rows;
    }
    require(rows==7*2*121,"First and every fifteenth ACF frame exported");
}
void silence_and_explicit_cadence() {
    QTemporaryDir temporary;require(temporary.isValid(),"Silence fixture");
    constexpr unsigned rate=48000,samples=rate*2+37;
    const auto audio=write_audio(temporary.path(),rate,samples,true),out=temporary.path()+"/result";
    const auto result=rhythm_replay::run({audio,out,127,45});
    if(!result.success)std::fprintf(stderr,"silence error: %s\n",qPrintable(result.error));
    require(result.success && result.input_samples==samples && result.analysis_frames==90,"45 Hz cadence and EOF");
    require(event_observations(out).isEmpty(),"Silence creates no attacks");
    const auto summary=QJsonDocument::fromJson(contents(out+"/summary.json")).object();
    require(!reference_observations(out,true).isEmpty(),"Silent native branch is observed alongside the 45 Hz baseline");
    require(!QFile::exists(out+"/reference_pcm.f32"),"Intermediate binary traces are opt-in");
    require(summary["analysis_rate"].toInt()==45 && summary["source_rate"].toInt()==48000,"Recorded declared clocks");
    const auto streams=summary["streams"].toArray();
    for(const auto& stream:streams){
        const auto entry=stream.toObject();require(entry["frames"].toInt()==90 && entry["maximum"].toDouble()==0,"Every silence stream is valid zero");
    }
    const auto lines=contents(out+"/tempograms.csv").split('\n');unsigned rows=0;
    for(const auto& line:lines){
        if(line.isEmpty() || line.startsWith("window,"))continue;
        const auto fields=line.split(',');require(fields.size()==7,"Tempogram CSV schema");
        const auto size=fields[0].toUInt();const auto bin=fields[4].toUInt();++rows;
        require(bin<=size/2 && fields[6].toDouble()==0 && std::abs(fields[5].toDouble()-double(bin)*45/size)<1e-12,"Silent Fourier includes Nyquist at the explicit 45 Hz analysis rate");
        require(fields[3].toUInt()==fields[1].toUInt(),"Short history records actual occupancy");
    }
    require(rows==7*(257+2049),"First and every fifteenth complete nonnegative Fourier row exported");
    verify_silent_correlations(out);
    verify_fourier_phases(out,true);
}
void float_analyzer_reuses_the_same_frontend() {
    QTemporaryDir temporary;require(temporary.isValid(),"Float analyzer fixture");
    const auto audio=write_audio(temporary.path(),44100,44100*3+17);
    const auto linear=temporary.path()+"/float";
    const auto result=rhythm_replay::run({audio,linear});
    require(result.success && result.analysis_frames==180,"Canonical linear analyzer history executes");
    const auto summary=QJsonDocument::fromJson(contents(linear+"/summary.json")).object();
    require(summary["analyzer_input"].toString()=="float32-linear","Recorded direct Float32 path");
    const auto streams=summary["streams"].toArray();bool bounded=false;
    for(const auto& value:streams){
        const auto stream=value.toObject();if(stream["stream"].toString()!="compact_float")continue;
        bounded=stream["minimum"].toDouble()>=0 && std::isfinite(stream["maximum"].toDouble());
    }
    require(bounded && streams.size()==3,"Unquantized streams are finite and retain headroom");
    const auto nodes=QJsonDocument::fromJson(contents(linear+"/graph.json")).object()["nodes"].toArray();
    unsigned found=0;
    for(const auto& value:nodes){
        const auto node=value.toObject();const auto id=node["id"].toInt();
        require(node["kind"].toString()!="SpectralQuantize" && id!=1112 && id!=1113,"No quantization/restoration in analysis graph");
        if(id!=7 && id!=1302)continue;
        const auto port=node["outputs"].toArray().at(0).toObject();++found;
        require(port["contract"].toObject()["dtype"].toString()=="Float32","Both feature histories retain Float32");
    }
    require(found==2,"Both prepared histories are present");
}
void maximum_packet_and_cadence_capacity() {
    QTemporaryDir temporary;require(temporary.isValid(),"Maximum packet cadence fixture");
    constexpr unsigned rate=44100,samples=rate+17;
    const auto audio=write_audio(temporary.path(),rate,samples);
    const auto result=rhythm_replay::run({audio,temporary.path()+"/result",4096,30});
    if(!result.success)std::fprintf(stderr,"maximum packet replay error: %s\n",qPrintable(result.error));
    require(result.success,"Maximum packet and slow cadence execute without FIFO loss or underrun");
    require(result.input_samples==samples && result.source_rate==rate && result.analysis_frames==30,"Maximum packet preserves real EOF and complete 30 Hz deadlines");
}
void refined_candidates_from_production_history() {
    QTemporaryDir temporary;require(temporary.isValid(),"Refined evidence fixture");
    const auto audio=write_audio(temporary.path(),44100,12*44100+17),out=temporary.path()+"/result";
    const auto result=rhythm_replay::run({audio,out});
    if(!result.success)std::fprintf(stderr,"tempo replay error: %s\n",qPrintable(result.error));
    require(result.success,"Twelve second production history executes");
    const auto summary=QJsonDocument::fromJson(contents(out+"/summary.json")).object()["tempo_evidence"].toObject();
    require(summary["frames"].toInt()==int(result.analysis_frames) &&
            summary["snapshots"].toInt()>0 && summary["rows"].toInt()>=summary["snapshots"].toInt() &&
            summary["confirmed_decision"].isBool() && !summary["confirmed_decision"].toBool(),
            "Replay counts all analysis frames and emits candidate snapshots");
    const auto lines=contents(out+"/tempo_candidates.csv").split('\n');bool warmup=false,found=false;
    for(const auto& line:lines){
        if(line.isEmpty() || line.startsWith("frame,"))continue;
        const auto fields=line.split(',');require(fields.size()==15,"Refined evidence schema");
        const auto time=fields[1].toDouble();const bool available=fields[4].toUInt()!=0;
        if(fields[2].toUInt()<240 && fields[3].toUInt()<240){
            require(!available,"Explicit real-sample warmup cannot publish a candidate");warmup=true;
        }
        if(!available)continue;
        const auto bpm=fields[6].toDouble(),score=fields[7].toDouble();
        require(fields[5].toUInt()<8 && bpm>=40 && bpm<=240 && score>=0 && score<=1,"Bounded candidate values");
        found=found || (time>=8 && std::abs(bpm/120-1)<.02);
    }
    require(warmup && found,"Same eight tone frontend retains the 120 BPM modulation hypothesis");
}
void refuses_existing_output_and_invalid_input() {
    QTemporaryDir temporary;require(temporary.isValid(),"Protected output fixture");
    const auto audio=write_audio(temporary.path(),48000,1024),out=temporary.path()+"/existing";
    require(QDir().mkpath(out),"Create protected fixture");
    QFile sentinel(out+"/.protected");require(sentinel.open(QIODevice::WriteOnly),"Create sentinel");sentinel.write("original");sentinel.close();
    const auto result=rhythm_replay::run({audio,out});
    require(!result.success && result.error.contains("empty"),"Existing hidden content refuses overwrite");
    require(contents(sentinel.fileName())=="original" && !QFile::exists(out+"/events.csv"),"Existing output preserved");
    const auto invalid=rhythm_replay::run({audio,temporary.path()+"/invalid",0});
    require(!invalid.success && !QDir(temporary.path()+"/invalid").exists(),"Invalid options do not create output");
}
QString write_accent_audio(const QString& path,const std::array<unsigned,5>& attacks) {
    constexpr unsigned rate=48000,samples=3*rate,burst_samples=1680;
    std::array<qint16,burst_samples> burst{};
    std::uint32_t noise=19;
    for(auto& x:burst){
        noise=1664525U*noise+1013904223U;
        x=qint16(int(noise>>16)/2-16384);
    }
    QFile file(path);require(file.open(QIODevice::WriteOnly),"Write contextual accent fixture");
    QDataStream out(&file);out.setByteOrder(QDataStream::LittleEndian);wave_header(out,rate,samples);
    for(unsigned i=0;i<samples;++i){
        const auto start=std::upper_bound(attacks.begin(),attacks.end(),i);
        const auto offset=start==attacks.begin()?burst_samples:i-*std::prev(start);
        out<<(offset<burst_samples?burst[offset]:qint16{});
    }
    require(out.status()==QDataStream::Ok,"Write complete contextual PCM");
    return path;
}
QJsonArray contextual_attacks(const QString& audio,const QString& out) {
    rhythm_replay::Options options{audio,out};options.beat_graph=rhythm_replay::BeatGraph::StreamingRhythm;
    options.streaming_timing=rhythm_replay::StreamingTimingMode::CorrectedPaced;
    options.compute_workers=1;options.streaming_postdurational_accents=true;
    const auto run=rhythm_replay::run(options);
    if(!run.success)std::fprintf(stderr,"contextual replay failed: %s\n",qPrintable(run.error));
    require(run.success,"Corrected ordinary PCM replay reaches the contextual consumer");
    const auto report=QJsonDocument::fromJson(contents(out+"/streaming-pcm-evidence.json")).object();
    const auto sidecar=report["contextual_accents"].toObject();const auto rows=sidecar["records"].toArray();
    const auto frames=report["frames"].toArray();
    require(report["run"].toObject()["complete"].toBool() && sidecar["complete_issued_delivery"].toBool(),
        "Exact sidecar delivery for the real issued cohorts");
    require(rows.size()==frames.size(),"Every complete fixture window has one real contextual receipt");
    QJsonArray events;
    for(qsizetype i=0;i<rows.size();++i){
        auto event=rows[i].toObject();
        if(event["event_sequence"].isNull())continue;
        const auto raw=frames[i].toObject()["acoustic_event"].toObject();
        require(raw["sequence"]==event["event_sequence"] && raw["raw_t_obs_s"]==event["t_obs_s"] &&
            raw["kind"].toInt(-1)==4 && raw["group"].toInt(-1)==0,"Original acoustic event and its Unknown kind stay intact");
        event["attack_strength"]=raw["strength"];
        events.append(event);
    }
    return events;
}
std::uint64_t unsigned_json(const QJsonValue& value) {
    bool ok=false;const auto result=value.toString().toULongLong(&ok);
    require(ok,"Exact integer contextual receipt field");return result;
}
void check_contextual_gaps(const QJsonArray& events,unsigned earlier_gap) {
    require(events.size()==5,"Each ordinary PCM fixture must yield exactly its five confirmed candidate attacks");
    for(qsizetype i=1;i<events.size();++i){
        const auto before=unsigned_json(events[i-1].toObject()["window_start_sample"]);
        const auto after=unsigned_json(events[i].toObject()["window_start_sample"]);
        require(after>before && after-before==(i==4?18000:earlier_gap),"Actual attack-apex tick gaps match the model fixture");
    }
    for(qsizetype i=0;i<4;++i){
        const auto row=events[i].toObject();
        require(row["status"]=="context_unavailable" && row["salience"].isNull(),"Partial history is unavailable, not zero salience");
    }
}
void postdurational_accent_from_pcm() {
    QTemporaryDir directory;require(directory.isValid(),"Contextual integration directory");
    const auto path=directory.path();
    const auto faster=write_accent_audio(path+"/faster.wav",{60000,72000,84000,96000,120000});
    const auto even=write_accent_audio(path+"/even.wav",{24000,48000,72000,96000,120000});
    const auto fast_events=contextual_attacks(faster,path+"/faster"),even_events=contextual_attacks(even,path+"/even");
    check_contextual_gaps(fast_events,9000);check_contextual_gaps(even_events,18000);
    const auto a=fast_events.last().toObject(),b=even_events.last().toObject();
    require(a["t_obs_s"]==b["t_obs_s"] && a["window_start_sample"]==b["window_start_sample"] &&
        a["attack_strength"].isDouble() && a["attack_strength"]==b["attack_strength"],
        "Both arms share the same final attack coordinate and acoustic strength");
    require(a["status"]=="predicted" && std::abs(a["salience"].toDouble()-1./3)<1e-12 &&
        b["status"]=="no_accent" && b["salience"].isDouble() && b["salience"].toDouble()==0,
        "Equal current gap produces distinct predictions from strictly prior periods");
    require(a["supporting_event_sequences"].toArray().size()==5 && a["t_support_s"].toDouble()>=a["t_obs_s"].toDouble() &&
        unsigned_json(a["source_offer_ns"])<=unsigned_json(a["input_ready_ns"]) &&
        unsigned_json(a["input_ready_ns"])<=unsigned_json(a["result_ready_ns"]) &&
        unsigned_json(a["result_ready_ns"])<=unsigned_json(a["owner_publication_ns"]),
        "Contextual prediction uses actual event support and owner timing");
}
float tonal_voice(unsigned sample,unsigned attack,double frequency,double amplitude) {
    constexpr unsigned release=144000;
    if(sample<attack || sample>=release)return 0.f;
    const auto edge=std::min({sample-attack,release-sample,240u});
    const auto envelope=.5-.5*std::cos(std::numbers::pi*double(edge)/240.);
    return float(amplitude*envelope*std::sin(2*std::numbers::pi*frequency*double(sample-attack)/48000.));
}
void write_tonal_pcm(const QString& path,bool overlap) {
    constexpr quint32 rate=48000,samples=192000,bytes=samples*sizeof(float);
    QFile file(path);require(file.open(QIODevice::WriteOnly),"Write tonal Float32 fixture");
    QDataStream out(&file);out.setByteOrder(QDataStream::LittleEndian);
    out.setFloatingPointPrecision(QDataStream::SinglePrecision);
    out.writeRawData("RIFF",4);out<<quint32(36+bytes);out.writeRawData("WAVEfmt ",8);
    out<<quint32(16)<<quint16(3)<<quint16(1)<<rate<<quint32(rate*4)<<quint16(4)<<quint16(32);
    out.writeRawData("data",4);out<<bytes;
    const auto c5=440.*std::exp2(3./12.);
    for(unsigned i=0;i<samples;++i)out<<(tonal_voice(i,24000,440.,.5)+(overlap?tonal_voice(i,96000,c5,.2):0.f));
    require(out.status()==QDataStream::Ok,"Complete lossless tonal Float32 PCM");
}
void check_note_confirmation(const QJsonObject& sidecar,const QJsonObject& frame,std::uint64_t origin) {
    const auto event=frame["acoustic_event"].toObject();
    const auto dependency=frame["feature_dependency"].toObject();
    const auto confirming=unsigned_json(frame["window"].toObject()["target_sample_begin"]);
    const auto apex=unsigned_json(sidecar["window_start_sample"]);
    const auto ready=event["raw_t_ready_s"].toDouble(-1);
    const auto offer=unsigned_json(dependency["offer_monotonic_ns"]);
    const auto result=unsigned_json(sidecar["result_ready_ns"]);
    const auto owner=unsigned_json(sidecar["owner_publication_ns"]);
    require(event["sequence"]==sidecar["event_sequence"] && event["raw_t_obs_s"]==sidecar["t_obs_s"] &&
        confirming>apex && (confirming-apex)%600==0 &&
        frame["content"].toObject()["center_s"].toDouble()>sidecar["t_obs_s"].toDouble() &&
        unsigned_json(dependency["accepted_source_end"])>=((confirming+4096)*48000+35999)/36000,
        "P14 attack is confirmed by a later real hop with accepted RAW coverage");
    require(origin<=offer && offer<=result && result<=owner &&
        ready>=double(offer-origin)*1e-9-1e-9 && ready<=double(result-origin)*1e-9+1e-9,
        "Actual P14 ready is in the pinned source-to-owner clock");
    require(sidecar["status"]=="context_unavailable" && sidecar["salience"].isNull() &&
        sidecar["supporting_event_sequences"].toArray().isEmpty(),
        "Fewer than five confirmed events leave P20 context unavailable");
}
void note_receiver_join(const QJsonObject& sidecar,const QJsonObject& frame,std::uint64_t origin) {
    const auto publication=frame["publication"].toObject();
    const auto receiver=publication["replay_receiver_acceptance"].toObject();
    const auto dependency=frame["feature_dependency"].toObject();
    const auto projection=frame["projection"].toObject();
    require(projection["complete_port_mask"].toInt()==255 && projection["legacy_complete_port_mask"].toInt()==4095,
        "Tonal fixture reaches every Native output");
    require(sidecar["context_generation"]==receiver["prepared_context_generation"] &&
        sidecar["invocation"]==receiver["producer_invocation"] && sidecar["analysis_version"]==receiver["analysis_version"] &&
        sidecar["kernel_profile"]==receiver["kernel_profile"] && sidecar["trigger_ingress_ticket"]==receiver["ingress_ticket"] &&
        frame["key"].toObject()["epoch"]==receiver["source_epoch"] &&
        sidecar["trigger_accepted_source_end"]==dependency["accepted_source_end"] &&
        unsigned_json(dependency["accepted_source_end"])<=unsigned_json(receiver["accepted_source_frontier_end"]),
        "Tonal context and all20 receiver have the same real trigger and lineage");
    require(unsigned_json(sidecar["owner_publication_ns"])<=unsigned_json(receiver["monotonic_ns"]),
        "Receiver readback follows the actual owner clock receipt");
    if(!sidecar["event_sequence"].isNull())check_note_confirmation(sidecar,frame,origin);
}
QJsonArray read_note_attacks(const QString& out,const QString& mode) {
    const auto report=QJsonDocument::fromJson(contents(out+"/streaming-pcm-evidence.json")).object();
    const auto summary=QJsonDocument::fromJson(contents(out+"/summary.json")).object();
    require(summary["policy"].toObject()["note_onsets"]==mode,"Tonal receipt records the selected onset mode");
    const auto context=report["contextual_accents"].toObject();
    const auto rows=context["records"].toArray(),frames=report["frames"].toArray();
    const auto origin=unsigned_json(report["timing_binding"].toObject()["monotonic_origin_ns"]);
    require(report["run"].toObject()["complete"].toBool() && context["complete_issued_delivery"].toBool() &&
        rows.size()==234 && frames.size()==rows.size(),"All 234 corrected Native windows reach the same contextual receiver");
    QJsonArray events;
    for(qsizetype i=0;i<rows.size();++i){
        const auto row=rows[i].toObject();
        note_receiver_join(row,frames[i].toObject(),origin);
        if(!row["event_sequence"].isNull())events.append(row["t_obs_s"]);
    }
    const auto description=QJsonDocument(events).toJson(QJsonDocument::Compact);
    std::printf("%s actual confirmed tonal events %s\n",qPrintable(out),description.constData());
    return events;
}
QJsonArray paced_note_attacks(const QString& input,const QString& out,const QString& mode) {
    rhythm_replay::Options options{input,out};
    options.beat_graph=rhythm_replay::BeatGraph::StreamingRhythm;options.compute_workers=1;options.packet_samples=4096;
    options.streaming_timing=rhythm_replay::StreamingTimingMode::CorrectedPaced;
    options.streaming_owner_timing="[[9,9,9,9,9,9,9,9],0.17,0]";
    options.streaming_postdurational_accents=true;options.streaming_note_onsets=mode;
    const auto run=rhythm_replay::run(options);
    if(!run.success)std::fprintf(stderr,"tonal replay failed: %s\n",qPrintable(run.error));
    require(run.success && run.source_rate==48000 && run.input_samples==192000,"Paced tonal source and graph complete");
    return read_note_attacks(out,mode);
}
void check_note_times(const QJsonArray& actual,std::initializer_list<double> expected) {
    require(actual.size()==qsizetype(expected.size()),"Tonal arm emits only the expected attacks");
    qsizetype i=0;
    for(const double time:expected)
        require(std::abs(actual[i++].toDouble()-time)<=.07,"Exact controlled attack/release is within its frozen 70 ms tolerance");
}
void paced_tonal_onset_gate(const QString& previous={}) {
    QTemporaryDir temporary;require(temporary.isValid(),"Tonal integration directory");
    const auto archived=qEnvironmentVariable("BARELIEF_NOTE_A3_EVIDENCE");
    const auto path=archived.isEmpty()?temporary.path():archived;
    require(QDir().mkpath(path),"Create tonal integration evidence directory");
    const auto control=path+"/control.wav",positive=path+"/positive.wav";
    write_tonal_pcm(control,false);write_tonal_pcm(positive,true);
    if(!previous.isEmpty())require(contents(previous+"/control.wav")==contents(control),"Prior control uses the same exact Float32 input");
    const auto legacy_path=(previous.isEmpty()?path:previous)+"/legacy-control";
    const auto legacy_control=previous.isEmpty()?paced_note_attacks(control,legacy_path,"legacy"):read_note_attacks(legacy_path,"legacy");
    const auto legacy_positive=paced_note_attacks(positive,path+"/legacy-positive","legacy");
    const auto local_control=paced_note_attacks(control,path+"/local-control","local-peak");
    const auto local_positive=paced_note_attacks(positive,path+"/local-positive","local-peak");
    require(contents(legacy_path+"/graph.json")==contents(path+"/local-control/graph.json") &&
        contents(path+"/legacy-positive/graph.json")==contents(path+"/local-positive/graph.json"),
        "Both onset policies run the same warm graph");
    check_note_times(legacy_control,{.5,3.});check_note_times(legacy_positive,{.5,2.,3.});
    check_note_times(local_control,{.5});check_note_times(local_positive,{.5,2.});
}
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    try{
        if(app.arguments().contains("--tempo-evidence")){refined_candidates_from_production_history();return 0;}
        if(app.arguments().contains("--contextual-accent")){postdurational_accent_from_pcm();return 0;}
        if(app.arguments().contains("--note-onsets")){paced_tonal_onset_gate();return 0;}
        if(app.arguments().size()==3 && app.arguments().at(1)=="--continue-note-onsets"){
            paced_tonal_onset_gate(app.arguments().at(2));return 0;
        }
        packet_partition_and_short_tail();maximum_packet_and_cadence_capacity();silence_and_explicit_cadence();float_analyzer_reuses_the_same_frontend();refuses_existing_output_and_invalid_input();return 0;
    }
    catch(const std::exception& error){std::fprintf(stderr,"FAIL rhythm replay: %s\n",error.what());return 1;}
}
