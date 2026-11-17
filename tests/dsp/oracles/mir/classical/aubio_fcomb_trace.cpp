// Test-only source/native unwrap observability; production has no DLL dependency.
#include "pitchfcomb.cpp"
#include "typed_observer_io.h"
#include "typed_observer_writer.h"
#include "observer_matrix.h"
#include <windows.h>
#include <iostream>
using namespace mir_classical_ports::aubio::detail;
namespace {
struct Row {std::vector<float> bins,source_bins,magnitudes,wrapped,source_wrapped;};
struct Trace {
    HMODULE module;float(*source_unwrap)(float);aubio_pitchfcomb_t* stage;fvec_t history;
    float difference=TWO_PI*float(256)/float(1024);std::vector<Row> rows;
    explicit Trace(const char* path):module(LoadLibraryA(path)),source_unwrap(nullptr),stage(nullptr),history(1024){
        if(!module)throw std::runtime_error("oracle DLL unavailable");source_unwrap=reinterpret_cast<float(*)(float)>(GetProcAddress(module,"aubio_unwrap2pi"));
        if(!source_unwrap)throw std::runtime_error("oracle unwrap missing");stage=new_aubio_pitchfcomb(1024,256);
    }
    ~Trace(){del_aubio_pitchfcomb(stage);FreeLibrary(module);}
    void bin(Row& row,unsigned k){
        float phase=stage->fftOut->phas[k],tmp=phase-stage->fftLastPhase->data[k];stage->fftLastPhase->data[k]=phase;tmp-=float(k)*difference;
        float native=aubio_unwrap2pi(tmp),original=source_unwrap(tmp);row.wrapped.push_back(native);row.source_wrapped.push_back(original);
        row.bins.push_back(float(k)+float(1024/float(256)*native/TWO_PI));row.source_bins.push_back(float(k)+float(1024/float(256)*original/TWO_PI));row.magnitudes.push_back(20.*LOG10(2.*stage->fftOut->norm[k]/float(1024)));
    }
    void step(const float* input){
        std::move(history.data+256,history.data+1024,history.data);std::copy_n(input,256,history.data+768);fcomb_window(stage,&history);Row row;
        for(unsigned k=0;k<=512;++k)bin(row,k);rows.push_back(std::move(row));
    }
    std::vector<std::vector<float>> column(std::vector<float> Row::* member){std::vector<std::vector<float>> out;for(const auto& row:rows)out.push_back(row.*member);return out;}
    void write(const char* prefix){
        {mir_observer_v2::Writer writer(prefix);writer.finish();}
        mir_classical_observer::matrix(prefix,"bins",column(&Row::bins),513);mir_classical_observer::matrix(prefix,"source_bins",column(&Row::source_bins),513);
        mir_classical_observer::matrix(prefix,"magnitude",column(&Row::magnitudes),513);mir_classical_observer::matrix(prefix,"wrapped",column(&Row::wrapped),513);mir_classical_observer::matrix(prefix,"source_wrapped",column(&Row::source_wrapped),513);
    }
};
}
int main(int argc,char** argv){
    try{
        if(argc!=4)throw std::runtime_error("INPUT_F32 ORIGINAL_DLL PREFIX");auto samples=mir_observer::read_vector<float>(argv[1]);Trace trace(argv[2]);
        for(unsigned frame=0;frame<6;++frame)trace.step(samples.data()+frame*256);trace.write(argv[3]);return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 21;}
}
