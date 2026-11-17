/*
 * Copyright (C) 2006-2021  Music Technology Group - Universitat Pompeu Fabra
 *
 * This file is part of Essentia
 *
 * Essentia is free software: you can redistribute it and/or modify it under
 * the terms of the GNU Affero General Public License as published by the Free
 * Software Foundation (FSF), either version 3 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE.  See the GNU General Public License for more
 * details.
 *
 * You should have received a copy of the Affero GNU General Public License
 * version 3 along with this program.  If not, see http://www.gnu.org/licenses/
 */
// Source-derived FFT/FFTC lifecycle and output shape. FFT arithmetic uses the
// explicitly supplied existing local native Fourier provider, not an MIR runtime.
#pragma once
#include "algorithm.h"
#include "execution_context.h"
#include <span>

namespace mir_essentia_native::standard {
class NativeFFTPlan {
    NativeProvider provider_ = construction_provider;
    std::unique_ptr<mir_fourier::NativeFourierBackend> plan_;
    std::size_t samples_ = 0;
    dsp_kernels::FourierBackendTransform transform_;
    std::vector<Real> output_;
public:
    explicit NativeFFTPlan(dsp_kernels::FourierBackendTransform transform)
        : transform_(transform) {}
    void prepare(std::size_t samples);
    const std::vector<Real>& process(std::span<const Real> input, std::size_t samples);
};

class FFTK final : public Algorithm {
    Input<std::vector<Real>> signal_;
    Output<std::vector<Complex>> fft_;
    NativeFFTPlan plan_{dsp_kernels::FourierBackendTransform::RealForward};
public:
    FFTK();
    void declareParameters() override;
    void configure() override;
    void compute() override;
    static const char* name;
};

class FFTKComplex final : public Algorithm {
    Input<std::vector<Complex>> signal_;
    Output<std::vector<Complex>> fft_;
    NativeFFTPlan plan_{dsp_kernels::FourierBackendTransform::ComplexForward};
    bool negative_frequencies_ = false;
public:
    FFTKComplex();
    void declareParameters() override;
    void configure() override;
    void compute() override;
    static const char* name;
};
}
