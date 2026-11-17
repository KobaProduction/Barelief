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

#include "pitchcontours.h"
#include "essentiamath.h"

using namespace std;
using namespace mir_essentia_native;
using namespace standard;

const char* PitchContours::name = "PitchContours";
const char* PitchContours::category = "Pitch";
const char* PitchContours::description = DOC("This algorithm tracks a set of predominant pitch contours of an audio signal. This algorithm is intended to receive its \"frequencies\" and \"magnitudes\" inputs from the PitchSalienceFunctionPeaks algorithm outputs aggregated over all frames in the sequence. The output is a vector of estimated melody pitch values.\n"
"\n"
"When input vectors differ in size, an exception is thrown. Input vectors must not contain negative salience values otherwise an exception is thrown. Avoiding erroneous peak duplicates (peaks of the same cent bin) is up to the user's own control and is highly recommended, but no exception will be thrown.\n"
"\n"
"Recommended processing chain: (see [1]): EqualLoudness -> frame slicing with sample rate = 44100, frame size = 2048, hop size = 128 -> Windowing with Hann, x4 zero padding -> Spectrum -> SpectralPeaks -> PitchSalienceFunction (10 cents bin resolution) -> PitchSalienceFunctionPeaks.\n"
"\n"
"References:\n"
"  [1] J. Salamon and E. Gómez, \"Melody extraction from polyphonic music\n"
"  signals using pitch contour characteristics,\" IEEE Transactions on Audio,\n"
"  Speech, and Language Processing, vol. 20, no. 6, pp. 1759–1770, 2012.\n");

void PitchContours::configure() {
  _binResolution = parameter("binResolution").toReal();
  _peakFrameThreshold = parameter("peakFrameThreshold").toReal();
  _peakDistributionThreshold = parameter("peakDistributionThreshold").toReal();
  _sampleRate = parameter("sampleRate").toReal();
  _hopSize = parameter("hopSize").toInt();

  _timeContinuityInFrames = (parameter("timeContinuity").toReal() / 1000.0) * _sampleRate / _hopSize;
  _minDurationInFrames = (parameter("minDuration").toReal() / 1000.0) * _sampleRate / _hopSize;
  // pitch continuity during 1 frame
  _pitchContinuityInBins = parameter("pitchContinuity").toReal() * 1000.0 * _hopSize / _sampleRate / _binResolution;

  _frameDuration = _hopSize / _sampleRate;
}

namespace {
void validateContourPeaks(const vector<vector<Real>>& bins, const vector<vector<Real>>& saliences) {
  const auto limit = std::size_t(std::numeric_limits<int>::max());
  if (bins.size() != saliences.size() || bins.size() > limit)
    throw EssentiaException("PitchContours: peakBins and peakSaliences input vectors must have the same size");
  for (std::size_t frame = 0; frame < bins.size(); ++frame) {
    if (bins[frame].size() != saliences[frame].size() || bins[frame].size() > limit)
      throw EssentiaException("PitchContours: peakBins and peakSaliences input vectors must have the same size");
    if (std::any_of(saliences[frame].begin(), saliences[frame].end(), [](Real x) { return x < 0; }))
      throw EssentiaException("PitchContours: salience peaks values input must be non-negative");
  }
}
}

void PitchContours::resetPeaks() {
  _salientPeaksBins.assign(_numberFrames, {});
  _salientPeaksValues.assign(_numberFrames, {});
  _nonSalientPeaksBins.assign(_numberFrames, {});
  _nonSalientPeaksValues.assign(_numberFrames, {});
}

PitchContours::FramePeaks PitchContours::filterFrames(const Rows& bins, const Rows& saliences) {
  FramePeaks passing;
  for (std::size_t frame = 0; frame < _numberFrames; ++frame) {
    if (saliences[frame].empty()) continue;
    const Real threshold = _peakFrameThreshold * saliences[frame][argmax(saliences[frame])];
    for (std::size_t peak = 0; peak < bins[frame].size(); ++peak) {
      if (saliences[frame][peak] < threshold) {
        _nonSalientPeaksBins[frame].push_back(bins[frame][peak]);
        _nonSalientPeaksValues[frame].push_back(saliences[frame][peak]);
      } else passing.emplace_back(frame, peak);
    }
  }
  return passing;
}

void PitchContours::filterDistribution(const Rows& bins, const Rows& saliences, const FramePeaks& passing) {
  vector<Real> values;
  for (const auto& [frame, peak] : passing) values.push_back(saliences[frame][peak]);
  const Real average = mean(values);
  const Real threshold = average - stddev(values, average) * _peakDistributionThreshold;
  for (const auto& [frame, peak] : passing) {
    const bool weak = saliences[frame][peak] < threshold;
    auto& outBins = weak ? _nonSalientPeaksBins : _salientPeaksBins;
    auto& outValues = weak ? _nonSalientPeaksValues : _salientPeaksValues;
    outBins[frame].push_back(bins[frame][peak]);
    outValues[frame].push_back(saliences[frame][peak]);
  }
}

