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

#include "viterbi.h"
#include <dsp_kernels/sparse_markov.h>
#include <numeric>

using namespace std;
using namespace mir_essentia_native;
using namespace standard;

const char* Viterbi::name = "Viterbi";
const char* Viterbi::category = "Statistics";
const char* Viterbi::description = DOC("This algorithm estimates the most-likely path by Viterbi algorithm. It is used in PitchYinProbabilistiesHMM algorithm.\n"
"\n"
"This Viterbi algorithm returns the most likely path. The internal variable calculation uses double for a better precision.\n"
"\n"
"References:\n"
"  [1] M. Mauch and S. Dixon, \"pYIN: A Fundamental Frequency Estimator\n"
"  Using Probabilistic Threshold Distributions,\" in Proceedings of the\n"
"  IEEE International Conference on Acoustics, Speech, and Signal Processing\n"
"  (ICASSP 2014)Project Report, 2004");

namespace {
struct ViterbiInputs {
  const vector<vector<Real>>& observation;
  const vector<Real>& initial;
  const vector<int>& from;
  const vector<int>& to;
  const vector<Real>& transition;

  void validateGeometry() const {
    const auto states = initial.size();
    const auto frames = observation.size();
    const auto edges = transition.size();
    const auto limit = static_cast<size_t>(std::numeric_limits<int>::max());
    if (!states || !frames || !edges || states > limit || frames > limit || edges > limit)
      throw EssentiaException("Viterbi: invalid frame, state or transition count");
    if (from.size() < edges || to.size() < edges || frames > vector<int>().max_size() / states)
      throw EssentiaException("Viterbi: insufficient edge arrays or unrepresentable backtrace");
  }

  void validate() const {
    validateGeometry();
    const auto states = initial.size();
    const auto edges = transition.size();
    for (const auto& row : observation)
      if (row.size() < states) throw EssentiaException("Viterbi: observation row is shorter than the state count");
    for (size_t edge = 0; edge < edges; ++edge)
      validateEdge(edge, states);
  }

  void validateEdge(size_t edge, size_t states) const {
    if (from[edge] < 0 || to[edge] < 0 || size_t(from[edge]) >= states || size_t(to[edge]) >= states)
      throw EssentiaException("Viterbi: transition state is outside the model");
  }
};

struct IncomingEdges {
  vector<size_t> offsets;
  vector<size_t> order;

  explicit IncomingEdges(const ViterbiInputs& input)
      : offsets(input.initial.size() + 1), order(input.transition.size()) {
    for (size_t edge = 0; edge < order.size(); ++edge) ++offsets[input.to[edge] + 1];
    std::partial_sum(offsets.begin(), offsets.end(), offsets.begin());
    auto next = offsets;
    // Each destination sees exactly its original edge order, including duplicates.
    for (size_t edge = 0; edge < order.size(); ++edge) order[next[input.to[edge]]++] = edge;
  }
};

vector<double> initializeDelta(const ViterbiInputs& input) {
  vector<double> delta(input.initial.size());
  double sum = 0;
  for (size_t state = 0; state < delta.size(); ++state) {
    // The source first multiplies the two Real values, then widens.
    delta[state] = input.initial[state] * input.observation[0][state];
    sum += delta[state];
  }
  for (auto& value : delta) value /= sum;
  return delta;
}

void scaleDelta(vector<double>& delta, double sum, [[maybe_unused]] size_t frame) {
  if (sum > 0) {
    for (auto& value : delta) value /= sum;
    return;
  }
  E_WARNING("WARNING: Viterbi has been fed some zero probabilities, at least they become zero at frame " << frame << " in combination with the model.");
  std::fill(delta.begin(), delta.end(), 1.0 / delta.size());
}

void advanceDelta(const ViterbiInputs& input, const IncomingEdges& incoming, size_t frame,
    const vector<double>& previous, vector<double>& current, std::span<int> backlinks) {
  const auto candidate = [&](size_t position) {
    const auto edge = incoming.order[position];
    const auto from = input.from[edge];
    return dsp_kernels::ViterbiPredecessor<double,int>{previous[from] * double(input.transition[edge]), from};
  };
  double sum = 0;
  for (size_t state = 0; state < current.size(); ++state) {
    const auto best = dsp_kernels::viterbi_transition_max(incoming.offsets[state], incoming.offsets[state + 1],
        dsp_kernels::ViterbiPredecessor<double,int>{0,0}, candidate);
    backlinks[state] = best.index;
    current[state] = best.score * input.observation[frame][state];
    sum += current[state];
  }
  scaleDelta(current, sum, frame);
}

vector<int> backtrace(const vector<double>& lastDelta, std::span<const int> backlinks, size_t frames, int fallback) {
  const auto states = lastDelta.size();
  const auto candidate = [&](size_t state) {
    return dsp_kernels::ViterbiPredecessor<double,int>{lastDelta[state], static_cast<int>(state)};
  };
  const auto best = dsp_kernels::viterbi_transition_max(0, states,
      dsp_kernels::ViterbiPredecessor<double,int>{0,fallback}, candidate);
  vector<int> path(frames);
  path.back() = best.index;
  for (size_t frame = frames - 1; frame > 0; --frame) {
    const auto next = path[frame];
    if (next < 0 || size_t(next) >= states)
      throw EssentiaException("Viterbi: no valid state for backtrace");
    path[frame - 1] = backlinks[frame * states + next];
  }
  return path;
}
}

void Viterbi::compute() {
  const ViterbiInputs input{_observationProbabilities.get(), _initialization.get(), _fromIndex.get(),
                            _toIndex.get(), _transitionProbabilities.get()};
  input.validate();
  const auto states = input.initial.size();
  const auto frames = input.observation.size();
  const IncomingEdges incoming(input);
  auto previous = initializeDelta(input);
  vector<double> current(states);
  vector<int> backlinks(states * frames);
  for (size_t frame = 1; frame < frames; ++frame) {
    advanceDelta(input, incoming, frame, previous, current, std::span(backlinks).subspan(frame * states, states));
    previous.swap(current);
  }
  const int fallback = frames <= _tempPath.size() ? _tempPath[frames - 1] : 0;
  auto result = backtrace(previous, backlinks, frames, fallback);
  _path.get() = result;
  _tempPath = std::move(result);
}
