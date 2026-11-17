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

#include "pitchcontoursegmentation.h"
#include "essentiamath.h"

using namespace std;
using namespace mir_essentia_native;
using namespace standard;

const char* PitchContourSegmentation::name = "PitchContourSegmentation";
const char* PitchContourSegmentation::category = "Pitch";
const char* PitchContourSegmentation::description = DOC("This algorithm converts a pitch sequence estimated from an audio signal into a set of discrete note events. Each note is defined by its onset time, duration and MIDI pitch value, quantized to the equal tempered scale.\n"
"\n"
"Note segmentation is performed based on pitch contour characteristics (island building) and signal RMS. Notes below an adjustable minimum duration are rejected.\n"
"\n"
"References:\n"
"  [1] R. J. McNab et al., \"Signal processing for melody transcription,\" in Proc. \n"
"  Proc. 19th Australasian Computer Science Conf., 1996");


void PitchContourSegmentation::configure() {
  _minDur = parameter("minDuration").toReal();
  _tuningFreq = parameter("tuningFrequency").toReal();
  _hopSize = parameter("hopSize").toReal();
  _sampleRate = parameter("sampleRate").toReal();
  _pitchDistanceThreshold = parameter("pitchDistanceThreshold").toReal();
  _rmsThreshold = parameter("rmsThreshold").toReal();

}

PitchContourSegmentation::Settings PitchContourSegmentation::validateInputs(
    const vector<Real>& pitch, const vector<Real>& signal) const {
  if (pitch.size() > std::numeric_limits<int>::max() || signal.size() > std::numeric_limits<int>::max() - _frameSizeFeat / 2)
    throw EssentiaException("PitchContourSegmentation: input exceeds the source index range");
  if (!std::isfinite(_hopSize) || !std::isfinite(_sampleRate) || _hopSize <= 0 || _sampleRate <= 0)
    throw EssentiaException("PitchContourSegmentation: invalid pitch and PCM clocks");
  const auto minimumFrames = round(_minDur * Real(_sampleRate) / Real(_hopSize));
  if (!std::isfinite(minimumFrames) || minimumFrames < 0 ||
      static_cast<double>(minimumFrames) > std::numeric_limits<int>::max())
    throw EssentiaException("PitchContourSegmentation: minimum pitch duration exceeds the frame index range");
  const Real ratio = _hopSizeFeat / _hopSize;
  if (!std::isfinite(ratio) || ratio <= 0)
    throw EssentiaException("PitchContourSegmentation: invalid RMS to pitch hop ratio");
  return {static_cast<int>(minimumFrames), _pitchDistanceThreshold, _rmsThreshold, ratio};
}

namespace {
int storedPitchIndex(int index, std::size_t size) {
  // Source stores island indices in Real before converting back to integer.
  const double stored = static_cast<Real>(index);
  if (stored >= static_cast<double>(size) || stored > std::numeric_limits<int>::max())
    throw EssentiaException("PitchContourSegmentation: rounded island index is outside the pitch contour");
  return static_cast<int>(stored);
}

void clearPitchAt(vector<Real>& pitch, int first, int offset) {
  const double index = Real(first) + Real(offset);
  if (index >= static_cast<double>(pitch.size()))
    throw EssentiaException("PitchContourSegmentation: rounded split index is outside the pitch contour");
  pitch[static_cast<std::size_t>(index)] = 0;
}

// Source stored the interval bounds in Real and compared the integer cursor to
// them in Real, including any following index rounded to the same endpoint.
constexpr bool sourceFrameInIsland(std::size_t frame, int last) {
  return Real(frame) <= Real(last);
}

constexpr bool sourceLongIsland(int first, int last, int minimumFrames) {
  return Real(last) - Real(first) > Real(2LL * minimumFrames);
}

constexpr Real sourceMeanEnd(int last) {
  return Real(last) - Real(1);
}

constexpr int firstRoundedFrame = 1 << std::numeric_limits<Real>::digits;
static_assert(sourceFrameInIsland(firstRoundedFrame + 1, firstRoundedFrame));
static_assert(!sourceFrameInIsland(firstRoundedFrame + 2, firstRoundedFrame));
static_assert(!sourceLongIsland(1, firstRoundedFrame + 2, firstRoundedFrame / 2));
static_assert(sourceMeanEnd(firstRoundedFrame + 4) == Real(firstRoundedFrame + 4));
static_assert(sourceMeanEnd(0) == -1);

int noteMeanEnd(int last, std::size_t pitchSize) {
  const double end = sourceMeanEnd(last);
  if (end < -1 || end > static_cast<double>(pitchSize) || end > std::numeric_limits<int>::max())
    throw EssentiaException("PitchContourSegmentation: rounded note mean is outside the pitch contour");
  return static_cast<int>(end);
}

void matchIslandBoundaries(std::size_t starts, std::size_t ends) {
  // Source pairs one end per start. Negative pitch markers can leave extra ends.
  if (ends < starts)
    throw EssentiaException("PitchContourSegmentation: unmatched voiced island boundaries");
}
}

