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

#include "pitchfilter.h"
#include "essentiamath.h"

using namespace std;
using namespace mir_essentia_native;
using namespace standard;

const char* PitchFilter::name = "PitchFilter";
const char* PitchFilter::category = "Pitch";
const char* PitchFilter::description = DOC("This algorithm corrects the fundamental frequency estimations for a sequence of frames given pitch values together with their confidence values. In particular, it removes non-confident parts and spurious jumps in pitch and applies octave corrections.\n"
"\n"
"They can be computed with the PitchYinFFT, PitchYin, or PredominantPitchMelodia algorithms.\n"
"If you use PredominantPitchMelodia with guessUnvoiced=True, set useAbsolutePitchConfidence=True.\n"
"\n"
"The algorithm can be used for any type of monophonic and heterophonic music.\n"
"\n"
"The original algorithm [1] was proposed to be used for Makam music and employs signal"
"\"energy\" of frames instead of pitch confidence.\n"
"\n"
"References:\n"
"  [1] B. Bozkurt, \"An Automatic Pitch Analysis Method for Turkish Maqam\n"
"  Music,\" Journal of New Music Research. 37(1), 1-13.\n");


void PitchFilter::configure() {
  _minChunkSize = parameter("minChunkSize").toInt();
  _useAbsolutePitchConfidence = parameter("useAbsolutePitchConfidence").toBool();
  _confidenceThreshold = parameter("confidenceThreshold").toInt();
}

namespace {
void validatePitchDimensions(std::size_t pitchCount, std::size_t confidenceCount) {
  if (pitchCount != confidenceCount)
    throw EssentiaException("PitchFilter: Pitch and pitchConfidence vectors should be of the same size.");
  if (pitchCount == 0) throw EssentiaException("PitchFilter: Pitch and pitchConfidence vectors are empty.");
  if (pitchCount > std::size_t(std::numeric_limits<int>::max()))
    throw EssentiaException("PitchFilter: pitch exceeds the source histogram count");
}
}

vector<Real> PitchFilter::validatedConfidence(const vector<Real>& pitch, const vector<Real>& confidence) {
  validatePitchDimensions(pitch.size(), confidence.size());
  auto result = confidence;
  for (std::size_t i = 0; i < pitch.size(); ++i) {
    if (pitch[i] < 0) throw EssentiaException("PitchFilter: Pitch values should be non-negative.");
    if (!(result[i] < 0)) continue;
    if (!_useAbsolutePitchConfidence)
      throw EssentiaException("PitchFilter: Pitch confidence values should be non-negative.");
    result[i] = -result[i];
  }
  return result;
}

void PitchFilter::applyBothDirections(vector<Real>& pitch, PitchCorrection correction) {
  (this->*correction)(pitch);
  std::reverse(pitch.begin(), pitch.end());
  (this->*correction)(pitch);
  std::reverse(pitch.begin(), pitch.end());
}

void PitchFilter::compute() {
  const auto& pitch = _pitch.get();
  const auto confidence = validatedConfidence(pitch, _pitchConfidence.get());
  auto filtered = pitch;
  correctOctaveErrorsByChunks(filtered);
  removeExtremeValues(filtered);
  applyBothDirections(filtered, &PitchFilter::correctJumps);
  filterNoiseRegions(filtered);
  applyBothDirections(filtered, &PitchFilter::correctOctaveErrors);
  correctOctaveErrorsByChunks(filtered);
  filterChunksByPitchConfidence(filtered, confidence);
  _pitchFiltered.get() = std::move(filtered);
}

bool PitchFilter::areClose(Real num1, Real num2) {
  Real d = fabs(num1 - num2);
  Real av = (num1 + num2) / 2;

  if (av == 0)  // num1 and num2 >= 0, thus num1 = num2 = 0
    return true;
  else if (d/av < 0.2)
    return true;
  else
    return false;
}

namespace {
Real chunkInterval(const vector<Real>& pitch, std::size_t i) {
  if (i == 0) return -1.f;
  if (i == pitch.size() - 1) return 1.f;
  return pitch[i] / pitch[i - 1];
}
}

