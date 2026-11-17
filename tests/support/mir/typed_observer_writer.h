#pragma once
// Test-only raw typed observer transport. No DSP, comparison, padding or JSON.
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace mir_observer_v2 {
template<class T> struct Dtype {static_assert(!sizeof(T),"unsupported exact observer type");};
template<> struct Dtype<float> {static constexpr const char* name="float32-le";};
template<> struct Dtype<double> {static constexpr const char* name="float64-le";};
template<> struct Dtype<std::int32_t> {static constexpr const char* name="int32-le";};
template<> struct Dtype<std::int64_t> {static constexpr const char* name="int64-le";};
template<> struct Dtype<std::uint32_t> {static constexpr const char* name="uint32-le";};
template<> struct Dtype<std::uint64_t> {static constexpr const char* name="uint64-le";};
template<> struct Dtype<std::uint8_t> {static constexpr const char* name="uint8";};
class Writer {
    std::string prefix_;
    std::ofstream inventory_;
    template<class T> void bytes(const std::string& suffix,const std::vector<T>& values) {
        std::ofstream file(prefix_+"."+suffix,std::ios::binary);
        file.write(reinterpret_cast<const char*>(values.data()),static_cast<std::streamsize>(values.size()*sizeof(T)));
        if (!file) throw std::runtime_error("typed observer write failure");
    }
    template<class T> static const char* dtype() {return Dtype<T>::name;}
public:
    explicit Writer(std::string prefix):prefix_(std::move(prefix)),inventory_(prefix_+".typed_outputs") {
        const std::uint16_t endian=1;
        if (*reinterpret_cast<const std::uint8_t*>(&endian)!=1 || !inventory_) throw std::runtime_error("little-endian observer required");
    }
    template<class T> void write(const std::string& name,const T& scalar) {
        bytes(name+".bin",std::vector<T>{scalar});
        inventory_<<name<<" tensor "<<dtype<T>()<<" 0\n";
    }
    void write(const std::string& name,bool scalar) {
        bytes(name+".bin",std::vector<std::uint8_t>{static_cast<std::uint8_t>(scalar)});
        inventory_<<name<<" tensor bool 0\n";
    }
    template<class T> void write(const std::string& name,const std::vector<T>& values) {
        bytes(name+".bin",values);
        inventory_<<name<<" tensor "<<dtype<T>()<<" 1 "<<values.size()<<"\n";
    }
    template<class T> void write(const std::string& name,const std::vector<std::vector<T>>& rows) {
        std::vector<T> flat;std::vector<std::uint64_t> offsets{0};
        for(const auto& row:rows) {flat.insert(flat.end(),row.begin(),row.end());offsets.push_back(flat.size());}
        bytes(name+".values.bin",flat);bytes(name+".offsets.bin",offsets);
        inventory_<<name<<" ragged "<<dtype<T>()<<" "<<rows.size()<<" "<<flat.size()<<"\n";
    }
    void strings(const std::string& name,const std::vector<std::string>& labels,bool scalar) {
        std::vector<std::uint8_t> data;std::vector<std::uint64_t> offsets{0};
        for(const auto& label:labels) {data.insert(data.end(),label.begin(),label.end());offsets.push_back(data.size());}
        bytes(name+".values.bin",data);bytes(name+".offsets.bin",offsets);
        inventory_<<name<<" strings uint8 "<<labels.size()<<" "<<data.size()<<" "<<scalar<<"\n";
    }
    void write(const std::string& name,const std::string& label) {strings(name,{label},true);}
    void write(const std::string& name,const std::vector<std::string>& labels) {strings(name,labels,false);}
    void finish() {inventory_.flush();if (!inventory_) throw std::runtime_error("typed observer inventory write failure");}
};
}
