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

#pragma once
#include "algorithm.h"
#include "essentiamath.h"
#include <dsp_kernels/recursive_filter.h>
#include <span>

namespace mir_essentia_native::standard {

using ContourRows = std::vector<std::vector<Real>>;

struct ContourInput {
  const ContourRows& bins;
  const ContourRows& saliences;
  const std::vector<Real>& starts;
  Real duration;
};

inline std::size_t contourFrame(Real seconds, Real frameDuration) {
  if (!std::isfinite(seconds) || seconds < 0)
    throw EssentiaException("Contour time must be finite and non-negative");
  const auto frame = mir_essentia_native::round(seconds / frameDuration);
  if (!std::isfinite(frame) || frame >= std::ldexp(Real{1}, std::numeric_limits<std::size_t>::digits))
    throw EssentiaException("Contour frame index is outside the representable range");
  return static_cast<std::size_t>(frame);
}

inline bool validContourValue(Real value) { return !(value < 0); }

inline void validateContourRow(const ContourInput& input, std::size_t row, Real frameDuration) {
  const auto& bins = input.bins[row];
  const auto& saliences = input.saliences[row];
  if (bins.empty() || bins.size() != saliences.size() || bins.size() > std::numeric_limits<int>::max())
    throw EssentiaException("Contour bins and saliences must have the same non-zero row size");
  const auto first = contourFrame(input.starts[row], frameDuration);
  if (bins.size() > std::numeric_limits<std::size_t>::max() - first)
    throw EssentiaException("Contour extends beyond the representable frame range");
  if (!std::all_of(bins.begin(), bins.end(), validContourValue) ||
      !std::all_of(saliences.begin(), saliences.end(), validContourValue))
    throw EssentiaException("Contour bins and saliences must be non-negative");
}

inline std::size_t validateContourInput(const ContourInput& input, Real frameDuration, std::size_t frameLimit) {
  if (!std::isfinite(frameDuration) || frameDuration <= 0)
    throw EssentiaException("Contour frame duration must be finite and positive");
  if (input.bins.size() != input.saliences.size() || input.bins.size() != input.starts.size())
    throw EssentiaException("Contour bins, saliences, and start times must have the same number of rows");
  const auto frames = contourFrame(input.duration, frameDuration);
  if (frames > frameLimit)
    throw EssentiaException("Contour duration exceeds the output geometry");
  if (frames)
    for (std::size_t row = 0; row < input.bins.size(); ++row) validateContourRow(input, row, frameDuration);
  return frames;
}

struct ContourBinRange { Real minimum, maximum; };

inline ContourBinRange contourBinRange(Real minimum, Real maximum, Real reference, Real resolution) {
  const Real binsInOctave = 1200.0 / resolution;
  const Real lastBin = std::floor(6000.0 / resolution) - 1;
  return {static_cast<Real>(std::max(0.0, std::floor(binsInOctave * mir_essentia_native::log2(minimum / reference) + 0.5))),
      static_cast<Real>(std::min(0.0 + lastBin, std::floor(binsInOctave * mir_essentia_native::log2(maximum / reference) + 0.5)))};
}

// Mono and Multi calculated row means before the source zero-frame return.
inline void requireNonEmptyMeanRows(const ContourInput& input) {
  const auto emptyRow = [](const auto& row) { return row.empty(); };
  if (std::any_of(input.bins.begin(), input.bins.end(), emptyRow) ||
      std::any_of(input.saliences.begin(), input.saliences.end(), emptyRow))
    throw EssentiaException("trying to calculate mean of empty array");
}

inline int melodyAveragerSize(Real frameDuration) {
  const auto size = std::floor(5 / frameDuration);
  if (!std::isfinite(size) || size < 0 || static_cast<double>(size) >= std::numeric_limits<int>::max())
    throw EssentiaException("Melody smoothing window is outside the representable range");
  const int frames = static_cast<int>(size);
  return frames % 2 == 0 ? frames + 1 : frames;
}

struct MelodyContour {
  std::size_t start, end; // half-open, preserving the source's inclusive last frame
  Real binMean, deviation, salienceMean, salienceTotal;