void PitchFilter::splitToChunks(const vector<Real>& pitch, vector<vector<Real>>& chunks,
    vector<long long>& indexes, vector<long long>& sizes) {
  for (std::size_t i = 0; i < pitch.size(); ++i) {
    const Real interval = chunkInterval(pitch, i);
    if (interval < .80 || interval > 1.2) {
      chunks.push_back({pitch[i]});
      indexes.push_back(i);
    } else chunks.back().push_back(pitch[i]);
  }
  for (const auto& chunk : chunks) sizes.push_back(chunk.size());
}

void PitchFilter::joinChunks(const vector <vector <Real> >& chunks, vector <Real>& result) {
  result.clear();
  for (size_t i=0; i<chunks.size(); i++) {
    result.insert(result.end(), chunks[i].begin(), chunks[i].end());
  }
}

Real PitchFilter::confidenceOfChunk(const vector <Real>& PitchConfidence, long long chunkIndex, long long chunkSize) {
  return accumulate(PitchConfidence.begin() + chunkIndex, PitchConfidence.begin() + chunkIndex + chunkSize, 0.0) / chunkSize;
}

Real PitchFilter::chunkCorrection(const vector<Real>& left, const vector<Real>& center, const vector<Real>& right) {
  if (areClose(center.front() / 2, left.back()) && center.back() / 1.5 > right.front()) return .5f;
  if (areClose(center.back() / 2, right.front()) && center.front() / 1.5 > left.back()) return .5f;
  if (areClose(center.front() * 2, left.back()) && center.back() * 1.5 < right.front()) return 2.f;
  if (center.front() * 1.5 < left.back() && areClose(center.back() * 2, right.front())) return 2.f;
  return 1.f;
}

void PitchFilter::correctOctaveErrorsByChunks(vector<Real>& pitch) {
  vector<vector<Real>> chunks;
  vector<long long> indexes, sizes;
  splitToChunks(pitch, chunks, indexes, sizes);
  for (std::size_t i = 1; i + 1 < chunks.size(); ++i) {
    auto& chunk = chunks[i];
    if (chunk.size() >= chunks[i - 1].size() && chunk.size() >= chunks[i + 1].size()) continue;
    const Real correction = chunkCorrection(chunks[i - 1], chunk, chunks[i + 1]);
    if (correction != 1.)
      for (auto& value : chunk) value *= correction;
  }
  joinChunks(chunks, pitch);
}

namespace {
Real histogramPitchLimit(const vector<Real>& pitch) {
  constexpr int bins = 99;
  vector<int> counts(bins);
  vector<Real> centers(bins);
  hist(pitch.data(), pitch.size(), counts.data(), centers.data(), bins);
  const auto total = std::accumulate(counts.begin(), counts.end(), 0);
  for (int i = 0; i + 1 < bins; ++i) {
    if (counts[i] || counts[i + 1]) continue;
    if (std::accumulate(counts.begin(), counts.begin() + i, 0) > 0.9 * total) return centers[i];
  }
  return pitch[argmax(pitch)];
}
}

void PitchFilter::removeExtremeValues(vector<Real>& pitch) {
  const Real average = mean(pitch);
  const Real deviation = stddev(pitch, average);
  const Real maximum = fmin(histogramPitchLimit(pitch), fmax(average * 4, average + 2 * deviation));
  for (auto& value : pitch) if (value > maximum) value = 0;
  const Real minimum = mean(pitch) / 4;
  for (auto& value : pitch) if (value < minimum) value = 0;
}

void PitchFilter::correctJump(vector<Real>& pitch, std::size_t index, std::size_t after) {
  if (!(areClose(pitch[after], pitch[after + 1]) && areClose(pitch[after + 1], pitch[after + 2]))) return;
  if (!areClose(pitch[index], pitch[index - 1]) && !areClose(pitch[index], pitch[after]))
    pitch[index] = pitch[index - 1];
  if (after > index + 1 && !areClose(pitch[after - 1], pitch[index - 1]) && !areClose(pitch[after - 1], pitch[after]))
    pitch[after - 1] = pitch[after];
}

