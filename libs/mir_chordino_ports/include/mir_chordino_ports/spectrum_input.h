// SPDX-License-Identifier: MIT
// Source-specific Vamp2.10 default frequency-domain host profile, not a Vamp dependency.
#pragma once
#include "mir_source_time/source_real_time.h"
#include <mir_reference_ports/native_fourier_service.h>
namespace mir_chordino_ports {
class SpectrumInput {
public:
    SpectrumInput(float sample_rate,std::size_t block,std::shared_ptr<const mir_fourier::NativeFourierService>);
    std::vector<float> spectrum(std::span<const float> pcm) const;
    mir_source_time::SourceRealTime timestamp(mir_source_time::SourceRealTime) const;
private:
    float sample_rate_;
    std::size_t block_;
    std::vector<double> window_;
    std::shared_ptr<const mir_fourier::NativeFourierService> fourier_;
};
}
