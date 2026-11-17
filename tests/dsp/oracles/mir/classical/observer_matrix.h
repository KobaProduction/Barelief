#pragma once
// Test-only typed rectangular transport. Dimensions come from the producer's
// explicit configured geometry, never from an expected/original output.
#include <fstream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
namespace mir_classical_observer {
inline void matrix(const std::string& prefix,const std::string& name,const std::vector<std::vector<float>>& rows,std::size_t columns) {
    std::ofstream bytes(prefix+"."+name+".bin",std::ios::binary);
    for(const auto& row:rows){
        if(row.size()!=columns)throw std::runtime_error("native rectangular extent mismatch");
        bytes.write(reinterpret_cast<const char*>(row.data()),std::streamsize(columns*sizeof(float)));
    }
    std::ofstream inventory(prefix+".typed_outputs",std::ios::app);
    inventory<<name<<" tensor float32-le 2 "<<rows.size()<<' '<<columns<<'\n';
    if(!bytes || !inventory)throw std::runtime_error("native matrix transport failure");
}
}
