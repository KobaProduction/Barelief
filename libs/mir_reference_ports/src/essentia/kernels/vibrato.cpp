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

#include "vibrato.h"
#include "essentiamath.h"

using namespace std;
using namespace mir_essentia_native;
using namespace standard;

const char* Vibrato::name = "Vibrato";
const char* Vibrato::category = "Pitch";
const char* Vibrato::description = DOC("This algorithm detects the presence of vibrato and estimates its parameters given a pitch contour [Hz]. The result is the vibrato frequency in Hz and the extent (peak to peak) in cents. If no vibrato is detected in a frame, the output of both values is zero.\n"
"\n"
"This algorithm should be given the outputs of a pitch estimator, i.e. PredominantMelody, PitchYinFFT or PitchMelodia and the corresponding sample rate with which it was computed.\n"
"\n"
"The algorithm is an extended version of the vocal vibrato detection in PerdominantMelody."
"\n"
"References:\n"
"  [1] J. Salamon and E. Gómez, \"Melody extraction from polyphonic music\n"
"  signals using pitch contour characteristics,\" IEEE Transactions on Audio,\n"
"  Speech, and Language Processing, vol. 20, no. 6, pp. 1759–1770, 2012.\n\n");


void Vibrato::configure() {
    
  _minFrequency = parameter("minFrequency").toReal();
  _maxFrequency = parameter("maxFrequency").toReal();
  _minExtend = parameter("minExtend").toReal();
  _maxExtend = parameter("maxExtend").toReal();
  _sampleRate = parameter("sampleRate").toReal();
    
  const double frames = 0.350 * _sampleRate;
  if (!std::isfinite(frames) || frames < 1 || frames > std::numeric_limits<int>::max() / 4)
    throw EssentiaException("Vibrato: frame is outside the supported spectrum geometry");
  const auto frameSize = static_cast<int>(frames);
  _frontend.configureVibrato(_sampleRate, frameSize, 4 * frameSize);
}

namespace {
struct ContourBoundaries { vector<Real> starts, ends; };

void closeVibratoBoundaries(ContourBoundaries& boundaries, size_t last) {
  if (boundaries.ends.size() < boundaries.starts.size()) boundaries.ends.push_back(last);
  if (boundaries.ends.size() < boundaries.starts.size())
    throw EssentiaException("Vibrato: insufficient contour ends");
}

ContourBoundaries vibratoBoundaries(const vector<Real>& pitch) {
  ContourBoundaries result;
  const auto unvoiced = [](Real frequency) { return frequency <= 0; };
  if (pitch.front() > 0) result.starts.push_back(0);
  for (size_t i = 0; i + 1 < pitch.size(); ++i) {
    if (unvoiced(pitch[i]) && pitch[i + 1] > 0) result.starts.push_back(i + 1);
    if (pitch[i] > 0 && unvoiced(pitch[i + 1])) result.ends.push_back(i);
  }
  closeVibratoBoundaries(result, pitch.size() - 1);
  return result;
}

vector<Real> vibratoContour(const vector<Real>& pitch, Real start, Real end) {
  const double first = start;
  if (first > std::numeric_limits<int>::max())
    throw EssentiaException("Vibrato: rounded contour start exceeds the source index range");
  vector<Real> contour;
  for (size_t i = static_cast<size_t>(first); Real(i) <= end; ++i) {
    if (i >= pitch.size()) throw EssentiaException("Vibrato: rounded contour end exceeds the pitch array");
    contour.push_back(1200 * log2(pitch[i] / 55.0));
  }
  return contour;
}

void centerVibratoFrame(vector<Real>& frame) {
  const Real meanPitch = mean(frame, 0, frame.size() - 1);
  for (auto& value : frame) value -= meanPitch;
}

void storeVibrato(double index, Real frequency, Real extent, vector<Real>& frequencies, vector<Real>& extents) {
  if (index >= static_cast<double>(frequencies.size()) || index > std::numeric_limits<int>::max())
    throw EssentiaException("Vibrato: rounded result exceeds the pitch array");
  frequencies[std::size_t(index)] = frequency;
  extents[std::size_t(index)] = extent;
}
}

void Vibrato::processContour(const vector<Real>& pitch, Real start, Real end, vector<Real>& frequencies, vector<Real>& extents) {
  const auto contour = vibratoContour(pitch, start, end);
  SpectralPeakFrontend::Frame frame;
  _frontend.bind(contour, frame);
  _frontend.resetCutter();
  int frameNumber = 0;
  while (_frontend.cut(frame)) {
    ++frameNumber;
    centerVibratoFrame(frame.pcm);
    _frontend.analyze();
    if (!hasProminentVibrato(frame, _minFrequency, _maxFrequency)) continue;
    const Real extent = frame.pcm[argmax(frame.pcm)] + abs(frame.pcm[argmin(frame.pcm)]);
    if (extent < _minExtend || extent > _maxExtend) continue;
    storeVibrato(start + frameNumber - 1, frame.frequencies[0], extent, frequencies, extents);
  }
}

void Vibrato::compute() {
  const auto& pitch = _pitch.get();
  vector<Real> frequencies(pitch.size(), 0), extents(pitch.size(), 0);
  if (!pitch.empty()) {
    if (pitch.size() > std::size_t(std::numeric_limits<int>::max()))
      throw EssentiaException("Vibrato: pitch length exceeds the source index range");
    const auto boundaries = vibratoBoundaries(pitch);
    for (size_t i = 0; i < boundaries.starts.size(); ++i)
      processContour(pitch, boundaries.starts[i], boundaries.ends[i], frequencies, extents);
  }
  _vibratoFrequency.get() = std::move(frequencies);
  _vibratoExtend.get() = std::move(extents);
}

void Vibrato::reset() {
  Algorithm::reset();
  _frontend.resetAll();
}