namespace {
struct PitchBoundaries { vector<int> starts, ends; };

PitchBoundaries pitchBoundaries(const vector<Real>& pitch) {
  PitchBoundaries result;
  if (pitch.front() > 0) result.starts.push_back(0);
  const int last = static_cast<int>(pitch.size()) - 1;
  for (int i = 0; i < last; ++i) {
    if (pitch[i + 1] > 0 && pitch[i] == 0) result.starts.push_back(i + 1);
    if (pitch[i + 1] == 0 && pitch[i] > 0) result.ends.push_back(i);
  }
  if (result.ends.size() < result.starts.size()) result.ends.push_back(last);
  matchIslandBoundaries(result.starts.size(), result.ends.size());
  return result;
}
}

vector<PitchContourSegmentation::Island> PitchContourSegmentation::voicedIslands(const vector<Real>& pitch) {
  if (pitch.empty()) return {};
  const auto boundaries = pitchBoundaries(pitch);
  vector<Island> islands;
  for (std::size_t i = 0; i < boundaries.starts.size(); ++i) {
    const auto first = storedPitchIndex(boundaries.starts[i], pitch.size());
    const auto last = storedPitchIndex(boundaries.ends[i], pitch.size());
    // A reversed source pair skips both split passes and retains its output timing.
    islands.push_back({first, last});
  }
  return islands;
}

vector<Real> PitchContourSegmentation::prepareRms(const vector<Real>& signal) const {
  auto frameCutter = std::unique_ptr<Algorithm>(AlgorithmFactory::create("FrameCutter",
      "frameSize", _frameSizeFeat, "hopSize", _hopSizeFeat));
  auto rms = std::unique_ptr<Algorithm>(AlgorithmFactory::create("RMS"));
  vector<Real> frame, values;
  Real level;
  frameCutter->input("signal").set(signal);
  frameCutter->output("frame").set(frame);
  rms->input("array").set(frame);
  rms->output("rms").set(level);
  for (;;) {
    frameCutter->compute();
    if (frame.empty()) break;
    rms->compute();
    values.push_back(level);
  }
  return values;
}

bool PitchContourSegmentation::longIsland(Island island, int minimumFrames) {
  return sourceLongIsland(island.first, island.last, minimumFrames);
}

vector<Real> PitchContourSegmentation::centsInIsland(const vector<Real>& pitch, Island island) const {
  vector<Real> cents;
  for (auto frame = static_cast<std::size_t>(island.first); sourceFrameInIsland(frame, island.last); ++frame) {
    if (frame >= pitch.size())
      throw EssentiaException("PitchContourSegmentation: rounded voiced island extends outside the pitch contour");
    cents.push_back(1200 * log2(pitch[frame] / _tuningFreq));
  }
  return cents;
}

