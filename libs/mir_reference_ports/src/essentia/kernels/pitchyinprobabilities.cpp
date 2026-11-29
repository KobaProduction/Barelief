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

#include "pitchyinprobabilities.h"
#include "essentiamath.h"

using namespace std;
using namespace mir_essentia_native;
using namespace standard;


const char* PitchYinProbabilities::name = "PitchYinProbabilities";
const char* PitchYinProbabilities::category = "Pitch";
const char* PitchYinProbabilities::description = DOC("This algorithm estimates the fundamental frequencies, their probabilities given the frame of a monophonic music signal. It is a part of the implementation of the probabilistic Yin algorithm [1].\n"
"\n"
"An exception is thrown if an empty signal is provided.\n"
"\n"
"References:\n"
"  [1] M. Mauch and S. Dixon, \"pYIN: A Fundamental Frequency Estimator\n"
"  Using Probabilistic Threshold Distributions,\" in Proceedings of the\n"
"  IEEE International Conference on Acoustics, Speech, and Signal Processing\n"
"  (ICASSP 2014)Project Report, 2004");


namespace {
void requirePublicFrame(std::size_t size) {
  if (size < 2 || size > std::size_t(std::numeric_limits<int>::max()))
    throw EssentiaException("PitchYinProbabilities: unsupported frame size");
  if (size % 2 != 0)
    throw EssentiaException("FFT: can only compute FFT of arrays which have an even size");
}
}

void PitchYinProbabilities::configure() {
  const int size = parameter("frameSize").toInt();
  requirePublicFrame(size);
  _FFT->configure("negativeFrequencies", true, "size", size);
  _inverse.prepare(size);
  _RMSALGO->configure();
  _frameSize = size;
  _sampleRate = parameter("sampleRate").toReal();
  _lowAmp = parameter("lowAmp").toReal();
  _preciseTime = parameter("preciseTime").toBool();
  _yin.resize(size / 2 + 1);
  _peakProb.resize(_yin.size());
}

Real PitchYinProbabilities::parabolicInterpolation(const vector<Real> yin, std::size_t tau, std::size_t count) {
  if (count < 2 || count > yin.size()) throw EssentiaException("PitchYinProbabilities: incompatible interpolation geometry");
  if (tau == 0 || tau >= count - 1) return Real(tau);
  const Real s0 = yin[tau - 1], s1 = yin[tau], s2 = yin[tau + 1];
  Real adjustment = (s2 - s0) / (2 * (2 * s1 - s2 - s0));
  if (abs(adjustment) > 1) adjustment = 0;
  return tau + adjustment;
}

namespace {
void requireDifferenceGeometry(std::size_t samples, std::size_t count) {
  if (samples < 2 || count != samples / 2 + 1 || samples > std::size_t(std::numeric_limits<int>::max()))
    throw EssentiaException("PitchYinProbabilities: incompatible difference geometry");
}

vector<Real> slidingPower(const vector<Real>& signal, std::size_t window) {
  vector<Real> power(window + 1, 0.f);
  for (std::size_t j = 0; j < window; ++j) power[0] += signal[j] * signal[j];
  for (std::size_t tau = 1; tau <= window; ++tau) {
    const auto leaving = signal[tau - 1];
    const auto entering = signal[tau + window - 1];
    power[tau] = power[tau - 1] - leaving * leaving + entering * entering;
  }
  return power;
}

vector<Complex> transform(Algorithm& fft, const vector<Complex>& input) {
  vector<Complex> transformed;
  fft.input("frame").set(input);
  fft.output("fft").set(transformed);
  fft.compute();
  return transformed;
}

vector<Complex> reversedWindow(const vector<Real>& signal, std::size_t window) {
  vector<Complex> result(signal.size());
  for (std::size_t i = 0; i < window; ++i) result[i] = Complex(signal[window - i - 1], 0.f);
  return result;
}

void multiplySpectra(vector<Complex>& signal, const vector<Complex>& kernel) {
  for (std::size_t i = 0; i < signal.size(); ++i) {
    const Real real = signal[i].real() * kernel[i].real() - signal[i].imag() * kernel[i].imag();
    const Real imag = signal[i].real() * kernel[i].imag() + signal[i].imag() * kernel[i].real();
    signal[i] = Complex(real, imag);
  }
}
}

