// Test-only producer through Barelief's local native stage interface. File I/O
// belongs to this observer and is not part of any algorithm's execution path.
#include "mir_reference_ports/essentia/native_processor.h"
#include "types.h"
#include <fstream>
#include <iostream>

namespace {
using namespace mir_reference_ports::essentia;
struct Case {
    std::string method;
    std::string prefix;
    Parameters parameters;
    std::map<std::string, Value> inputs;
};

RealVector read_vector(const std::string& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error("Cannot open native capture input");
    const auto bytes = file.tellg();
    if (bytes < 0 || std::size_t(bytes) % sizeof(float))
        throw std::runtime_error("Invalid float32 input length");
    RealVector values(std::size_t(bytes) / sizeof(float));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(values.data()), bytes);
    if (!file) throw std::runtime_error("Native capture read failed");
    return values;
}

Parameter parameter(const std::string& type, const std::string& text) {
    if (type == "real") return float(std::stod(text));
    if (type == "int") return std::int32_t(std::stoi(text));
    if (type == "bool") return text == "true";
    if (type == "string") return text;
    throw std::runtime_error("Unsupported capture parameter type");
}

Case parse(int argc, char** argv) {
    if (argc < 3) throw std::runtime_error("Method and output prefix required");
    Case result{argv[1], argv[2], {}, {}};
    for (int i = 3; i < argc;) {
        if (i + 2 >= argc) throw std::runtime_error("Incomplete capture argument");
        const std::string flag = argv[i++], name = argv[i++], value = argv[i++];
        if (flag == "--vector") result.inputs[name] = read_vector(value);
        else if (flag == "--scalar") result.inputs[name] = float(std::stod(value));
        else if (flag == "--parameter" && i < argc)
            result.parameters[name] = parameter(value, argv[i++]);
        else throw std::runtime_error("Unsupported capture argument");
    }
    return result;
}

void save(const Case& config, NativeProcessor& processor) {
    std::ofstream description(config.prefix + ".outputs");
    for (const auto& name : processor.description().outputs) {
        const auto value = processor.output(name);
        std::ofstream file(config.prefix + "." + name + ".f32", std::ios::binary);
        if (const auto* scalar = std::get_if<float>(&value)) {
            file.write(reinterpret_cast<const char*>(scalar), sizeof(float));
            description << name << " scalar 1\n";
        } else if (const auto* vector = std::get_if<RealVector>(&value)) {
            file.write(reinterpret_cast<const char*>(vector->data()),
                std::streamsize(vector->size() * sizeof(float)));
            description << name << " vector " << vector->size() << '\n';
        } else throw std::runtime_error("C1 capture supports float32 outputs only");
        if (!file) throw std::runtime_error("Native capture write failed");
    }
    if (!description) throw std::runtime_error("Native capture metadata write failed");
}
} // namespace

int main(int argc, char** argv) {
    try {
        const auto config = parse(argc, argv);
        auto processor = make_processor(config.method, config.parameters);
        for (const auto& [name, value] : config.inputs) processor->set_input(name, value);
        processor->compute();
        save(config, *processor);
        return 0;
    } catch (const mir_essentia_native::EssentiaException& error) {
        std::cerr << "EssentiaException: " << error.what() << '\n';
        return 20;
    } catch (const std::exception& error) {
        std::cerr << "ObserverFailure: " << error.what() << '\n';
        return 21;
    }
}