void PitchContours::compute() {
  const auto& bins = _peakBins.get();
  const auto& saliences = _peakSaliences.get();
  validateContourPeaks(bins, saliences);
  _numberFrames = bins.size();
  _duration.get() = _numberFrames * _frameDuration;
  resetPeaks();
  const auto passing = filterFrames(bins, saliences);
  if (passing.empty()) {
    _contoursBins.get().clear();
    _contoursSaliences.get().clear();
    _contoursStartTimes.get().clear();
    return;
  }
  filterDistribution(bins, saliences, passing);
  publishTrackedContours();
}

void PitchContours::publishTrackedContours() {
  for (;;) {
    auto contour = trackPitchContour();
    if (contour.bins.empty()) break;
    if (!(contour.bins.size() >= _minDurationInFrames)) continue;
    _contoursStartTimes.get().push_back(Real(contour.start) * _frameDuration);
    _contoursBins.get().push_back(std::move(contour.bins));
    _contoursSaliences.get().push_back(std::move(contour.saliences));
  }
}

int PitchContours::findNextPeak(const Rows& bins, const vector<Real>& contour, std::size_t frame, bool backward) {
  int index = -1;
  Real best = _pitchContinuityInBins;
  const Real previous = backward ? contour.front() : contour.back();
  for (std::size_t peak = 0; peak < bins[frame].size(); ++peak) {
    const Real distance = abs(previous - bins[frame][peak]);
    if (distance < best) {
      best = distance;
      index = static_cast<int>(peak);
    }
  }
  return index;
}

void PitchContours::removePeak(Rows& bins, Rows& values, std::size_t frame, int peak) {
  bins[frame].erase(bins[frame].begin() + peak);
  values[frame].erase(values[frame].begin() + peak);
}

std::pair<std::size_t,int> PitchContours::strongestSalientPeak() {
  std::pair<std::size_t,int> winner{0, -1};
  Real best = 0.f;
  for (std::size_t frame = 0; frame < _numberFrames; ++frame) {
    const auto& values = _salientPeaksValues[frame];
    if (values.empty()) continue;
    const auto peak = argmax(values);
    if (values[peak] > best) {
      best = values[peak];
      winner = {frame, peak};
    }
  }
  return winner;
}

void PitchContours::addPeak(Contour& contour, std::size_t frame, int peak, bool backward, bool salient) {
  const auto& bins = salient ? _salientPeaksBins : _nonSalientPeaksBins;
  const auto& values = salient ? _salientPeaksValues : _nonSalientPeaksValues;
  if (backward) {
    contour.bins.insert(contour.bins.begin(), bins[frame][peak]);
    contour.saliences.insert(contour.saliences.begin(), values[frame][peak]);
    --contour.start;
  } else {
    contour.bins.push_back(bins[frame][peak]);
    contour.saliences.push_back(values[frame][peak]);
  }
}

bool PitchContours::advanceContour(Contour& contour, std::size_t frame, bool backward, int& gap, BorrowedPeaks& borrowed) {
  const int peak = findNextPeak(_salientPeaksBins, contour.bins, frame, backward);
  if (peak >= 0) {
    addPeak(contour, frame, peak, backward, true);
    removePeak(_salientPeaksBins, _salientPeaksValues, frame, peak);
    gap = 0;
    return true;
  }
  if (gap + 1 > _timeContinuityInFrames) return false;
  const int softPeak = findNextPeak(_nonSalientPeaksBins, contour.bins, frame, backward);
  if (softPeak < 0) return false;
  addPeak(contour, frame, softPeak, backward, false);
  borrowed.emplace_back(frame, softPeak);
  ++gap;
  return true;
}

void PitchContours::trackForward(Contour& contour, BorrowedPeaks& borrowed) {
  int gap = 0;
  for (auto frame = contour.start + 1; frame < _numberFrames; ++frame)
    if (!advanceContour(contour, frame, false, gap, borrowed)) break;
  contour.bins.resize(contour.bins.size() - gap);
  contour.saliences.resize(contour.saliences.size() - gap);
}

void PitchContours::trackBackward(Contour& contour, BorrowedPeaks& borrowed) {
  int gap = 0;
  for (auto frame = contour.start; frame > 0; --frame)
    if (!advanceContour(contour, frame - 1, true, gap, borrowed)) break;
  contour.bins.erase(contour.bins.begin(), contour.bins.begin() + gap);
  contour.saliences.erase(contour.saliences.begin(), contour.saliences.begin() + gap);
  contour.start += gap;
  for (const auto& [frame, peak] : borrowed)
    if (frame >= contour.start && frame <= contour.start + contour.bins.size())
      removePeak(_nonSalientPeaksBins, _nonSalientPeaksValues, frame, peak);
}

PitchContours::Contour PitchContours::trackPitchContour() {
  const auto [frame, peak] = strongestSalientPeak();
  if (peak < 0) return {};
  Contour contour{frame, {}, {}};
  BorrowedPeaks borrowed;
  addPeak(contour, frame, peak, false, true);
  removePeak(_salientPeaksBins, _salientPeaksValues, frame, peak);
  trackForward(contour, borrowed);
  if (frame != 0) trackBackward(contour, borrowed);
  // The starting-frame case has its own source early minimum-length gate.
  else if (contour.bins.size() < _timeContinuityInFrames) return {};
  return contour;
}
