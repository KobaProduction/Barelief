#pragma once

#include <cstdint>
#include <complex>
#include <map>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace mir_fourier { class NativeFourierBackendFactory; }

namespace mir_reference_ports::essentia {

using RealVector = std::vector<float>;
using RealMatrix = std::vector<RealVector>;
using ComplexVector = std::vector<std::complex<float>>;
using Value = std::variant<float, std::int32_t, bool, std::string,
    RealVector, RealMatrix, std::vector<std::int32_t>, std::vector<std::string>, ComplexVector>;
using Parameter = std::variant<float, double, std::int32_t, bool, std::string,
    RealVector, std::vector<std::int32_t>, std::vector<std::string>>;
using Parameters = std::map<std::string, Parameter>;

struct ExecutionOptions {
    std::shared_ptr<const mir_fourier::NativeFourierBackendFactory> fourier;
};

// Enum order is the exact Value alternative order; no dtype coercion.
enum class PortType { Float32, Int32, Bool, Utf8, Float32Vector,
    Float32Matrix, Int32Vector, Utf8Vector, Complex32Vector };
struct PortDescription { std::string name; PortType type; };

struct MethodDescription {
    std::string upstream_name;
    std::vector<std::string> inputs;
    std::vector<std::string> outputs;
    std::vector<PortDescription> typed_inputs;
    std::vector<PortDescription> typed_outputs;
};

// Native reference execution is synchronous and may allocate. It is a cold/batch
// boundary, not a claim of PreparedNumericOperation hot-path compatibility.
class NativeProcessor {
public:
    virtual ~NativeProcessor() = default;
    virtual void set_input(const std::string& name, Value value) = 0;
    virtual void compute() = 0;
    virtual Value output(const std::string& name) const = 0;
    virtual void reset() = 0;
    virtual MethodDescription description() const = 0;
};

std::unique_ptr<NativeProcessor> make_processor(
    const std::string& upstream_name, const Parameters& parameters = {},
    const ExecutionOptions& options = {});

// Finished public methods and the independently reusable selected dependency
// stages are discoverable separately. Both execute through NativeProcessor.
std::vector<std::string> available_methods();
std::vector<std::string> available_stages();

} // namespace mir_reference_ports::essentia
