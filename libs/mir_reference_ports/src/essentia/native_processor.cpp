#include "mir_reference_ports/essentia/native_processor.h"
#include "algorithmfactory.h"
#include "execution_context.h"
#include <any>

namespace mir_reference_ports::essentia {
namespace {
using Algorithm = mir_essentia_native::standard::Algorithm;
using Factory = mir_essentia_native::standard::AlgorithmFactory;

template <std::size_t Index = 0>
Value capture(const std::any& value) {
    if constexpr (Index == std::variant_size_v<Value>) {
        throw std::invalid_argument("Unsupported native stage output type");
    } else {
        using T = std::variant_alternative_t<Index, Value>;
        if (value.type() == typeid(T)) return std::any_cast<const T&>(value);
        return capture<Index + 1>(value);
    }
}

template <std::size_t Index = 0>
PortType port_type(const std::type_info& type) {
    if constexpr (Index == std::variant_size_v<Value>) {
        throw std::invalid_argument("Unsupported native port type");
    } else {
        if (type == typeid(std::variant_alternative_t<Index, Value>))
            return static_cast<PortType>(Index);
        return port_type<Index + 1>(type);
    }
}

std::unique_ptr<Algorithm> create_algorithm(const std::string& name,
    const Parameters& parameters, const ExecutionOptions& options) {
    mir_essentia_native::standard::NativeProviderScope provider(options.fourier);
    auto algorithm = std::unique_ptr<Algorithm>(Factory::create_unconfigured(name));
    algorithm->declareParameters();
    for (const auto& [key, value] : parameters) {
        std::visit([&](const auto& item) {
            algorithm->set_parameter(key, mir_essentia_native::Parameter(item));
        }, value);
    }
    algorithm->configure();
    return algorithm;
}

class Processor final : public NativeProcessor {
    std::string name_;
    ExecutionOptions options_;
    std::unique_ptr<Algorithm> algorithm_;
    // Heap ownership keeps bound alternatives stable across map operations.
    std::map<std::string, std::unique_ptr<Value>> inputs_;
    bool computed_ = false;
public:
    Processor(std::string name, const Parameters& parameters, ExecutionOptions options)
        : name_(std::move(name)), options_(std::move(options)),
          algorithm_(create_algorithm(name_, parameters, options_)) {}
    void set_input(const std::string& name, Value value) override {
        computed_ = false;
        auto& port = algorithm_->input(name);
        auto candidate = std::make_unique<Value>(std::move(value));
        auto& stored = inputs_[name];  // Allocate map storage before changing a binding.
        std::visit([&](const auto& item) { port.set(item); }, *candidate);
        // No throwing operations follow a successful bind. On type rejection,
        // stored still owns the previous value and the previous binding is valid.
        stored.swap(candidate);
    }
    void compute() override {
        mir_essentia_native::standard::NativeProviderScope provider(options_.fourier);
        computed_ = false;
        algorithm_->compute();
        computed_ = true;
    }
    Value output(const std::string& name) const override {
        if (!computed_) throw std::logic_error("Native output unavailable before successful compute");
        return capture(algorithm_->output(name).value());
    }
    void reset() override {
        mir_essentia_native::standard::NativeProviderScope provider(options_.fourier);
        computed_ = false;
        algorithm_->reset();
    }
    MethodDescription description() const override {
        MethodDescription result{name_, {}, {}, {}, {}};
        for (const auto& [name, port] : algorithm_->input_ports()) {
            result.inputs.push_back(name);
            result.typed_inputs.push_back({name, port_type(port->value_type())});
        }
        for (const auto& [name, port] : algorithm_->output_ports()) {
            result.outputs.push_back(name);
            result.typed_outputs.push_back({name, port_type(port->value_type())});
        }
        return result;
    }
};
} // namespace

std::unique_ptr<NativeProcessor> make_processor(
    const std::string& name, const Parameters& parameters, const ExecutionOptions& options) {
    return std::make_unique<Processor>(name, parameters, options);
}

} // namespace mir_reference_ports::essentia
