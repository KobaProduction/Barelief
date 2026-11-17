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

#include "pitchyinprobabilitieshmm.h"
#include "essentiamath.h"
#include <cstdint>

using namespace std;
using namespace mir_essentia_native;
using namespace standard;


const char* PitchYinProbabilitiesHMM::name = "PitchYinProbabilitiesHMM";
const char* PitchYinProbabilitiesHMM::category = "Pitch";
const char* PitchYinProbabilitiesHMM::description = DOC("This algorithm estimates the smoothed fundamental frequency given the pitch candidates and probabilities using hidden Markov models. It is a part of the implementation of the probabilistic Yin algorithm [1].\n"
"\n"
"An exception is thrown if an empty signal is provided.\n"
"\n"
"References:\n"
"  [1] M. Mauch and S. Dixon, \"pYIN: A Fundamental Frequency Estimator\n"
"  Using Probabilistic Threshold Distributions,\" in Proceedings of the\n"
"  IEEE International Conference on Acoustics, Speech, and Signal Processing\n"
"  (ICASSP 2014)Project Report, 2004");


namespace {
void validateHmmGeometry(int bins) {
  constexpr auto limit = std::numeric_limits<int>::max();
  if (bins <= 0 || bins > (limit-1) / 138)
    throw EssentiaException("PitchYinProbabilitiesHMM: frequency bin count exceeds the source index range");
  const std::int64_t pitches = std::int64_t(69) * bins;
  const std::int64_t radius = (5 * (bins / 2) + 1) / 2;
  const auto pairs = pitches * (2 * radius + 1) - radius * (radius + 1);
  if (pairs > limit / 4)
    throw EssentiaException("PitchYinProbabilitiesHMM: transition count exceeds the source index range");
}

void validateHmmObservations(const vector<vector<Real>>& candidates, const vector<vector<Real>>& probabilities) {
  if (candidates.empty() || probabilities.empty())
    throw EssentiaException("PitchYin: Cannot compute pitch detection on empty inputs.");
  const auto limit = static_cast<size_t>(std::numeric_limits<int>::max());
  if (candidates.size() > limit || probabilities.size() < candidates.size())
    throw EssentiaException("PitchYinProbabilitiesHMM: incompatible candidate and probability frame counts");
  for (size_t frame = 0; frame < candidates.size(); ++frame)
    if (candidates[frame].size() > limit || probabilities[frame].size() < candidates[frame].size())
      throw EssentiaException("PitchYinProbabilitiesHMM: probabilities do not cover the candidate frame");
}
}

