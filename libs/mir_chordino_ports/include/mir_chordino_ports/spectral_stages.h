// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from Matthias Mauch / QMUL NNLS-Chroma, pin 4c5f214a.
#pragma once
#include <array>
#include <cstddef>
#include <span>
#include <string_view>
#include <vector>
namespace mir_chordino_ports {
inline constexpr int bins_per_semitone=3;
inline constexpr int log_bins=256;
inline constexpr int semitones=84;
struct ChromaSettings {
    float use_nnls=1,whitening=1,shape=0.7f,rollon=0,normalization=0,boost_no_chord=0.1f;
    bool local_tuning=false;
    float harte_syntax=0;
};
void set_parameter(ChromaSettings&,std::string_view,float);
float get_parameter(const ChromaSettings&,std::string_view);
struct SparseLogKernel {
    std::vector<float> weights;
    std::vector<int> fft_bins,note_bins;
    std::size_t block_size=0;
};
SparseLogKernel make_log_kernel(int sample_rate,int block_size);
std::vector<float> make_note_dictionary(float shape);
void add_note_dictionary(std::vector<float>& dictionary,float shape);
std::vector<float> make_whitening_window();
void append_whitening_window(std::vector<float>& window);
std::vector<float> special_convolution(std::span<const float>,std::span<const float>);
std::vector<float> log_spectrum(const SparseLogKernel&,std::span<const float> interleaved,float rollon);
struct TuningState {
    int frames=0;
    std::array<float,3> mean{},local{},sines{},cosines{};
    TuningState();
    float push(std::span<const float> log);
    float global() const;
    float global_hz() const;
    void reset();
};
std::vector<float> tune_and_whiten(std::span<const float>,float normalized_tuning,float whitening,
                                  std::span<const float> window);
struct ChromaFrame {std::vector<float> semitone,treble,bass,both;};
ChromaFrame infer_chroma(std::span<const float>,std::span<const float> dictionary,const ChromaSettings&);
}