void PitchFilter::correctJumps(vector<Real>& pitch) {
  for (std::size_t i = 4; i + 6 < pitch.size(); ++i) {
    if (!(areClose(pitch[i - 4], pitch[i - 3]) && areClose(pitch[i - 3], pitch[i - 2]) &&
          areClose(pitch[i - 2], pitch[i - 1]))) continue;
    for (int width = 4; width > 0; --width) correctJump(pitch, i, i + width);
  }
}

void PitchFilter::filterNoiseRound(vector<Real>& pitch) {
  for (std::size_t i = 1; i + 2 < pitch.size(); ++i)
    if (!areClose(pitch[i - 1], pitch[i]) && !areClose(pitch[i], pitch[i + 1])) pitch[i] = 0;
  for (std::size_t i = 2; i + 3 < pitch.size(); ++i) {
    if (!areClose(pitch[i - 2], pitch[i]) && !areClose(pitch[i - 1], pitch[i]) &&
        !areClose(pitch[i + 1], pitch[i + 2]) && !areClose(pitch[i + 1], pitch[i + 3])) {
      pitch[i] = 0;
      pitch[i + 1] = 0;
    }
  }
}

void PitchFilter::filterVariableNoise(vector<Real>& pitch) {
  for (std::size_t i = 1; i + 2 < pitch.size(); ++i) {
    if (!areClose(pitch[i - 1], pitch[i]) && !areClose(pitch[i], pitch[i + 1]) &&
        !areClose(pitch[i + 1], pitch[i + 2]) && !areClose(pitch[i - 1], pitch[i + 1]) &&
        !areClose(pitch[i], pitch[i + 2]) && !areClose(pitch[i - 1], pitch[i + 2])) {
      pitch[i] = 0;
      pitch[i + 1] = 0;
    }
  }
}

void PitchFilter::filterNoiseRegions(vector<Real>& pitch) {
  for (int round = 0; round < 3; ++round) filterNoiseRound(pitch);
  filterVariableNoise(pitch);
}

Real PitchFilter::correctOctave(Real pitch, Real previous, Real center) {
  if (pitch > center * 1.8) {
    if (areClose(previous, pitch / 2)) return pitch / 2;
    if (areClose(previous, pitch / 4)) return pitch / 4;
  } else if (pitch < center / 1.8) {
    if (areClose(previous, pitch * 2)) return pitch * 2;
    if (areClose(previous, pitch * 4)) return pitch * 4;
  }
  return pitch;
}

void PitchFilter::correctOctaveErrors(vector<Real>& pitch) {
  const Real center = (median(pitch) + mean(pitch)) / 2;
  for (std::size_t i = 4; i + 2 < pitch.size(); ++i) {
    if (areClose(pitch[i - 1], pitch[i - 2]) && areClose(pitch[i - 2], pitch[i - 3]) &&
        areClose(pitch[i - 3], pitch[i - 4]))
      pitch[i] = correctOctave(pitch[i], pitch[i - 1], center);
  }
}

void PitchFilter::filterChunksByPitchConfidence(vector<Real>& pitch, const vector<Real>& confidence) {
  vector<vector<Real>> chunks;
  vector<long long> indexes, lengths;
  splitToChunks(pitch, chunks, indexes, lengths);
  const auto longest = std::max_element(lengths.begin(), lengths.end()) - lengths.begin();
  const Real minimum = confidenceOfChunk(confidence, indexes[longest], lengths[longest]) / _confidenceThreshold;
  for (std::size_t i = 0; i < chunks.size(); ++i) {
    auto& chunk = chunks[i];
    if (!(chunk[argmax(chunk)] > 0)) continue;
    if (lengths[i] < _minChunkSize ||
        (lengths[i] < 3LL * _minChunkSize && confidenceOfChunk(confidence, indexes[i], lengths[i]) < minimum))
      std::fill(chunk.begin(), chunk.end(), 0.f);
  }
  joinChunks(chunks, pitch);
}
