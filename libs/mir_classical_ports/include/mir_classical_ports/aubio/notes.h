// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <mir_classical_ports/aubio/onset.h>
#include <mir_classical_ports/aubio/pitch.h>
#include <array>
namespace mir_classical_ports::aubio {
// Original notes/default: onset N, pitch 4N, median6, MIDI output, per-hop triplet.
class NotesPipeline {
public:
    NotesPipeline(std::size_t frame,std::size_t hop,unsigned sample_rate);
    bool process_hop(std::span<const float>,std::array<float,3>&);
    unsigned set_silence(float) noexcept;
    unsigned set_minimum_interval_ms(float) noexcept;
    unsigned set_release_drop(float) noexcept;
    float silence() const noexcept {return pitch_.silence();}
    float minimum_interval_ms() const noexcept {return onset_.minimum_interval_milliseconds_source();}
    float release_drop() const noexcept {return release_drop_;}
private:
    void append(float) noexcept;
    void at_onset(float,std::array<float,3>&) noexcept;
    void emit_note(float,std::array<float,3>&) noexcept;
    void after_onset(float,std::array<float,3>&) noexcept;
    float latest_note() noexcept;
    OnsetPipeline onset_;
    PitchPipeline pitch_;
    std::array<float,6> notes_{},scratch_{};
    unsigned ready_=0;
    float current_=-1,new_=0,silence_=-70,last_onset_level_=-70,release_drop_=10;
};
}
