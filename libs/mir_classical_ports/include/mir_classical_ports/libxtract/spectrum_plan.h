// SPDX-License-Identifier: Zlib
// Spectrum dependency from LibXtract init.c/vector.c @92721a48, Jamie Bullock 2006.
#pragma once
#include <span>
#include <dsp_kernels/fourier_backend.h>
#include <vector>
namespace mir_classical_ports::libxtract {
class SpectrumPlan {
public:
    int initialize(int samples);
    void release() noexcept;
    // Failsafe dependency: magnitude divided by N, DC omitted, native frequencies.
    int magnitude(const double*,int,double bin_hz,double*);
private:
    int size_=0;
    dsp_kernels::PreparedFourierBackend fft_;
    std::vector<double> ordered_;
};
}
