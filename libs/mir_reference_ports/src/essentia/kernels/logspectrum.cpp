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

#include "logspectrum.h"
#include "log_spectrum_projection.h"

using namespace std;
using namespace mir_essentia_native;
using namespace standard;

const char* LogSpectrum::name = "LogSpectrum";
const char* LogSpectrum::category = "Spectral";
const char* LogSpectrum::description = DOC("This algorithm computes spectrum with logarithmically distributed frequency bins. "
"This code is ported from NNLS Chroma [1, 2]."
"This algorithm also returns a local tuning that is retrieved for input frame and a global tuning that is updated with a moving average.\n"
"\n"
"Note: As the algorithm uses moving averages that are updated every frame it should be reset before  "
"processing a new audio file. To do this call reset() (or configure())\n"
"\n"
"References:\n"
"  [1] Mauch, M., & Dixon, S. (2010, August). Approximate Note Transcription\n"
"  for the Improved Identification of Difficult Chords. In ISMIR (pp. 135-140).\n"
"  [2] Chordino and NNLS Chroma,\n"
"  http://www.isophonics.net/nnls-chroma");

void LogSpectrum::configure() {
  // Get parameters.
  _frameSize = parameter("frameSize").toInt();
  _sampleRate = parameter("sampleRate").toFloat();
  _rollon = parameter("rollOn").toFloat();
  _nBPS = parameter("binsPerSemitone").toInt();
  _nOctave = parameter("nOctave").toInt();
  _nNote = log_spectrum::noteCount(_nBPS, _nOctave);
  initialize();
}


namespace {
Real clipSpectrumAndMeasureEnergy(vector<Real>& spectrum, Real rollon) {
  Real energy = 0.f;
  for (auto& value : spectrum) {
    if (value > spectrum.size() * 1.0) value = spectrum.size();
    if (rollon > 0) energy += pow(value, 2);
  }
  return energy;
}

void applyRollon(vector<Real>& spectrum, Real rollon) {
  const Real energy = clipSpectrumAndMeasureEnergy(spectrum, rollon);
  if (rollon <= 0) return;
  Real cumulative = 0.f;
  for (std::size_t bin = 2; bin < spectrum.size(); ++bin) {
    cumulative += pow(spectrum[bin], 2);
    if (!(cumulative < energy * rollon / 100)) break;
    spectrum[bin - 2] = 0.f;
  }
}

int tuningRegionEnd(int notes, int bins) {
  const double toneLimit = round(notes * 0.62 / bins) * bins + 1;
  const auto lastTone = checkedIntIndex(toneLimit, "LogSpectrum: tuning region exceeds source indexing") - 1;
  if (lastTone > notes - bins) throw EssentiaException("LogSpectrum: tuning region exceeds mapped bins");
  return checkedIntIndex(toneLimit, "LogSpectrum: tuning region exceeds source indexing");
}

void updateLocalTuningBins(const vector<Real>& spectrum, int tone, int bins,
                           vector<Real>& localTunings) {
  const Real previous = 0.997;
  for (int bin = 0; bin < bins; ++bin) {
    localTunings[bin] *= previous;
    localTunings[bin] += spectrum[tone + bin] * (1 - previous);
  }
}
}

void LogSpectrum::updateTuning(const vector<Real>& spectrum) {
  const Real fraction = 1.0 / _frameCount;
  for (auto& value : _meanTunings) value *= float(_frameCount - 1) * fraction;
  const int end = tuningRegionEnd(_nNote, _nBPS);
  for (int tone = 0; tone < end; tone += _nBPS) {
    for (int bin = 0; bin < _nBPS; ++bin) _meanTunings[bin] += spectrum[tone + bin] * fraction;
    updateLocalTuningBins(spectrum, tone, _nBPS, _localTunings);
  }
}

Real LogSpectrum::localTuning() const {
  Real imag = 0.f, real = 0.f;
  for (int bin = 0; bin < _nBPS; ++bin) {
    real += _localTunings[bin] * _cosvalues[bin];
    imag += _localTunings[bin] * _sinvalues[bin];
  }
  return atan2(imag, real) / (2 * M_PI);
}

void LogSpectrum::prepareInput(std::size_t size) {
  if (size <= 1) throw EssentiaException("LogSpectrum: input vector is empty");
  if (size > std::size_t(std::numeric_limits<int>::max()))
    throw EssentiaException("LogSpectrum: input spectrum exceeds the source index range");
  if (size != _frameSize) {
    log_spectrum::matrixSize(static_cast<int>(size), _nNote);
    _frameSize = size;
    initialize();
  }
  if (_frameCount == std::numeric_limits<int>::max()) throw EssentiaException("LogSpectrum: frame counter exhausted");
}

vector<Real> LogSpectrum::mapSpectrum(const vector<Real>& input) const {
  auto spectrum = input;
  applyRollon(spectrum, _rollon);
  vector<Real> mapped(_nNote, 0.f);
  for (std::size_t bin = 0; bin < _kernelValue.size(); ++bin)
    mapped[_kernelNoteIndex[bin]] += spectrum[_kernelFftIndex[bin]] * _kernelValue[bin];
  return mapped;
}

void LogSpectrum::compute() {
  const auto& input = _spectrum.get();
  prepareInput(input.size());
  auto mapped = mapSpectrum(input);
  ++_frameCount;
  updateTuning(mapped);
  _logFreqSpectrum.get() = std::move(mapped);
  _localTuning.get() = localTuning();
  _meanTuning.get() = _meanTunings;
}

bool LogSpectrum::logFreqMatrix(Real rate, int frames, int octaves, vector<Real>& out) {
  log_spectrum::projectLogFrequencies(rate, frames, _nBPS, octaves, out);
  return true;
}

Real LogSpectrum::cospuls(Real x, Real center, Real width) {
  return log_spectrum::cosinePulse(x, center, width);
}

Real LogSpectrum::pitchCospuls(Real x, Real center, int binsPerOctave) {
  return log_spectrum::pitchPulse(x, center, binsPerOctave);
}

void LogSpectrum::initializeTuning() {
  _sinvalues.resize(_nBPS);
  _cosvalues.resize(_nBPS);
  for (int bin = 0; bin < _nBPS; ++bin) {
    _sinvalues[bin] = sin(2 * M_PI * (bin * 1.0 / _nBPS));
    _cosvalues[bin] = cos(2 * M_PI * (bin * 1.0 / _nBPS));
  }
  _meanTunings.assign(_nBPS, 0.f);
  _localTunings.assign(_nBPS, 0.f);
  _frameCount = 0;
}

void LogSpectrum::initializeKernel() {
  vector<Real> matrix(log_spectrum::matrixSize(static_cast<int>(_frameSize), _nNote));
  logFreqMatrix(_sampleRate, static_cast<int>(_frameSize), _nOctave, matrix);
  _kernelValue.clear();
  _kernelFftIndex.clear();
  _kernelNoteIndex.clear();
  for (int note = 0; note < _nNote; ++note) {
    for (std::size_t bin = 0; bin < _frameSize; ++bin) {
      const Real value = matrix[bin + _frameSize * note];
      if (!(value > 0)) continue;
      _kernelValue.push_back(value);
      _kernelFftIndex.push_back(static_cast<int>(bin));
      _kernelNoteIndex.push_back(note);
    }
  }
}

void LogSpectrum::initialize() {
  tuningRegionEnd(_nNote, _nBPS);
  initializeKernel();
  initializeTuning();
}

void LogSpectrum::reset() { initialize(); }