void PitchContourSegmentation::splitPitchIsland(vector<Real>& pitch, Island island, Settings settings) const {
  if (!longIsland(island, settings.minimumFrames)) return;
  const auto cents = centsInIsland(pitch, island);
  int first = 0;
  int frame = settings.minimumFrames + 1;
  Real average = mean(cents, first, settings.minimumFrames);
  while (frame < static_cast<int>(cents.size()) - settings.minimumFrames) {
    if (abs(cents[frame] - average) < settings.pitchThreshold) {
      average = mean(cents, first, frame);
      ++frame;
    } else {
      if (!settings.minimumFrames) throw EssentiaException("PitchContourSegmentation: pitch split cannot advance");
      clearPitchAt(pitch, island.first, frame);
      first = frame;
      frame += settings.minimumFrames;
      average = mean(cents, first, frame);
    }
  }
}

vector<std::size_t> PitchContourSegmentation::rmsIndices(Island island, Real ratio, std::size_t size) {
  vector<std::size_t> indices;
  for (auto frame = static_cast<std::size_t>(island.first); sourceFrameInIsland(frame, island.last); ++frame) {
    const auto index = round(Real(frame) / ratio);
    if (!std::isfinite(index) || index < 0 || static_cast<double>(index) >= static_cast<double>(size))
      throw EssentiaException("PitchContourSegmentation: PCM RMS does not cover the voiced pitch interval");
    indices.push_back(static_cast<std::size_t>(index));
  }
  return indices;
}

vector<Real> PitchContourSegmentation::rmsInIsland(Island island, const vector<Real>& rms, Real ratio) {
  const auto indices = rmsIndices(island, ratio, rms.size());
  vector<Real> levels;
  levels.reserve(indices.size());
  for (const auto index : indices) levels.push_back(rms[index]);
  return levels;
}

void PitchContourSegmentation::splitRmsIsland(vector<Real>& pitch, Island island,
    const vector<Real>& rms, Settings settings) {
  if (!longIsland(island, settings.minimumFrames)) return;
  const auto levels = rmsInIsland(island, rms, settings.resampleFactor);
  const Real average = mean(levels, 0, static_cast<int>(levels.size()) - 1);
  const Real deviation = stddev(levels, average);
  int frame = settings.minimumFrames;
  while (frame < static_cast<int>(levels.size()) - settings.minimumFrames) {
    if ((levels[frame] - average) / deviation < settings.rmsThreshold) {
      if (!settings.minimumFrames) throw EssentiaException("PitchContourSegmentation: RMS split cannot advance");
      clearPitchAt(pitch, island.first, frame);
      frame += settings.minimumFrames;
    } else ++frame;
  }
}

void PitchContourSegmentation::emitNotes(const vector<Real>& pitch, const vector<Island>& islands) {
  auto& onset = _onset.get();
  auto& duration = _duration.get();
  auto& midi = _MIDIpitch.get();
  for (auto island : islands) {
    const Real frequency = mean(pitch, island.first, noteMeanEnd(island.last, pitch.size()));
    onset.push_back(Real(island.first) * Real(_hopSize) / Real(_sampleRate));
    const Real span = Real(island.last) - Real(island.first);
    duration.push_back(span * Real(_hopSize) / Real(_sampleRate));
    midi.push_back(round(12*log2(frequency/440) + 69));
  }
}

void PitchContourSegmentation::clearNotes() {
  _onset.get().clear();
  _duration.get().clear();
  _MIDIpitch.get().clear();
}

void PitchContourSegmentation::compute() {
  const auto& input = _pitch.get();
  const auto& signal = _signal.get();
  if (input.empty()) {
    clearNotes();
    return;
  }
  const auto settings = validateInputs(input, signal);
  auto pitch = input;
  const auto islands = voicedIslands(pitch);
  const auto rms = prepareRms(signal);
  for (auto island : islands) splitPitchIsland(pitch, island, settings);
  for (auto island : voicedIslands(pitch)) splitRmsIsland(pitch, island, rms, settings);
  emitNotes(pitch, voicedIslands(pitch));
}