void PitchYinProbabilitiesHMM::configureFrequencyBins() {
  _transitionWidth = 5 * (_numberBinsPerSemitone / 2) + 1;
  _nPitch = 69 * _numberBinsPerSemitone;
  _freqs = vector<Real>(2 * _nPitch);
  for (int iPitch=0; iPitch<_nPitch; ++iPitch) {
    _freqs[iPitch] = _minFrequency * pow(2, iPitch * 1.0 / (12 * _numberBinsPerSemitone));
    _freqs[iPitch+_nPitch] = -_freqs[iPitch];
  }
}
vector<Real> PitchYinProbabilitiesHMM::transitionWeights(int pitch, int begin, int end, Real& sum) const {
  int theoreticalMin = static_cast<int>(pitch) - static_cast<int>(_transitionWidth / 2);
  vector<Real> weights;
  for (int i=begin; i<=end; ++i) {
    if (i <= pitch) weights.push_back(i - theoreticalMin + 1);
    else weights.push_back(pitch - theoreticalMin + 1 - (i-pitch));
    sum += weights[weights.size()-1];
  }
  return weights;
}
void PitchYinProbabilitiesHMM::appendPitchTransition(int pitch, int next, Real weight, Real sum) {
  _from.push_back(pitch);
  _to.push_back(next);
  _transProb.push_back(weight / sum * _selfTransition);
  _from.push_back(pitch);
  _to.push_back(next + _nPitch);
  _transProb.push_back(weight / sum * (1 - _selfTransition));
  _from.push_back(pitch + _nPitch);
  _to.push_back(next + _nPitch);
  _transProb.push_back(weight / sum * _selfTransition);
  _from.push_back(pitch + _nPitch);
  _to.push_back(next);
  _transProb.push_back(weight / sum * (1 - _selfTransition));
}
void PitchYinProbabilitiesHMM::configurePitchTransitions(int pitch) {
  int begin = pitch > _transitionWidth/2 ? pitch - _transitionWidth/2 : 0;
  int end = pitch < _nPitch - _transitionWidth/2 ? pitch + _transitionWidth/2 : _nPitch-1;
  Real sum = 0;
  vector<Real> weights = transitionWeights(pitch, begin, end, sum);
  for (int i=begin; i<=end; ++i)
    appendPitchTransition(pitch, i, weights[i-begin], sum);
}
void PitchYinProbabilitiesHMM::configure() {
  const auto bins = parameter("numberBinsPerSemitone").toInt();
  validateHmmGeometry(bins);
  _viterbi->configure();
  _minFrequency = parameter("minFrequency").toReal();
  _numberBinsPerSemitone = bins;
  _selfTransition = parameter("selfTransition").toReal();
  _yinTrust = parameter("yinTrust").toReal();
  configureFrequencyBins();
  _init.clear();
  _from.clear();
  _to.clear();
  _transProb.clear();
  // Keep the source's arithmetic grouping; this is not a probability redesign.
  _init = vector<Real>(2 * _nPitch, 1.0 / 2 * _nPitch);
  for (int pitch=0; pitch<_nPitch; ++pitch) configurePitchTransitions(pitch);
}
void PitchYinProbabilitiesHMM::binObservation(Real candidate, Real probability, vector<Real>& out, Real& sum) const {
  Real freq = 440. * pow(2, (candidate - 69)/12);
  if (freq <= _minFrequency) return;
  Real d = 0;
  Real oldd = 1000;
  for (int pitch=0; pitch<_nPitch; ++pitch) {
    d = abs(freq - _freqs[pitch]);
    if (oldd < d && pitch > 0) {
      out[pitch-1] = probability;
      sum += out[pitch-1];
      break;
    }
    oldd = d;
  }
}
const vector<Real> PitchYinProbabilitiesHMM::calculateObsProb(const vector<Real> candidates, const vector<Real> probabilities) {
  vector<Real> out = vector<Real>(2 * _nPitch + 1);
  Real probYinPitched = 0;
  for (int pair=0; pair<(int)candidates.size(); ++pair)
    binObservation(candidates[pair], probabilities[pair], out, probYinPitched);
  Real probReallyPitched = _yinTrust * probYinPitched;
  for (int pitch=0; pitch<_nPitch; ++pitch) {
    if (probYinPitched > 0) out[pitch] *= (probReallyPitched/probYinPitched);
    out[pitch+_nPitch] = (1 - probReallyPitched) / _nPitch;
  }
  return out;
}
void PitchYinProbabilitiesHMM::decodeObservations(const vector<vector<Real>>& observations, vector<int>& path) {
  _viterbi->input("observationProbabilities").set(observations);
  _viterbi->input("initialization").set(_init);
  _viterbi->input("fromIndex").set(_from);
  _viterbi->input("toIndex").set(_to);
  _viterbi->input("transitionProbabilities").set(_transProb);
  _viterbi->output("path").set(path);
  _viterbi->compute();
}
Real PitchYinProbabilitiesHMM::nearestCandidate(Real hmmFreq, const vector<Real>& candidates) const {
  Real bestFreq = 0;
  Real leastDist = 10000;
  if (hmmFreq > 0) {
    for (int pitch=0; pitch<(int)candidates.size(); ++pitch) {
      Real freq = 440. * pow(2, (candidates[pitch] - 69) / 12);
      Real dist = abs(hmmFreq - freq);
      if (dist < leastDist) {
        leastDist = dist;
        bestFreq = freq;
      }
    }
  } else bestFreq = hmmFreq;
  return bestFreq;
}
void PitchYinProbabilitiesHMM::projectPath(const vector<int>& path, const vector<vector<Real>>& candidates) {
  if (path.size() != candidates.size())
    throw EssentiaException("PitchYinProbabilitiesHMM: decoded frame count differs from the observations");
  for (const auto state : path)
    if (state < 0 || size_t(state) >= _freqs.size())
      throw EssentiaException("PitchYinProbabilitiesHMM: decoded state is outside the pitch bins");
  _tempPitch.resize(path.size());
  for (size_t frame = 0; frame < path.size(); ++frame)
    _tempPitch[frame] = nearestCandidate(_freqs[path[frame]], candidates[frame]);
}
void PitchYinProbabilitiesHMM::compute() {
  const vector<vector<Real>>& candidates = _pitchCandidates.get();
  const vector<vector<Real>>& probabilities = _probabilities.get();
  validateHmmObservations(candidates, probabilities);
  vector<Real>& pitch = _pitch.get();
  vector<vector<Real>> observations(candidates.size());
  for (int frame=0; frame<(int)candidates.size(); ++frame)
    observations[frame] = calculateObsProb(candidates[frame], probabilities[frame]);
  vector<int> path;
  decodeObservations(observations, path);
  projectPath(path, candidates);
  pitch = _tempPitch;
}
