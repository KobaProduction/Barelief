// Test-only MinGW linker seam for NoiseAdder's time(NULL) ^ clock() seed.
#include <cstdlib>
#include <ctime>
#include <limits>

namespace {
__time64_t read_entropy_word() {
    const auto* text = std::getenv("MIR_TEST_ESSENTIA_ENTROPY");
    if (!text || *text < '0' || *text > '9') std::abort();

    char* end = nullptr;
    const auto value = std::strtoull(text, &end, 10);
    if (*end != '\0' || value > std::numeric_limits<unsigned int>::max()) std::abort();
    return static_cast<__time64_t>(value);
}

__time64_t __cdecl frozen_time(__time64_t* destination) {
    static const auto word = read_entropy_word();
    if (destination) *destination = word;
    return word;
}
}

extern "C" {
decltype(&_time64) __wrap___imp__time64 = &frozen_time;

std::clock_t __cdecl __wrap_clock() {
    return 0;
}
}
