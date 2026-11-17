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

#include "peakdetection.h"
#include <rhythm_reference_ports/interpolated_peaks.h>

using namespace mir_essentia_native;
using namespace standard;


const char* PeakDetection::name = "PeakDetection";
const char* PeakDetection::category = "Standard";
const char* PeakDetection::description = DOC("This algorithm detects local maxima (peaks) in an array. The algorithm finds positive slopes and detects a peak when the slope changes sign and the peak is above the threshold.\n"
"It optionally interpolates using parabolic curve fitting.\n"
"When two consecutive peaks are closer than the `minPeakDistance` parameter, the smallest one is discarded. A value of 0 bypasses this feature.\n"
"\n"
"Exceptions are thrown if parameter \"minPosition\" is greater than parameter \"maxPosition\", also if the size of the input array is less than 2 elements.\n"
"\n"
"References:\n"
"  [1] Peak Detection,\n"
"  http://ccrma.stanford.edu/~jos/parshl/Peak_Detection_Steps_3.html");

void PeakDetection::configure() {
  _minPos = parameter("minPosition").toReal();
  _maxPos = parameter("maxPosition").toReal();
  _threshold = parameter("threshold").toReal();
  _maxPeaks = parameter("maxPeaks").toInt();
  _range = parameter("range").toReal();
  _interpolate = parameter("interpolate").toBool();
  _orderBy = parameter("orderBy").toLower();
  _minPeakDistance = parameter("minPeakDistance").toReal();

  if (_minPos >= _maxPos) {
    throw EssentiaException("PeakDetection: The minimum position has to be less than the maximum position");
  }

}

namespace {
using rhythm_reference_ports::PeakProcessStatus;
std::pair<std::vector<Real>,std::vector<Real>> unpackPeaks(
    std::span<const rhythm_reference_ports::InterpolatedPeak> peaks) {
  std::vector<Real> positions, amplitudes;
  for (const auto& peak : peaks) {
    positions.push_back(peak.position);
    amplitudes.push_back(peak.value);
  }
  return {std::move(positions),std::move(amplitudes)};
}
const char* processError(PeakProcessStatus status) {
  switch (status) {
  case PeakProcessStatus::InvalidStart: return "unrepresentable starting bin";
  case PeakProcessStatus::TwoBinZeroStart: return "unsupported two-bin zero-start source access";
  case PeakProcessStatus::NonAdvancing: return "unsupported non-advancing source loop";
  case PeakProcessStatus::UnorderedPeaks: return "unordered source peak sorting";
  default: return "invalid peak input";
  }
}
}

void PeakDetection::compute() {
  using namespace rhythm_reference_ports;
  const auto& array = _array.get();
  if (array.size() < 2) throw EssentiaException("PeakDetection: The size of the array must be at least 2, for the peak detection to work");
  if (_orderBy != "position" && _orderBy != "amplitude")
    throw EssentiaException("PeakDetection: Unsupported ordering type: '" + _orderBy + "'");
  const auto order = _orderBy == "amplitude" ? PeakOrdering::Amplitude : PeakOrdering::Position;
  const InterpolatedPeakConfig config{_range, _minPos, _maxPos, _threshold, _minPeakDistance,
      std::size_t(_maxPeaks), _interpolate, order, InterpolatedPeakProfile::Essentia};
  PreparedInterpolatedPeaks finder;
  if (!finder.prepare(array.size(), config)) throw EssentiaException("PeakDetection: unsupported peak geometry");
  if (!finder.process(array)) throw EssentiaException("PeakDetection: ", processError(finder.status()));

  auto [positions, amplitudes] = unpackPeaks(finder.peaks());
  _positions.get() = std::move(positions);
  _values.get() = std::move(amplitudes);
}
