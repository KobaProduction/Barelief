#pragma once
#include <cstddef>

namespace desktop {
struct NumericGraphBudget {
    static constexpr std::size_t nodes=512;
    static constexpr std::size_t edges=2048;
    static constexpr std::size_t ports_per_node=20;
};
}
