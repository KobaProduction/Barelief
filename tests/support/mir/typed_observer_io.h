#pragma once
// Test observer I/O only. No signal-processing or MIR formula belongs here.
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace mir_observer {
template<class T> std::vector<T> read_vector(const std::string& path) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) throw std::runtime_error("cannot open observer input");
    const auto bytes = stream.tellg();
    if (bytes < 0 || std::size_t(bytes) % sizeof(T)) throw std::runtime_error("invalid typed input size");
    std::vector<T> values(std::size_t(bytes) / sizeof(T));
    stream.seekg(0);
    stream.read(reinterpret_cast<char*>(values.data()), bytes);
    if (!stream) throw std::runtime_error("observer input read failed");
    return values;
}

inline std::map<std::string, std::string> vector_inputs(int argc, char** argv) {
    std::map<std::string, std::string> inputs;
    for (int i = 3; i < argc; i += 3) {
        if (i + 2 >= argc || std::string(argv[i]) != "--vector")
            throw std::runtime_error("expected --vector name path");
        inputs.emplace(argv[i + 1], argv[i + 2]);
    }
    return inputs;
}

template<class T> void scalar(const std::string& prefix, const std::string& name, const T& value) {
    std::ofstream output(prefix + "." + name + ".f32", std::ios::binary);
    output.write(reinterpret_cast<const char*>(&value), sizeof(T));
    if (!output) throw std::runtime_error("observer scalar write failed");
    std::ofstream manifest(prefix + ".outputs");
    manifest << name << " scalar 1\n";
    if (!manifest) throw std::runtime_error("observer output manifest write failed");
}
}
