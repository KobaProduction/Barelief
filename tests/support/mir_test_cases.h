#pragma once
#include <cstdio>
#include <exception>
#include <initializer_list>
#include <string_view>

namespace mir_test_cases {
struct Case { std::string_view name; void (*check)(); };

inline int run_case(const Case& entry) {
    std::fprintf(stderr, "MIR scenario: %.*s\n", int(entry.name.size()), entry.name.data());
    try {
        entry.check();
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}

inline int run(int argc, char** argv, std::initializer_list<Case> cases) {
    if (argc == 2)
        for (const auto& entry : cases)
            if (entry.name == argv[1]) return run_case(entry);
    std::fputs("Expected one registered MIR scenario argument\n", stderr);
    return 2;
}
}
