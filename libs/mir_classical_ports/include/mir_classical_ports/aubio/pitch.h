// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <memory>
#include <span>
#include <string_view>
#include <cstddef>
namespace mir_classical_ports::aubio {
enum class PitchMethod {Schmitt,Fcomb,Mcomb,Yin,Yinfast,Yinfft,Specacf};
bool pitch_method(std::string_view,PitchMethod&) noexcept;
enum class PitchOutputUnit { Hertz, Midi, Bin };
// The source treats "cent" as an alias of its MIDI conversion.
bool pitch_output_unit(std::string_view,PitchOutputUnit&) noexcept;
inline constexpr float pitch_min_silence=-200.f, pitch_max_silence=0.f, pitch_default_silence=-50.f;
// Exactly the defined source conversion domain after truncation of x*32768.
// No clamping, normalization or rejection of any representable source sample.
bool schmitt_input_cast_defined(std::span<const float>) noexcept;
// Complete method-specific frame kernels, independently usable before hop/unit/silence composition.
class PitchKernel {
public:
    PitchKernel(PitchMethod,std::size_t frame,std::size_t hop,unsigned sample_rate);
    ~PitchKernel();
    PitchKernel(const PitchKernel&);
    PitchKernel& operator=(const PitchKernel&);
    bool copy_state_from(const PitchKernel&) noexcept;
    std::size_t owned_bytes() const noexcept;
    static bool required_bytes(PitchMethod,std::size_t frame,std::size_t hop,unsigned sample_rate,std::size_t&) noexcept;
    PitchKernel(PitchKernel&&) noexcept;
    PitchKernel& operator=(PitchKernel&&) noexcept;
    bool process_frame(std::span<const float>,float& period_or_bin);
    bool process_spectrum(std::span<const float> magnitude,std::span<const float> phase,float& bin);
    void reconstruct() noexcept;
    float confidence() const noexcept;
    float tolerance() const noexcept;
    void set_tolerance(float) noexcept;
private:
    struct State;std::unique_ptr<State> state_;
};
class PitchPipeline {
public:
    PitchPipeline(std::string_view method,std::size_t frame,std::size_t hop,unsigned sample_rate);
    ~PitchPipeline();
    PitchPipeline(const PitchPipeline&);
    PitchPipeline& operator=(const PitchPipeline&);
    bool copy_state_from(const PitchPipeline&) noexcept;
    std::size_t owned_bytes() const noexcept;
    PitchPipeline(PitchPipeline&&) noexcept;
    PitchPipeline& operator=(PitchPipeline&&) noexcept;
    static bool required_bytes(std::string_view,std::size_t frame,std::size_t hop,unsigned sample_rate,std::size_t&) noexcept;
    bool process_hop(std::span<const float>,float&);
    unsigned set_unit(std::string_view) noexcept;
    unsigned set_silence(float) noexcept;
    void set_tolerance(float) noexcept;
    float tolerance() const noexcept;
    float confidence() const noexcept;
    float silence() const noexcept;
    // Original has no reset: explicit adapter reconstructs method+frontend state.
    void reconstruct();
private:
    struct State;std::unique_ptr<State> state_;
};
}