void PitchYinProbabilities::slowDifference(const vector<Real> signal, vector<Real>& yin) {
  requireDifferenceGeometry(signal.size(), yin.size());
  yin[0] = 0.f;
  for (std::size_t tau = 1; tau < yin.size(); ++tau) {
    yin[tau] = 0.f;
    const auto start = yin.size() / 2 - tau / 2;
    const auto end = std::min(start + yin.size(), signal.size() - tau);
    for (auto j = start; j < end; ++j) yin[tau] += pow(signal[j + tau] - signal[j], 2);
  }
}

void PitchYinProbabilities::fastDifference(const vector<Real> signal, vector<Real>& yin, std::size_t count) {
  requirePublicFrame(signal.size());
  requireDifferenceGeometry(signal.size(), count);
  if (yin.size() != count) throw EssentiaException("PitchYinProbabilities: incompatible difference output");
  const auto window = count - 1;
  const auto power = slidingPower(signal, window);
  const vector<Complex> pcm(signal.begin(), signal.end());
  auto spectrum = transform(*_FFT, pcm);
  multiplySpectra(spectrum, transform(*_FFT, reversedWindow(signal, window)));
  const auto interleaved = std::span<const Real>(reinterpret_cast<const Real*>(spectrum.data()), signal.size() * 2);
  const auto& convolution = _inverse.process(interleaved, signal.size());
  // The inverse already applies 1/N. These central convolution samples
  // contain every local cross product with no circular wrap.
  for (std::size_t tau = 0; tau < count; ++tau)
    yin[tau] = power[0] + power[tau] - 2 * convolution[2 * (tau + window - 1)];
}

void PitchYinProbabilities::normalizeDifferences() {
  _yin[0] = 1;
  Real sum = 0.f;
  for (std::size_t tau = 1; tau < _yin.size(); ++tau) {
    sum += _yin[tau];
    if (sum == 0) _yin[tau] = 1;
    else _yin[tau] *= tau / sum;
  }
}

namespace {
constexpr Real betaPrior[] = {0.012614,0.022715,0.030646,0.036712,0.041184,0.044301,0.046277,0.047298,0.047528,0.047110,0.046171,0.044817,0.043144,0.041231,0.039147,0.036950,0.034690,0.032406,0.030133,0.027898,0.025722,0.023624,0.021614,0.019704,0.017900,0.016205,0.014621,0.013148,0.011785,0.010530,0.009377,0.008324,0.007366,0.006497,0.005712,0.005005,0.004372,0.003806,0.003302,0.002855,0.002460,0.002112,0.001806,0.001539,0.001307,0.001105,0.000931,0.000781,0.000652,0.000542,0.000449,0.000370,0.000303,0.000247,0.000201,0.000162,0.000130,0.000104,0.000082,0.000065,0.000051,0.000039,0.000030,0.000023,0.000018,0.000013,0.000010,0.000007,0.000005,0.000004,0.000003,0.000002,0.000001,0.000001,0.000001,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000};
constexpr std::size_t firstLag = 2;

Real peakMass(Real difference) {
  Real mass = 0;
  for (int threshold = std::size(betaPrior) - 1; threshold >= 0; --threshold) {
    const Real boundary = 0.01 + threshold * 0.01;
    if (!(boundary > difference)) break;
    mass += betaPrior[threshold];
  }
  return mass;
}

struct PeakMasses {
  std::size_t bestLag = 0;
  Real bestDifference = 42.0;
  Real total = 0;

