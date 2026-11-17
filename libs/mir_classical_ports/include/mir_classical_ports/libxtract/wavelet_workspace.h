// SPDX-License-Identifier: MIT
// Instance-owned scratch for the pinned Antoine Schmitt dynamic wavelet stages.
#pragma once
#include <vector>
#include <cstddef>
namespace mir_classical_ports::libxtract {
struct WaveletWorkspace {
    std::vector<double> samples;
    std::vector<int> distances,minima,maxima;
    void prepare(std::size_t n){samples.resize(n);distances.resize(n);minima.resize(n);maxima.resize(n);}
    std::size_t bytes() const noexcept {return samples.capacity()*sizeof(double)+(distances.capacity()+minima.capacity()+maxima.capacity())*sizeof(int);}
};
}
