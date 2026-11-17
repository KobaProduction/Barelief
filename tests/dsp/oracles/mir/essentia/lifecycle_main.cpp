// Test-only reset/continuation observer; all signal mathematics stays in the
// same local native stage used by ordinary execution.
#include "mir_reference_ports/essentia/native_processor.h"
#include <fstream>
#include <iostream>

namespace {
using namespace mir_reference_ports::essentia;
RealVector read_vector(const std::string& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error("Cannot read lifecycle fixture");
    const auto bytes = file.tellg();
    if (bytes < 0 || std::size_t(bytes) % sizeof(float)) throw std::runtime_error("Invalid fixture size");
    RealVector values(std::size_t(bytes) / sizeof(float));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(values.data()), bytes);
    if (!file) throw std::runtime_error("Cannot load lifecycle fixture");
    return values;
}
void save(const std::string& prefix, const std::map<std::string, RealVector>& output) {
    std::ofstream manifest(prefix + ".outputs");
    for (const auto& [name, values] : output) {
        std::ofstream file(prefix + "." + name + ".f32", std::ios::binary);
        file.write(reinterpret_cast<const char*>(values.data()), std::streamsize(values.size() * sizeof(float)));
        if (!file) throw std::runtime_error("Lifecycle capture write failed");
        manifest << name << " vector " << values.size() << '\n';
    }
    if (!manifest) throw std::runtime_error("Lifecycle metadata write failed");
}
void run(char** argv) {
    auto processor = make_processor(argv[1]);
    const auto initial = read_vector(argv[3]);
    const auto changed = read_vector(argv[4]);
    processor->set_input("magnitudes", read_vector(argv[5]));
    std::map<std::string, RealVector> output;
    for (int step = 0; step < 3; ++step) {
        if (step == 2) processor->reset();
        processor->set_input("frequencies", step == 1 ? changed : initial);
        processor->compute();
        for (const auto& name : processor->description().outputs)
            output[name].push_back(std::get<float>(processor->output(name)));
    }
    save(argv[2], output);
}
}
int main(int argc, char** argv) {
    try {
        if (argc != 6) throw std::runtime_error("METHOD PREFIX FREQ0 FREQ1 MAGNITUDES required");
        run(argv);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 20;
    }
}
