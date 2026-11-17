// Test-only additive hooks for the existing F whole-source host, no DSP.
#pragma once
#include <string>
namespace mir_original_extension {
inline void configure(Vamp::Plugin* plugin,int argc,char** argv) {
    for (int i=10;i<argc;++i) {
        std::string option(argv[i]);auto delimiter=option.find('=');
        if (delimiter==std::string::npos) throw std::invalid_argument("source parameter syntax");
        plugin->setParameter(option.substr(0,delimiter),std::stof(option.substr(delimiter+1)));
    }
}
inline std::size_t step(int argc,char** argv,std::size_t fallback) {
    return argc>=10 && std::stoul(argv[6])>0?std::stoul(argv[6]):fallback;
}
inline Vamp::RealTime timestamp(int argc,char** argv,std::size_t position,int sampleRate) {
    Vamp::RealTime start=argc>=10?Vamp::RealTime(std::stoi(argv[7]),std::stoi(argv[8])):Vamp::RealTime{};
    return start+Vamp::RealTime::frame2RealTime(long(position),sampleRate);
}
inline void reset(Vamp::Plugin& plugin,int call,int argc,char** argv) {
    if (argc>=10 && call==std::stoi(argv[9])) plugin.reset();
}
}
