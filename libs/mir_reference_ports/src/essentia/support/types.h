#pragma once

#include <algorithm>
#include <any>
#include <array>
#include <cassert>
#include <cstring>
#include <ctime>
#include <cmath>
#include <complex>
#include <cstdint>
#include <deque>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#ifndef M_LN2
#define M_LN2 0.69314718055994530942
#endif

namespace mir_essentia_native {
using Real = float;
using Complex = std::complex<Real>;
using uint = unsigned int;
using ParameterMap = std::map<std::string, class Parameter>;

// Source-derived essentiautil.h helpers, restricted to this selected closure.
template <typename T, typename Array>
std::vector<T> arrayToVector(const Array& array) {
    std::vector<T> result(std::size(array));
    for (std::size_t i = 0; i < result.size(); ++i) result[i] = array[i];
    return result;
}
template <typename T>
void fastcopy(T* destination, const T* source, int count) {
    for (int i = 0; i < count; ++i) destination[i] = source[i];
}
inline void fastcopy(std::vector<Real>::iterator destination,
    std::vector<Real>::const_iterator source, int count) {
    if (count > 0) std::memcpy(&*destination, &*source, count * sizeof(Real));
}

class EssentiaException : public std::runtime_error {
    template <typename... Args>
    static std::string message(const Args&... args) {
        std::ostringstream stream;
        (stream << ... << args);
        return stream.str();
    }
public:
    template <typename... Args>
    explicit EssentiaException(const Args&... args)
        : std::runtime_error(message(args...)) {}
};
} // namespace mir_essentia_native

#define DOC(...) __VA_ARGS__
#define E_WARNING(...) ((void)0)
#define E_INFO(...) ((void)0)
#define E_DEBUG(...) ((void)0)
#define E_ERROR(...) ((void)0)
#define INHERIT(name) name, parameter(name)
#define ARRAY_SIZE(array) (sizeof(array) / sizeof(*(array)))
#define CPP_11 1