  bool contains(std::size_t frame) const { return start <= frame && frame < end; }
};

inline MelodyContour describeContour(const ContourInput& input, std::size_t row, Real frameDuration) {
  const auto& bins = input.bins[row];
  const auto& saliences = input.saliences[row];
  const auto first = contourFrame(input.starts[row], frameDuration);
  const Real binMean = mean(bins);
  return {first, first + bins.size(), binMean, stddev(bins, binMean), mean(saliences),
      static_cast<Real>(std::accumulate(saliences.begin(), saliences.end(), 0.0))};
}

inline std::vector<MelodyContour> describeContours(const ContourInput& input, Real frameDuration) {
  std::vector<MelodyContour> contours;
  contours.reserve(input.bins.size());
  for (std::size_t row = 0; row < input.bins.size(); ++row)
    contours.push_back(describeContour(input, row, frameDuration));
  return contours;
}

using ContourIndices = std::vector<std::size_t>;
using ContourPairs = std::vector<std::pair<std::size_t, std::size_t>>;

inline ContourIndices allContourIndices(std::size_t count) {
  ContourIndices indices(count);
  std::iota(indices.begin(), indices.end(), std::size_t{});
  return indices;
}

struct ContourSelection {
  ContourIndices selected;
  ContourIndices ignored;
};

inline void requireMeanIntervals(std::span<const MelodyContour> tracks, const ContourIndices& selected,
    std::size_t frames) {
  for (auto index : selected)
    if (tracks[index].end > frames) throw EssentiaException("Selected contour is outside the melody pitch mean");
}

inline Real overlapBinDistance(const ContourRows& bins, std::span<const MelodyContour> tracks,
    std::size_t first, std::size_t second) {
  const auto begin = std::max(tracks[first].start, tracks[second].start);
  const auto end = std::min(tracks[first].end, tracks[second].end);
  if (begin >= end) return 0;
  Real distance = 0;
  for (std::size_t frame = begin; frame < end; ++frame)
    distance += bins[first][frame - tracks[first].start] - bins[second][frame - tracks[second].start];
  return std::abs(distance) / (end - begin);
}

inline ContourPairs contourDuplicates(const ContourRows& bins, std::span<const MelodyContour> tracks,
    const ContourIndices& selected, Real minimum, Real maximum) {
  ContourPairs duplicates;
  for (std::size_t i = 0; i < selected.size(); ++i) {
    for (std::size_t j = i + 1; j < selected.size(); ++j) {
      const Real distance = overlapBinDistance(bins, tracks, selected[i], selected[j]);
      if (distance > minimum && distance < maximum) duplicates.emplace_back(selected[i], selected[j]);
    }
  }
  return duplicates;
}

inline Real melodyMeanAt(const ContourRows& bins, std::span<const MelodyContour> tracks,
    const ContourIndices& selected, std::size_t frame, Real previous) {
  Real weightedBins = 0;
  Real weights = 0;
  for (auto index : selected) {
    const auto& contour = tracks[index];
    if (contour.contains(frame)) {
      weightedBins += contour.salienceTotal * bins[index][frame - contour.start];
      weights += contour.salienceTotal;
    }
  }
  return weights > 0 ? weightedBins / weights : previous;
}

inline void configureMelodyAverage(dsp_kernels::PreparedRecursiveFilter& average, int size) {
  if (size <= 1) throw EssentiaException("MovingAverage: size must exceed one");
  const std::vector<Real> numerator(size, 1.0 / size);
  constexpr Real denominator[] = {1.0f};
  if (!average.prepare(numerator, denominator, dsp_kernels::SubnormalStatePolicy::FlushAll))
    throw EssentiaException("Melody moving average could not be prepared");
}

inline void smoothMelodyMean(dsp_kernels::PreparedRecursiveFilter& average, std::vector<Real>& melody, std::size_t shift) {
  const Real first = melody.front();
  const Real last = melody.back();
  melody.resize(melody.size() + shift, last);
  melody.insert(melody.begin(), shift, first);
  std::vector<Real> smoothed(melody.size());
  average.reset();
  if (!average.process_ieee(melody, smoothed))
    throw EssentiaException("Melody moving average could not process the padded contour");
  melody.assign(smoothed.begin() + 2 * shift, smoothed.end());
}

inline void melodyPitchMean(dsp_kernels::PreparedRecursiveFilter& average, std::size_t shift, const ContourRows& bins,
    std::span<const MelodyContour> tracks, const ContourIndices& selected, std::vector<Real>& melody) {
  Real previous = 0;
  for (std::size_t frame = 0; frame < melody.size(); ++frame) {
    previous = melodyMeanAt(bins, tracks, selected, frame, previous);
    melody[frame] = previous;
  }
  const auto firstVoiced = std::find_if(melody.begin(), melody.end(), [](Real bin) { return bin > 0; });
  if (firstVoiced != melody.end()) std::fill(melody.begin(), firstVoiced, *firstVoiced);
  smoothMelodyMean(average, melody, shift);
}

// The source initializes this accumulation with integer 0. Preserve narrowing
// at every addition on defined values and reject before an unsafe conversion.
inline int sumMelodyBins(int total, Real bin) {
  const double next = static_cast<Real>(total) + bin;
  if (!std::isfinite(next) || next <= static_cast<double>(std::numeric_limits<int>::min()) - 1 ||
      next >= static_cast<double>(std::numeric_limits<int>::max()) + 1)
    throw EssentiaException("Melody pitch mean exceeds the integer accumulation range");
  return static_cast<int>(next);
}

inline Real duplicateMean(std::span<const Real> melody, const MelodyContour& contour) {
  const auto interval = melody.subspan(contour.start, contour.end - contour.start);
  Real result = std::accumulate(interval.begin(), interval.end(), 0, sumMelodyBins);
  return result / interval.size();
}

inline void removeMonoDuplicates(const ContourPairs& duplicates, std::span<const MelodyContour> tracks,
    std::span<const Real> melody, bool guessUnvoiced, ContourSelection& selection) {
  std::vector<Real> means(tracks.size());
  for (auto index : selection.selected) means[index] = duplicateMean(melody, tracks[index]);
  for (const auto& [first, second] : duplicates) {
    const Real firstDistance = std::abs(tracks[first].binMean - means[first]);
    const Real secondDistance = std::abs(tracks[second].binMean - means[second]);
    const auto removed = firstDistance < secondDistance ? second : first;
    std::erase(selection.selected, removed);
    if (guessUnvoiced) selection.ignored.push_back(removed);
  }
}

inline bool melodyOutlier(std::span<const Real> melody, const MelodyContour& contour, Real maximum) {
  const auto interval = melody.subspan(contour.start, contour.end - contour.start);
  Real average = std::accumulate(interval.begin(), interval.end(), 0.0);
  average /= interval.size();
  return std::abs(contour.binMean - average) > maximum;
}

inline void removeMelodyOutliers(std::span<const MelodyContour> tracks, std::span<const Real> melody,
    Real maximum, bool guessUnvoiced, ContourSelection& selection) {
  std::erase_if(selection.selected, [&](auto index) {
    if (!melodyOutlier(melody, tracks[index], maximum)) return false;
    if (guessUnvoiced) selection.ignored.push_back(index);
    return true;
  });
}

struct MonoMelodySettings {
  int iterations;
  std::size_t smoothingShift;
  Real duplicateMinimum, duplicateMaximum, outlierMaximum;
  bool guessUnvoiced;
};

inline ContourSelection filterMonoMelody(const ContourRows& bins, std::span<const MelodyContour> tracks,
    const ContourSelection& initial, dsp_kernels::PreparedRecursiveFilter& average, std::size_t frames, MonoMelodySettings settings) {
  requireMeanIntervals(tracks, initial.selected, frames);
  const auto duplicates = contourDuplicates(bins, tracks, initial.selected,
      settings.duplicateMinimum, settings.duplicateMaximum);
  if (settings.smoothingShift > (std::vector<Real>{}.max_size() - frames) / 2)
    throw EssentiaException("Melody smoothing exceeds the output geometry");
  std::vector<Real> melody(frames);
  auto selection = initial;
  for (int i = 0; i < settings.iterations; ++i) {
    melodyPitchMean(average, settings.smoothingShift, bins, tracks, selection.selected, melody);
    selection = initial;
    removeMonoDuplicates(duplicates, tracks, melody, settings.guessUnvoiced, selection);
    melodyPitchMean(average, settings.smoothingShift, bins, tracks, selection.selected, melody);
    removeMelodyOutliers(tracks, melody, settings.outlierMaximum, settings.guessUnvoiced, selection);
  }
  return selection;
}

struct MelodyPeak { Real salience = 0, bin = 0, confidence = 0; };

inline MelodyPeak strongestContour(const ContourRows& bins, std::span<const MelodyContour> tracks,
    const ContourIndices& selected, std::size_t frame) {
  MelodyPeak peak;
  for (auto index : selected) {
    const auto& contour = tracks[index];
    if (contour.contains(frame) && contour.salienceTotal > peak.salience)
      peak = {contour.salienceTotal, bins[index][frame - contour.start], contour.salienceMean};
  }
  return peak;
}

inline MelodyPeak monoMelodyPeak(const ContourRows& bins, std::span<const MelodyContour> tracks,
    const ContourSelection& selection, std::size_t frame, bool guessUnvoiced) {
  auto peak = strongestContour(bins, tracks, selection.selected, frame);
  if (peak.salience == 0 && guessUnvoiced) {
    peak = strongestContour(bins, tracks, selection.ignored, frame);
    if (peak.salience != 0) peak.confidence = 0.0 - peak.confidence;
  }
  return peak;
}

inline void storeMonoMelody(const ContourRows& bins, std::span<const MelodyContour> tracks,
    const ContourSelection& selection, Real reference, Real base, bool guessUnvoiced,
    std::vector<Real>& pitch, std::vector<Real>& confidence) {
  for (std::size_t frame = 0; frame < pitch.size(); ++frame) {
    const auto peak = monoMelodyPeak(bins, tracks, selection, frame, guessUnvoiced);
    pitch[frame] = peak.salience == 0 ? 0 : reference * std::pow(base, peak.bin);
    confidence[frame] = peak.confidence;
  }
}
}
