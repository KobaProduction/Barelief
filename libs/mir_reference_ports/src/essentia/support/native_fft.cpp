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
#include "native_fft.h"

namespace mir_essentia_native::standard {
const char* FFTK::name = "FFT";
const char* FFTKComplex::name = "FFTC";

void NativeFFTPlan::prepare(std::size_t samples) {
    if (samples == 0) throw EssentiaException("FFT: Input size cannot be 0");
    if (samples % 2 != 0) {
        throw EssentiaException("FFT: can only compute FFT of arrays which have an even size");
    }
    if (samples > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw EssentiaException("FFT: input exceeds the native integer size domain");
    }
    if (!provider_) throw EssentiaException("FFT: explicit native Fourier provider required");
    auto plan = provider_->prepare_native({samples, transform_});
    if (!plan) throw EssentiaException("FFT: native Fourier provider refused requested geometry");
    const auto count = transform_ == dsp_kernels::FourierBackendTransform::RealForward
        ? samples + 2 : samples * 2;
    output_.resize(count);
    plan_ = std::move(plan);
    samples_ = samples;
}

const std::vector<Real>& NativeFFTPlan::process(
    std::span<const Real> input, std::size_t samples) {
    if (!plan_ || samples_ != samples) prepare(samples);
    if (!plan_->process_ieee(input, output_)) {
        throw EssentiaException("FFT: native Fourier execution failed");
    }
    return output_;
}

FFTK::FFTK() {
    declareInput(signal_, "frame", "the input audio frame");
    declareOutput(fft_, "fft", "the FFT of the input frame");
}
void FFTK::declareParameters() {
    declareParameter("size", "expected input size (allocation hint)", "[1,inf)", 1024);
}
void FFTK::configure() { plan_.prepare(parameter("size").toInt()); }
void FFTK::compute() {
    const auto& signal = signal_.get();
    const auto& transformed = plan_.process(signal, signal.size());
    auto& output = fft_.get();
    output.resize(signal.size() / 2 + 1);
    static_assert(sizeof(Complex) == sizeof(Real) * 2);
    std::memcpy(output.data(), transformed.data(), output.size() * sizeof(Complex));
}

FFTKComplex::FFTKComplex() {
    declareInput(signal_, "frame", "the input audio frame");
    declareOutput(fft_, "fft", "the FFT of the input frame");
}
void FFTKComplex::declareParameters() {
    declareParameter("size", "expected input size (allocation hint)", "[1,inf)", 1024);
    declareParameter("negativeFrequencies", "full or positive-frequency spectrum", "{true,false}", false);
}
void FFTKComplex::configure() {
    negative_frequencies_ = parameter("negativeFrequencies").toBool();
    plan_.prepare(parameter("size").toInt());
}
void FFTKComplex::compute() {
    const auto& signal = signal_.get();
    const auto count = signal.size();
    const auto input = std::span<const Real>(reinterpret_cast<const Real*>(signal.data()), count * 2);
    const auto& transformed = plan_.process(input, count);
    auto& output = fft_.get();
    // Preserve source implementation; its description reverses this condition.
    output.resize(negative_frequencies_ ? count : count / 2 + 1);
    std::memcpy(output.data(), transformed.data(), output.size() * sizeof(Complex));
}
}
