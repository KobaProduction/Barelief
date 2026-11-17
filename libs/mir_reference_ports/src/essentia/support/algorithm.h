#pragma once
#include "parameter.h"
#include <typeindex>

namespace mir_essentia_native::standard {

class Port {
public:
    virtual ~Port() = default;
    virtual void bind(const std::type_info& type, const void* input, void* output) = 0;
    virtual std::any value() const = 0;
    virtual const std::type_info& value_type() const noexcept = 0;
    template <typename T> void set(T& value) { bind(typeid(T), &value, &value); }
    template <typename T> void set(const T& value) { bind(typeid(T), &value, nullptr); }
};

template <typename T> class Input final : public Port {
    const T* bound_ = nullptr;
public:
    const T& get() const {
        if (!bound_) throw EssentiaException("Unbound native input");
        return *bound_;
    }
    void bind(const std::type_info& type, const void* input, void*) override {
        if (type != typeid(T)) throw EssentiaException("Native input type mismatch");
        bound_ = static_cast<const T*>(input);
    }
    std::any value() const override { return get(); }
    const std::type_info& value_type() const noexcept override { return typeid(T); }
};

template <typename T> class Output final : public Port {
    T owned_{};
    T* bound_ = &owned_;
public:
    T& get() { return *bound_; }
    const T& get() const { return *bound_; }
    void bind(const std::type_info& type, const void*, void* output) override {
        if (type != typeid(T) || !output)
            throw EssentiaException("Native output type mismatch");
        bound_ = static_cast<T*>(output);
    }
    std::any value() const override { return get(); }
    const std::type_info& value_type() const noexcept override { return typeid(T); }
};

class Algorithm {
    std::map<std::string, Port*> inputs_;
    std::map<std::string, Port*> outputs_;
    std::map<std::string, std::string> ranges_;
    void validate(const std::string& name, const Parameter& value) const {
        const auto& range = ranges_.at(name);
        if (range.empty()) return;
        if (range.front() == '{') return validate_enum(name, range, value);
        if (range.front() == '(' || range.front() == '[')
            validate_numeric(name, range, value.toDouble());
    }
    static void validate_enum(const std::string& name, const std::string& range,
        const Parameter& value) {
        const auto token = "," + value.enum_value() + ",";
        const auto values = "," + range.substr(1, range.size() - 2) + ",";
        if (values.find(token) == std::string::npos)
            throw EssentiaException("Native parameter out of range: ", name);
    }
    static Real range_boundary(const std::string& text) {
        std::istringstream stream(text);
        stream.imbue(std::locale::classic());
        Real result=0;
        if (!(stream >> result)) throw EssentiaException("Invalid native parameter range");
        return result;
    }
    static void validate_numeric(const std::string& name, const std::string& range,
        double value) {
        const auto comma = range.find(',');
        const auto low_text = range.substr(1, comma - 1);
        const auto high_text = range.substr(comma + 1, range.size() - comma - 2);
        // Pinned Range::Interval stores Float32 bounds and omits infinite
        // bounds entirely. Its completely-unbounded range also accepts NaN.
        if (low_text != "-inf") {
            const auto low=range_boundary(low_text);
            if (!(range.front()=='[' ? value>=low : value>low))
                throw EssentiaException("Native parameter out of range: ", name);
        }
        if (high_text != "inf") {
            const auto high=range_boundary(high_text);
            if (!(range.back()==']' ? value<=high : value<high))
                throw EssentiaException("Native parameter out of range: ", name);
        }
    }
    void set_pairs() {}
    template <typename T, typename... Rest>
    void set_pairs(const std::string& name, const T& value, const Rest&... rest) {
        if (!parameters_.contains(name)) throw EssentiaException("Unknown parameter: ", name);
        set_parameter(name, Parameter(value));
        set_pairs(rest...);
    }
protected:
    ParameterMap parameters_;
    std::string _name;
public:
    virtual ~Algorithm() = default;
    virtual void declareParameters() {}
    virtual void configure() {}
    virtual void compute() = 0;
    virtual void reset() {}
    template <typename... Args> requires (sizeof...(Args) > 0)
    void configure(const Args&... arguments) {
        set_pairs(arguments...);
        configure();
    }
    template <typename T>
    void declareInput(Input<T>& port, const std::string& name, const std::string&) {
        inputs_[name] = &port;
    }
    template <typename T>
    void declareOutput(Output<T>& port, const std::string& name, const std::string&) {
        outputs_[name] = &port;
    }
    template <typename T>
    void declareParameter(const std::string& name, const std::string&,
        const std::string& range, const T& value) {
        parameters_.emplace(name, Parameter(value));
        ranges_[name] = range;
    }
    const Parameter& parameter(const std::string& name) const {
        const auto found = parameters_.find(name);
        if (found == parameters_.end()) throw EssentiaException("Unknown parameter: ", name);
        return found->second;
    }
    Port& input(const std::string& name) { return *inputs_.at(name); }
    Port& output(const std::string& name) { return *outputs_.at(name); }
    const Port& output(const std::string& name) const { return *outputs_.at(name); }
    const auto& input_ports() const { return inputs_; }
    const auto& output_ports() const { return outputs_; }
    void set_parameter(const std::string& name, Parameter value) {
        if (!parameters_.contains(name)) throw EssentiaException("Unknown parameter: ", name);
        value = value.normalized_for(parameters_.at(name));
        validate(name, value);
        parameters_[name] = std::move(value);
    }
};

} // namespace mir_essentia_native::standard
