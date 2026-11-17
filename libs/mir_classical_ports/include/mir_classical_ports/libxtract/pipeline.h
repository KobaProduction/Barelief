// SPDX-License-Identifier: Zlib
#pragma once
#include <mir_classical_ports/libxtract/features.h>
#include <mir_classical_ports/libxtract/spectrum_plan.h>
#include <mir_classical_ports/libxtract/wavelet.h>
#include <mir_classical_ports/libxtract/wavelet_workspace.h>
namespace mir_classical_ports::libxtract {
// Explicit source init/free state per logical stream. Construction preserves the
// original zero-initialized wavelet globals; initialize_wavelet() matches init API.
class PcmPipeline {
public:
    int initialize_spectrum(int n){return spectrum_.initialize(n);}
    void release_spectrum() noexcept {spectrum_.release();}
    int initialize_wavelet(){dywapitch_inittracking(&wavelet_state_);return XTRACT_SUCCESS;}
    void prepare_pcm(std::size_t n){input_.resize(n);nsdf_.resize(n);spectrum_buffer_.resize(n);peaks_buffer_.resize(n);wavelet_workspace_.prepare(n);}
    std::size_t workspace_bytes() const noexcept {return (input_.capacity()+nsdf_.capacity()+spectrum_buffer_.capacity()+peaks_buffer_.capacity())*sizeof(double)+wavelet_workspace_.bytes();}
    int f0(const double*,int,const void*,double*);
    int mcleod_f0(const double*,int,const void*,double*);
    int failsafe_f0(const double*,int,const void*,double*);
    int wavelet_f0(const double*,int,const void*,double*);
private:
    int spectral_fallback(const double*,int,double,double*);
    SpectrumPlan spectrum_;
    dywapitchtracker wavelet_state_{};
    std::vector<double> input_,nsdf_,spectrum_buffer_,peaks_buffer_;
    WaveletWorkspace wavelet_workspace_;
};
}
