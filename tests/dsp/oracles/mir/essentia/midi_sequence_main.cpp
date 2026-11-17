// Test-only replay of unchanged native per-frame MIDI methods. No note tracker,
// timestamp synthesis, EOF flushing, resampling or production I/O is added.
#include "mir_reference_ports/essentia/native_processor.h"
#include "native_kiss_backend.h"
#include "typed_observer_writer.h"
#include "types.h"
#include <fstream>
#include <iostream>
using namespace mir_reference_ports::essentia;
namespace {
template<class T> std::vector<T> load(const char* path) {
    std::ifstream file(path,std::ios::binary|std::ios::ate);
    if(!file) throw std::runtime_error("Cannot open sequence input");
    const auto bytes=file.tellg();
    if(bytes<0 || std::size_t(bytes)%sizeof(T)) throw std::runtime_error("Invalid sequence byte length");
    std::vector<T> values(std::size_t(bytes)/sizeof(T));
    file.seekg(0);file.read(reinterpret_cast<char*>(values.data()),bytes);
    if(!file) throw std::runtime_error("Cannot read sequence input");
    return values;
}
struct Observations {
    RealMatrix notes,compensation;
    RealVector pitches,loudness;
    std::vector<std::string> messages;
    std::vector<std::uint64_t> message_offsets{0};
    void append(NativeProcessor& source,bool audio) {
        const auto row=std::get<std::vector<std::string>>(source.output("messageType"));
        messages.insert(messages.end(),row.begin(),row.end());
        message_offsets.push_back(messages.size());
        notes.push_back(std::get<RealVector>(source.output("midiNoteNumber")));
        compensation.push_back(std::get<RealVector>(source.output("timeCompensation")));
        if(audio) {
            pitches.push_back(std::get<float>(source.output("pitch")));
            loudness.push_back(std::get<float>(source.output("loudness")));
        }
    }
    void write(const std::string& prefix,bool audio) const {
        mir_observer_v2::Writer writer(prefix);
        writer.write("messageType",messages);
        writer.write("messageRowOffsets",message_offsets);
        writer.write("midiNoteNumber",notes);
        writer.write("timeCompensation",compensation);
        if(audio){writer.write("pitch",pitches);writer.write("loudness",loudness);}
        writer.finish();
    }
};
}
int main(int argc,char** argv) {
    try {
        if(argc<5 || argc>6) throw std::runtime_error("METHOD PREFIX FLOATFILE VOICEDFILE_OR_HOP [RESET_BEFORE_STEP]");
        const std::string method=argv[1],prefix=argv[2];
        if(method!="Pitch2Midi" && method!="Audio2Midi") throw std::runtime_error("Unsupported sequence method");
        const bool audio=method=="Audio2Midi";
        const auto values=load<float>(argv[3]);
        const auto voiced=audio ? std::vector<std::int32_t>{} : load<std::int32_t>(argv[4]);
        const auto hop=audio ? std::stoull(argv[4]) : 1ULL;
        if(hop==0 || hop>std::numeric_limits<std::int32_t>::max() || values.size()%hop ||
           (!audio && values.size()!=voiced.size())) throw std::runtime_error("Invalid sequence geometry");
        Parameters parameters;
        if(audio) parameters["hopSize"]=static_cast<std::int32_t>(hop);
        auto source=make_processor(method,parameters,{mir_fourier::make_native_kiss_backend(1048576)});
        const auto reset_before=argc==6 ? std::stoull(argv[5]) : std::numeric_limits<unsigned long long>::max();
        Observations observed;
        for(std::size_t step=0;step<values.size()/hop;++step) {
            if(step==reset_before) source->reset();
            if(audio) source->set_input("frame",RealVector(values.begin()+step*hop,values.begin()+(step+1)*hop));
            else {source->set_input("pitch",values[step]);source->set_input("voiced",voiced[step]);}
            source->compute();observed.append(*source,audio);
        }
        observed.write(prefix,audio);return 0;
    } catch(const mir_essentia_native::EssentiaException& error) {
        std::cerr<<"EssentiaException: "<<error.what()<<'\n';return 20;
    } catch(const std::exception& error) {
        std::cerr<<"ObserverFailure: "<<error.what()<<'\n';return 21;
    }
}
