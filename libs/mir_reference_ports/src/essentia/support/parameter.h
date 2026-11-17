#pragma once
#include "types.h"
#include <cctype>
#include <type_traits>
#include <variant>

namespace mir_essentia_native {

class Parameter {
    using Storage = std::variant<Real, double, int, bool, std::string,
        std::vector<Real>, std::vector<int>, std::vector<std::string>>;
    Storage value_{Real(0)};
    template <typename T> T numeric() const {
        return std::visit([](const auto& value) -> T {
            using U = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<U,Real> || std::is_same_v<U,double> || std::is_same_v<U,int>)
                return static_cast<T>(static_cast<Real>(value));
            throw EssentiaException("Numeric parameter required");
        }, value_);
    }
    static std::string integer_enum(int value) {
        std::ostringstream stream;
        stream << value;
        return stream.str();
    }
    std::string real_enum() const {
        std::ostringstream stream;
        stream.precision(12);
        stream << toReal();
        return stream.str();
    }
public:
    Parameter() = default;
    Parameter(const char* value) : value_(std::string(value)) {}
    template <typename T> Parameter(T value) : value_(std::move(value)) {}
    Real toReal() const { return numeric<Real>(); }
    float toFloat() const { return numeric<float>(); }
    double toDouble() const { return numeric<double>(); }
    int toInt() const {
        const auto value=numeric<double>();
        if (!std::isfinite(value) || value<std::numeric_limits<int>::min() ||
            value>std::numeric_limits<int>::max())
            throw EssentiaException("Unsupported non-representable native integer parameter");
        return static_cast<int>(value);
    }
    bool toBool() const {
        if (const auto* value=std::get_if<bool>(&value_)) return *value;
        throw EssentiaException("Boolean parameter required");
    }
    Parameter normalized_for(const Parameter& declared) const {
        const auto type=[](std::size_t index) { return index<=1 ? 0 : index-1; };
        const auto supplied=type(value_.index()), expected=type(declared.value_.index());
        if (expected==0 && (supplied==0 || supplied==1)) return Parameter(toReal());
        if (expected==1 && (supplied==0 || supplied==1)) return Parameter(toInt());
        if (supplied!=expected) throw EssentiaException("Native parameter type mismatch");
        return *this;
    }
    std::string toString() const { return std::get<std::string>(value_); }
    std::string toLower() const {
        auto value = toString();
        std::transform(value.begin(), value.end(), value.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return value;
    }
    std::vector<Real> toVectorReal() const { return std::get<std::vector<Real>>(value_); }
    std::vector<int> toVectorInt() const { return std::get<std::vector<int>>(value_); }
    std::vector<std::string> toVectorString() const {
        return std::get<std::vector<std::string>>(value_);
    }
    std::string enum_value() const {
        if (const auto* text = std::get_if<std::string>(&value_)) return *text;
        if (const auto* flag = std::get_if<bool>(&value_)) return *flag ? "true" : "false";
        // Source Parameter::toString(precision=12) also serializes numeric
        // enum values. In particular Pitch2Midi accepts tuningFrequency432/440.
        if (const auto* integer = std::get_if<int>(&value_)) return integer_enum(*integer);
        if (std::holds_alternative<Real>(value_) || std::holds_alternative<double>(value_))
            return real_enum();
        throw EssentiaException("Categorical parameter required");
    }
};

} // namespace mir_essentia_native
