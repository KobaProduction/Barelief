#pragma once
#include "algorithm.h"
#include "stringutil.h"

namespace mir_essentia_native::standard {

class AlgorithmFactory {
public:
    static Algorithm* create_unconfigured(const std::string& name);
    static std::vector<std::string> names();
    template <typename... Args>
    static Algorithm* create(const std::string& name, const Args&... arguments) {
        auto algorithm = std::unique_ptr<Algorithm>(create_unconfigured(name));
        algorithm->declareParameters();
        if constexpr (sizeof...(Args) == 0) algorithm->configure();
        else algorithm->configure(arguments...);
        return algorithm.release();
    }
};

} // namespace mir_essentia_native::standard
