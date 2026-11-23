#pragma once
#include <graph_core/frame.h>
#include <memory>

namespace graph_core {
struct TestSignalSweep {
    unsigned tones=8;
    std::uint32_t sample_rate=48000;
    double minimum_hz=73,maximum_hz=13901,amplitude=0.4;
    double period_seconds=6,sweep_depth=0.18;
};
bool valid_test_signal_sweep(const TestSignalSweep&) noexcept;

// One generator per producer incarnation. Numerical state is reserved on
// construction. Live edits keep the sample position and matching tone phases.
class TestSignalGenerator {
public:
    TestSignalGenerator();
    ~TestSignalGenerator();
    TestSignalGenerator(const TestSignalGenerator&)=delete;
    TestSignalGenerator& operator=(const TestSignalGenerator&)=delete;
    frames::Status render(const TestSignalSweep&,std::span<float> mono) noexcept;
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
