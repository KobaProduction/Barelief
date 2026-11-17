#pragma once
// Test-only typed observer. Algorithms perform no filesystem or subprocess I/O.
#include "mir_reference_ports/essentia/native_processor.h"
#include "native_kiss_backend.h"
#include "typed_observer_writer.h"
#include "types.h"
#include <fstream>
#include <iostream>
#include <optional>
using namespace mir_reference_ports::essentia;
namespace {
template<class T> std::vector<T> load(const std::string& path) {
    std::ifstream input(path,std::ios::binary|std::ios::ate);
    if(!input) throw std::runtime_error("Cannot open typed input");
    const auto bytes=input.tellg();
    if(bytes<0 || std::size_t(bytes)%sizeof(T)) throw std::runtime_error("Invalid typed input length");
    std::vector<T> values(std::size_t(bytes)/sizeof(T));
    input.seekg(0);input.read(reinterpret_cast<char*>(values.data()),bytes);
    if(!input) throw std::runtime_error("Cannot read typed input");
    return values;
}
RealMatrix load_matrix(const std::string& values_path,const std::string& offsets_path) {
    const auto values=load<float>(values_path);
    const auto offsets=load<std::uint64_t>(offsets_path);
    if(offsets.empty() || offsets.front()!=0 || offsets.back()!=values.size())
        throw std::runtime_error("Invalid ragged endpoints");
    RealMatrix result;
    for(std::size_t row=1;row<offsets.size();++row) {
        if(offsets[row]<offsets[row-1] || offsets[row]>values.size())
            throw std::runtime_error("Invalid ragged row offsets");
        result.emplace_back(values.begin()+offsets[row-1],values.begin()+offsets[row]);
    }
    return result;
}
std::vector<std::string> load_strings(const std::string& bytes_path,
    const std::string& offsets_path) {
    const auto bytes=load<char>(bytes_path);
    const auto offsets=load<std::uint64_t>(offsets_path);
    if(offsets.empty() || offsets.front()!=0 || offsets.back()!=bytes.size())
        throw std::runtime_error("Invalid UTF8 string-vector endpoints");
    std::vector<std::string> result;
    for(std::size_t row=1;row<offsets.size();++row) {
        if(offsets[row]<offsets[row-1] || offsets[row]>bytes.size())
            throw std::runtime_error("Invalid string-vector row offsets");
        result.emplace_back(bytes.begin()+offsets[row-1],bytes.begin()+offsets[row]);
    }
    return result;
}
bool boolean(const std::string& text) {
    if(text=="true") return true;
    if(text=="false") return false;
    throw std::runtime_error("Boolean must be true or false");
}
std::int32_t integer(const std::string& text) {
    std::size_t consumed=0;const auto result=std::stoll(text,&consumed);
    if(consumed!=text.size() || result<std::numeric_limits<std::int32_t>::min() ||
       result>std::numeric_limits<std::int32_t>::max()) throw std::runtime_error("Invalid int32");
    return static_cast<std::int32_t>(result);
}
Parameter parameter(const std::string& type,const std::string& text) {
    if(type=="real") return static_cast<float>(std::stod(text));
    if(type=="int") return integer(text);
    if(type=="bool") return boolean(text);
    if(type=="string") return text;
    if(type=="realvector") return load<float>(text);
    if(type=="intvector") return load<std::int32_t>(text);
    throw std::runtime_error("Unsupported typed parameter");
}
struct Case {
    std::string method,prefix;
    Parameters parameters;
    std::map<std::string,Value> inputs;
};
std::optional<Value> scalar_value(const std::string& flag,const std::string& value) {
    if(flag=="--scalar")return static_cast<float>(std::stod(value));
    if(flag=="--intscalar")return integer(value);
    if(flag=="--boolscalar")return boolean(value);
    if(flag=="--string")return value;
    return std::nullopt;
}
std::optional<Value> simple_value(const std::string& flag,const std::string& value) {
    if(flag=="--vector")return load<float>(value);
    if(flag=="--complexvector")return load<std::complex<float>>(value);
    if(flag=="--intvector")return load<std::int32_t>(value);
    return scalar_value(flag,value);
}
bool simple_input(Case& result,const std::string& flag,const std::string& name,const std::string& value) {
    auto parsed=simple_value(flag,value);
    if(!parsed)return false;
    result.inputs[name]=std::move(*parsed);
    return true;
}
void paired_input(Case& result,const std::string& flag,const std::string& name,
    const std::string& value,int argc,char** argv,int& index) {
    if(index>=argc)throw std::runtime_error("Missing paired typed argument");
    const std::string extra=argv[index++];
    if(flag=="--matrix")result.inputs[name]=load_matrix(value,extra);
    else if(flag=="--stringvector")result.inputs[name]=load_strings(value,extra);
    else if(flag=="--parameter")result.parameters[name]=parameter(value,extra);
    else throw std::runtime_error("Unsupported typed argument");
}
Case parse(int argc,char** argv) {
    if(argc<3)throw std::runtime_error("Method and prefix required");
    Case result{argv[1],argv[2],{}, {}};
    for(int i=3;i<argc;) {
        if(i+2>=argc)throw std::runtime_error("Incomplete typed arguments");
        const std::string flag=argv[i++],name=argv[i++],value=argv[i++];
        if(!simple_input(result,flag,name,value))paired_input(result,flag,name,value,argc,argv,i);
    }
    return result;
}
void write_complex(mir_observer_v2::Writer& writer,const std::string& name,const ComplexVector& values) {
    RealVector real(values.size()),imag(values.size());
    for(std::size_t i=0;i<values.size();++i) {
        real[i]=values[i].real();
        imag[i]=values[i].imag();
    }
    writer.write(name+"Real",real);
    writer.write(name+"Imag",imag);
}
void write(const Case& config,const NativeProcessor& stage) {
    mir_observer_v2::Writer writer(config.prefix);
    for(const auto& name:stage.description().outputs) {
        const auto value=stage.output(name);
        std::visit([&](const auto& item) {
            using T=std::decay_t<decltype(item)>;
            if constexpr(std::is_same_v<T,ComplexVector>)write_complex(writer,name,item);
            else writer.write(name,item);
        },value);
    }
    writer.finish();
}
}
