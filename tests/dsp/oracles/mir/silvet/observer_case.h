// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "event_columns.h"
#include "typed_observer_io.h"
#include <algorithm>
#include <map>
namespace mir_e_test {
struct Request {
    std::string variant,input,prefix;int rate=0;std::size_t block=0;
    int step=-1,start_sec=0,start_nsec=0,reset_at=-1;
    std::map<std::string,float> parameters;
};
inline void extended_options(Request& result,int argc,char** argv) {
    if (argc<10) return;
    result.step=std::stoi(argv[6]);result.start_sec=std::stoi(argv[7]);result.start_nsec=std::stoi(argv[8]);result.reset_at=std::stoi(argv[9]);
    for (int i=10;i<argc;++i) {
        std::string option(argv[i]);auto delimiter=option.find('=');
        if (delimiter==std::string::npos) throw std::invalid_argument("native parameter syntax");
        result.parameters[option.substr(0,delimiter)]=std::stof(option.substr(delimiter+1));
    }
}
inline Request request(int argc,char** argv) {
    if (argc!=6 && argc<10) throw std::invalid_argument("VARIANT FS BLOCK INPUT_F32 PREFIX [STEP SEC NSEC RESET_AT PARAMETERS]");
    Request result{argv[1],argv[4],argv[5],std::stoi(argv[2]),std::stoul(argv[3])};extended_options(result,argc,argv);return result;
}
struct Metadata {std::vector<std::string> ids,units;std::vector<float> rates;std::vector<std::int32_t> types;};
inline Metadata metadata(const Request& r,int column_hop=62) {
    float feature_rate=float(r.rate)/(r.step>0?r.step:2048);
    if (r.variant=="tuning") return {{"tuning","localtuning"},{"Hz","Hz"},{0,feature_rate},{2,1}};
    if (r.variant=="live" || r.variant=="hq") return {
        {"notes","onsets","onoffsets","timefreq","pitchactivation","chroma","templates"},
        {"Hz","Hz","Hz","","","",""},{float(44100/column_hop),float(44100/column_hop),float(44100/column_hop),50,50,50,50},{2,2,2,1,1,1,1}};
    if (r.variant=="chordino") return {{"simplechord","chordnotes","harmonicchange","loglikelihood"},{"","MIDI units","",""},
        {feature_rate,feature_rate,feature_rate,feature_rate},{2,2,1,1}};
    return {{"logfreqspec","tunedlogfreqspec","semitonespectrum","chroma","basschroma","bothchroma"},
        {"","","","","",""},{feature_rate,feature_rate,feature_rate,feature_rate,feature_rate,feature_rate},{1,1,1,1,1,1}};
}
inline void write(const Request& r,const Metadata& m,const std::vector<mir_e_test::EventColumns>& events,int calls,int step,const CallGroups* groups=nullptr) {
    mir_observer_v2::Writer writer(r.prefix);
    writer.write("outputIdentifiers",m.ids);writer.write("outputUnits",m.units);writer.write("outputSampleRates",m.rates);
    writer.write("outputSampleTypes",m.types);writer.write("processCalls",calls);writer.write("step",std::int32_t(step));writer.write("block",std::int32_t(r.block));
    for (std::size_t i=0;i<events.size();++i) events[i].write(writer,"output"+std::to_string(i));
    if (groups) groups->write(writer);
    writer.finish();
}
template<class Function> int feed(const Request& r,std::size_t step,Function&& function) {
    auto pcm=mir_observer::read_vector<float>(r.input);
    std::vector<float> frame(r.block,0);
    int calls=0;
    for (std::size_t pos=0;pos<pcm.size();pos+=step) {
        std::fill(frame.begin(),frame.end(),0);
        std::copy(pcm.begin()+pos,pcm.begin()+std::min(pcm.size(),pos+r.block),frame.begin());
        function(frame,mir_source_time::SourceRealTime(r.start_sec,r.start_nsec)+mir_source_time::SourceRealTime::from_frames(long(pos),r.rate),calls++);
    }
    return calls;
}

}
