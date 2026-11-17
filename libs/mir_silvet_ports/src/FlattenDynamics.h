// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstddef>
#include <span>
#include <vector>

namespace mir_silvet_ports {
class FlattenDynamics {
public:
    explicit FlattenDynamics(int sample_rate);
    static bool required_bytes(int sample_rate,std::size_t&) noexcept;
    std::size_t owned_bytes() const noexcept;

    bool process(std::span<const float> input,std::span<float> output,float& gain) noexcept;
    void reset() noexcept;
    bool copy_state_from(const FlattenDynamics&) noexcept;

private:
    float processSingle(float sample) noexcept;
    void updateRMS(float sample) noexcept;

    int m_sampleRate;
    std::vector<float> m_history;
    std::size_t m_histwrite=0,m_histread=0;
    double m_sumOfSquares=0.;
    float m_rms=0.,m_maxRms=0.,m_gain=1.;
};
}