  void add(std::size_t lag, Real difference, Real mass) {
    if (lag > firstLag && difference < bestDifference) {
      bestDifference = difference;
      bestLag = lag;
    }
    total += mass;
  }
};

PeakMasses descendingPeaks(const vector<Real>& difference, vector<Real>& masses) {
  PeakMasses found;
  for (auto lag = firstLag; lag + 1 < difference.size(); ++lag) {
    if (!(difference[lag] < 1.f && difference[lag + 1] < difference[lag])) continue;
    while (lag + 1 < difference.size() && difference[lag + 1] < difference[lag]) ++lag;
    masses[lag] = peakMass(difference[lag]);
    found.add(lag, difference[lag], masses[lag]);
  }
  return found;
}

void normalizePeakMasses(vector<Real>& masses, const PeakMasses& found) {
  Real nonPeak = 1.f;
  if (found.total > 0) {
    for (auto lag = firstLag; lag < masses.size(); ++lag) {
      // Use the current best mass, including its update during this pass.
      masses[lag] = masses[lag] / found.total * masses[found.bestLag];
      nonPeak -= masses[lag];
    }
  }
  constexpr Real minWeight = .01f;
  if (found.bestLag) masses[found.bestLag] += nonPeak * minWeight;
}
}

void PitchYinProbabilities::calculatePeakProbabilities() {
  _peakProb.assign(_yin.size(), 0.f);
  const auto peaks = descendingPeaks(_yin, _peakProb);
  if (_peakProb[peaks.bestLag] > 1) {
    E_WARNING("WARNING: yin has prob > 1 ??? I'm returning all zeros instead.");
    _peakProb.assign(_yin.size(), 0.f);
  }
  normalizePeakMasses(_peakProb, peaks);
}

Real PitchYinProbabilities::measureRms(const vector<Real>& signal) {
  const vector<Real> prefix(signal.begin(), signal.begin() + _yin.size());
  Real rms = 0;
  _RMSALGO->input("array").set(prefix);
  _RMSALGO->output("rms").set(rms);
  _RMSALGO->compute();
  return rms;
}

void PitchYinProbabilities::collectCandidates(Real rms) {
  _freq.clear();
  _peakProb_freq.clear();
  for (std::size_t lag = 0; lag < _yin.size(); ++lag) {
    if (!(_peakProb[lag] > 0)) continue;
    const Real frequency = _sampleRate * (1.0 / parabolicInterpolation(_yin, lag, _yin.size()));
    // Preserve the source Float32 quotient used by hz2midi. Its positive,
    // finite exponent range keeps the rounded semitone offset inside int.
    const Real ratio = frequency / Real(440);
    if (!(ratio > 0) || !std::isfinite(ratio))
      throw EssentiaException("PitchYinProbabilities: candidate frequency outside the native MIDI domain");
    _freq.push_back(hz2midi(frequency, 440.0));
    _peakProb_freq.push_back(_peakProb[lag]);
  }
  attenuateQuietCandidates(rms);
}

void PitchYinProbabilities::attenuateQuietCandidates(Real rms) {
  if (rms < _lowAmp) {
    const Real factor = ((rms + 0.01 * _lowAmp) / (1.01 * _lowAmp));
    for (auto& probability : _peakProb_freq) probability = probability * factor;
  }
}

void PitchYinProbabilities::compute() {
  const auto& signal = _signal.get();
  if (signal.empty()) throw EssentiaException("PitchYinProbabilities: Cannot compute pitch detection on empty signal frame.");
  requirePublicFrame(signal.size());
  if (signal.size() != std::size_t(_frameSize)) Algorithm::configure("frameSize", int(signal.size()));
  if (_preciseTime) slowDifference(signal, _yin);
  else fastDifference(signal, _yin, _yin.size());
  normalizeDifferences();
  calculatePeakProbabilities();
  const Real rms = measureRms(signal);
  collectCandidates(rms);
  _pitch.get() = _freq;
  _probabilities.get() = _peakProb_freq;
  _RMS.get() = rms;
}
