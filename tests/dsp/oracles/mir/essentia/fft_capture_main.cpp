// Test-only same-input original observer. Complex storage is split at capture.
#include "mir_reference_ports/essentia/native_processor.h"
#include "native_kiss_backend.h"
#include "types.h"
#include <fstream>
#include <iostream>
using namespace mir_reference_ports::essentia;
namespace {
RealVector load(const std::string& path) {
 std::ifstream file(path, std::ios::binary | std::ios::ate);
 if (!file) throw std::runtime_error("Cannot open input");
 const auto bytes=file.tellg();
 if (bytes<0 || std::size_t(bytes)%sizeof(float)) throw std::runtime_error("Invalid input bytes");
 RealVector result(std::size_t(bytes)/sizeof(float));
 file.seekg(0); file.read(reinterpret_cast<char*>(result.data()),bytes);
 if(!file) throw std::runtime_error("Cannot read input");
 return result;
}
void save(const std::string& prefix,const std::string& name,const RealVector& value,std::ofstream& meta) {
 std::ofstream file(prefix+"."+name+".f32",std::ios::binary);
 file.write(reinterpret_cast<const char*>(value.data()),value.size()*sizeof(float));
 if(!file) throw std::runtime_error("Cannot write output");
 meta<<name<<" vector "<<value.size()<<'\n';
}
}
int main(int argc,char** argv) {
 try {
  if(argc<3) throw std::runtime_error("Method and prefix required");
  const std::string method=argv[1],prefix=argv[2];
  RealVector real,imag; Parameters parameters;
  for(int i=3;i<argc;) {
   if(std::string(argv[i])=="--full") { parameters["negativeFrequencies"]=true; ++i; continue; }
   if(i+2>=argc) throw std::runtime_error("Incomplete arguments");
   const std::string flag=argv[i++],name=argv[i++],value=argv[i++];
   if(flag=="--vector") {
    if(name=="frame" || name=="frameReal") real=load(value);
    else if(name=="frameImag") imag=load(value);
    else throw std::runtime_error("Unknown vector port");
   } else if(flag=="--parameter" && i<argc) {
    const std::string text=argv[i++];
    if(value=="bool") parameters[name]=(text=="true");
    else if(value=="int") parameters[name]=std::int32_t(std::stoi(text));
    else throw std::runtime_error("Unknown parameter type");
   } else throw std::runtime_error("Unknown argument");
  }
  auto stage=make_processor(method,parameters,{mir_fourier::make_native_kiss_backend(1048576)});
  if(method=="FFT") stage->set_input("frame",real);
  else {
   if(real.size()!=imag.size()) throw std::runtime_error("Complex component shape mismatch");
   ComplexVector frame(real.size());
   for(std::size_t i=0;i<frame.size();++i) frame[i]={real[i],imag[i]};
   stage->set_input("frame",std::move(frame));
  }
  stage->compute();
  const auto output=std::get<ComplexVector>(stage->output("fft"));
  RealVector outreal(output.size()),outimag(output.size());
  for(std::size_t i=0;i<output.size();++i) {outreal[i]=output[i].real();outimag[i]=output[i].imag();}
  std::ofstream meta(prefix+".outputs");
  save(prefix,"fftReal",outreal,meta);save(prefix,"fftImag",outimag,meta);
  return 0;
 } catch(const mir_essentia_native::EssentiaException& error) {
  std::cerr<<"EssentiaException: "<<error.what()<<'\n';return 20;
 } catch(const std::exception& error) {
  std::cerr<<"ObserverFailure: "<<error.what()<<'\n';return 21;
 }
}
