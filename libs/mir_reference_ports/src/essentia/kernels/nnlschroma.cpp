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

#include "nnlschroma.h"
#include "essentiamath.h"
#include <dsp_kernels/convolution.h>
#include <dsp_kernels/window_math.h>
#include <array>
#include "log_spectrum_projection.h"

using namespace std;
using namespace mir_essentia_native;
using namespace standard;

const char* NNLSChroma::name = "NNLSChroma";
const char* NNLSChroma::category = "Tonal";
const char* NNLSChroma::description = DOC("This algorithm extracts treble and bass chromagrams from a sequence of log-frequency spectrum frames.\n"
"On this representation, two processing steps are performed:\n"
"  -tuning, after which each centre bin (i.e. bin 2, 5, 8, ...) corresponds to a semitone, even if the tuning of the piece deviates from 440 Hz standard pitch.\n"
"  -running standardisation: subtraction of the running mean, division by the running standard deviation. This has a spectral whitening effect.\n"
"This code is ported from NNLS Chroma [1, 2]. To achieve similar results follow this processing chain:\n"
"frame slicing with sample rate = 44100, frame size = 16384, hop size = 2048 -> Windowing with Hann and no normalization -> Spectrum -> LogSpectrum.\n"
"\n"
"References:\n"
"  [1] Mauch, M., & Dixon, S. (2010, August). Approximate Note Transcription\n"
"  for the Improved Identification of Difficult Chords. In ISMIR (pp. 135-140).\n"
"  [2] Chordino and NNLS Chroma,\n"
"  http://www.isophonics.net/nnls-chroma");

const int nBPS = 3; // bins per semitone
const int nOctave = 7;
const int nNote = nOctave * 12 * nBPS + 2 * (nBPS/2+1); // a core over all octaves, plus some overlap at top and bottom

static const Real basswindow[] = {
    0.001769, 0.015848, 0.043608, 0.084265, 0.136670, 0.199341, 0.270509,
    0.348162, 0.430105, 0.514023, 0.597545, 0.678311, 0.754038, 0.822586,
    0.882019, 0.930656, 0.967124, 0.990393, 0.999803, 0.995091, 0.976388,
    0.944223, 0.899505, 0.843498, 0.777785, 0.704222, 0.624888, 0.542025,
    0.457975, 0.375112, 0.295778, 0.222215, 0.156502, 0.100495, 0.055777,
    0.023612, 0.004909, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000,
    0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000,
    0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000,
    0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000,
    0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000,
    0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000,
    0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000};
static const Real treblewindow[] = {
    0.000350, 0.003144, 0.008717, 0.017037, 0.028058, 0.041719, 0.057942,
    0.076638, 0.097701, 0.121014, 0.146447, 0.173856, 0.203090, 0.233984,
    0.266366, 0.300054, 0.334860, 0.370590, 0.407044, 0.444018, 0.481304,
    0.518696, 0.555982, 0.592956, 0.629410, 0.665140, 0.699946, 0.733634,
    0.766016, 0.796910, 0.826144, 0.853553, 0.878986, 0.902299, 0.923362,
    0.942058, 0.958281, 0.971942, 0.982963, 0.991283, 0.996856, 0.999650,
    0.999650, 0.996856, 0.991283, 0.982963, 0.971942, 0.958281, 0.942058,
    0.923362, 0.902299, 0.878986, 0.853553, 0.826144, 0.796910, 0.766016,
    0.733634, 0.699946, 0.665140, 0.629410, 0.592956, 0.555982, 0.518696,
    0.481304, 0.444018, 0.407044, 0.370590, 0.334860, 0.300054, 0.266366,
    0.233984, 0.203090, 0.173856, 0.146447, 0.121014, 0.097701, 0.076638,
    0.057942, 0.041719, 0.028058, 0.017037, 0.008717, 0.003144, 0.000350};

namespace {
constexpr int semitoneCount = 12 * nOctave;
constexpr int firstNoteBin = nBPS / 2 + 2;
constexpr int lastNoteBin = nNote - nBPS / 2;
constexpr int solverWorkspace = semitoneCount + 1000;

void validateSpectrogram(const vector<vector<Real>>& frames) {
  if (frames.size() <= 1) throw EssentiaException("NNLSChroma: input vector is empty");
  for (const auto& frame : frames)
    if (frame.size() != nNote)
      throw EssentiaException("NNLSChroma: log spectrum size should be 256 but it is ", frame.size(), ".");
}

Real chromaNorm(const vector<Real>& chroma, int mode) {
  if (mode == 1) return *std::max_element(chroma.begin(), chroma.end());
  Real norm = 0.f;
  if (mode == 2) {
    for (Real value : chroma) norm += value;
  } else if (mode == 3) {
    for (Real value : chroma) norm += pow(value, 2);
    norm = sqrt(norm);
  }
  return norm;
}

void normalizeChroma(vector<Real>& chroma, int mode) {
  const Real norm = chromaNorm(chroma, mode);
  if (norm > 0)
    for (auto& value : chroma) value /= norm;
}
}

void NNLSChroma::prepareTuning() {
  _sinvalues.resize(nBPS);
  _cosvalues.resize(nBPS);
  for (int i = 0; i < nBPS; ++i) {
    _sinvalues[i] = sin(2 * M_PI * (i * 1.0 / nBPS));
    _cosvalues[i] = cos(2 * M_PI * (i * 1.0 / nBPS));
  }
  prepareWhiteningWindow();
}

void NNLSChroma::prepareWhiteningWindow() {
  constexpr int length = nBPS * 6 + 1;
  constexpr std::array coefficients{0.54, -0.46};
  std::array<double, length> window;
  if (!dsp_kernels::cosine_sum_window(window, coefficients, double(length - 1)))
    throw EssentiaException("NNLSChroma: unsupported whitening window");
  Real sum = 0.f;
  for (const auto value : window) sum += value;
  _hw.resize(length);
  for (int i = 0; i < length; ++i) _hw[i] = static_cast<Real>(window[i]) / sum;
}

void NNLSChroma::configure() {
  _frameSize = parameter("frameSize").toInt();
  _sampleRate = parameter("sampleRate").toReal();
  _whitening = parameter("spectralWhitening").toReal();
  _spectralShape = parameter("spectralShape").toReal();
  _useNNLS = parameter("useNNLS").toBool();
  _tuningMode = parameter("tuningMode").toString() == "local";
  const auto normalization = parameter("chromaNormalization").toString();
  _doNormalizeChroma = normalization == "maximum" ? 1 : normalization == "L1" ? 2 : normalization == "L2" ? 3 : 0;
  prepareTuning();

  // Both pinned generator helpers write into copies of their destinations.
  // The configured source therefore has no sparse kernel and a zero dictionary.
  _kernelValue.clear();
  _kernelFftIndex.clear();
  _kernelNoteIndex.clear();
  _dict.assign(nNote * semitoneCount, 0.f);
}

void NNLSChroma::reset() { configure(); }

NNLSChroma::TuningShift NNLSChroma::tuningShift(Real bins) {
  const double whole = floor(bins);
  // Tune inner bins [2, nNote-4] using floor shift and one following bin.
  if (!std::isfinite(whole) || whole < -2 || whole > 2)
    throw EssentiaException("NNLSChroma: tuning shift exceeds the log spectrum");
  const auto integer = static_cast<int>(whole);
  return {integer, bins - integer};
}

Real NNLSChroma::meanTuningOffset(const vector<Real>& mean) const {
  Real real = 0.f, imag = 0.f;
  for (int i = 0; i < nBPS; ++i) {
    real += mean[i] * _cosvalues[i];
    imag += mean[i] * _sinvalues[i];
  }
  return atan2(imag, real) / (2 * M_PI);
}

vector<NNLSChroma::TuningShift> NNLSChroma::tuningShifts(const vector<Real>& mean, const vector<Real>& local,
                                                         std::size_t frames) const {
  if (mean.size() < nBPS) throw EssentiaException("NNLSChroma: mean tuning needs three bins");
  if (_tuningMode && local.size() < frames) throw EssentiaException("NNLSChroma: local tuning is shorter than the spectrogram");
  const Real tuning = meanTuningOffset(mean);
  vector<TuningShift> shifts(frames, tuningShift(tuning * 3));
  if (_tuningMode)
    for (std::size_t i = 0; i < frames; ++i) shifts[i] = tuningShift(local[i] * 3.f);
  return shifts;
}

vector<Real> NNLSChroma::tuneFrame(const vector<Real>& input, TuningShift shift) {
  vector<Real> tuned(nNote, 0.f);
  for (int bin = 2; bin < nNote - 3; ++bin)
    tuned[bin] = input[bin + shift.whole] * (1 - shift.fraction) +
                 input[bin + shift.whole + 1] * shift.fraction;
  return tuned;
}

vector<Real> NNLSChroma::whitenFrame(vector<Real> tuned) {
  const auto mean = SpecialConvolution(tuned, _hw);
  vector<Real> variance(nNote);
  for (int bin = 0; bin < nNote; ++bin)
    variance[bin] = (tuned[bin] - mean[bin]) * (tuned[bin] - mean[bin]);
  const auto smoothedVariance = SpecialConvolution(std::move(variance), _hw);
  for (int bin = 0; bin < nNote; ++bin) {
    const Real deviation = sqrt(smoothedVariance[bin]);
    if (deviation > 0)
      tuned[bin] = (tuned[bin] - mean[bin]) > 0 ? (tuned[bin] - mean[bin]) / pow(deviation, _whitening) : 0;
    if (tuned[bin] < 0) throw EssentiaException("ERROR: negative value in log-frequency spectrum");
  }
  return tuned;
}

void NNLSChroma::ChromaFrame::addNote(int note, Real value) {
  semitones[note] = value;
  treble[note % 12] += value * treblewindow[note];
  bass[note % 12] += value * basswindow[note];
}

void NNLSChroma::mapNotes(const vector<Real>& tuned, ChromaFrame& result) {
  int note = 0;
  for (int bin = firstNoteBin; bin < lastNoteBin; bin += nBPS) {
    Real value = 0.f;
    for (int i = -nBPS / 2; i < nBPS / 2 + 1; ++i)
      value += tuned[bin + i] * (1 - abs(i * 1.0 / (nBPS / 2 + 1)));
    result.addNote(note++, value);
  }
}

namespace {
vector<int> significantNotes(const vector<Real>& tuned) {
  vector<int> notes;
  int note = 0;
  for (int bin = firstNoteBin; bin < lastNoteBin; bin += nBPS, ++note) {
    Real sum = 0.f;
    for (int i = -nBPS / 2; i < nBPS / 2 + 1; ++i) sum += tuned[bin + i];
    if (sum > 0.f) notes.push_back(note);
  }
  return notes;
}

vector<Real> relevantDictionary(const vector<Real>& dictionary, const vector<int>& notes) {
  vector<Real> relevant(nNote * notes.size());
  for (std::size_t i = 0; i < notes.size(); ++i)
    for (int bin = 0; bin < nNote; ++bin) relevant[i * nNote + bin] = 1.0 * dictionary[notes[i] * nNote + bin];
  return relevant;
}

std::array<Real, solverWorkspace> solveDictionary(vector<Real>& dictionary, vector<Real>& target, int notes) {
  std::array<Real, solverWorkspace> x{}, w, z;
  std::array<int, solverWorkspace> index;
  std::fill(x.begin() + 1, x.end(), Real(1));
  Real norm;
  int mode;
  nnls(dictionary.data(), nNote, nNote, notes, target.data(), x.data(), &norm, w.data(), z.data(), index.data(), &mode);
  return x;
}
}

void NNLSChroma::solveNotes(const vector<Real>& tuned, ChromaFrame& result) const {
  const auto notes = significantNotes(tuned);
  auto dictionary = relevantDictionary(_dict, notes);
  auto target = tuned;
  const auto x = solveDictionary(dictionary, target, static_cast<int>(notes.size()));
  for (std::size_t i = 0; i < notes.size(); ++i) result.addNote(notes[i], x[i]);
}

NNLSChroma::ChromaFrame NNLSChroma::chromaFrame(const vector<Real>& tuned) const {
  ChromaFrame frame;
  frame.semitones.assign(semitoneCount, 0.f);
  if (std::none_of(tuned.begin(), tuned.end(), [](Real value) { return value > 0; })) return frame;
  if (_useNNLS) solveNotes(tuned, frame);
  else mapNotes(tuned, frame);
  normalizeChroma(frame.treble, _doNormalizeChroma);
  normalizeChroma(frame.bass, _doNormalizeChroma);
  return frame;
}

void NNLSChroma::compute() {
  const auto& spectrum = _logSpectrum.get();
  validateSpectrogram(spectrum);
  const auto shifts = tuningShifts(_meanTuning.get(), _localTuning.get(), spectrum.size());
  vector<vector<Real>> tuned, semitones, bass, treble;
  for (std::size_t i = 0; i < spectrum.size(); ++i) {
    tuned.push_back(whitenFrame(tuneFrame(spectrum[i], shifts[i])));
    auto result = chromaFrame(tuned.back());
    semitones.push_back(std::move(result.semitones));
    bass.push_back(std::move(result.bass));
    treble.push_back(std::move(result.treble));
  }
  _tunedLogfreqSpectrum.get() = std::move(tuned);
  _semitoneSpectrum.get() = std::move(semitones);
  _bassChromagram.get() = std::move(bass);
  _chromagram.get() = std::move(treble);
}


/** Special Convolution
    Special convolution is as long as the convolvee, i.e. the first argument. 
	  In the "valid" core part of the convolution it contains the usual convolution 
  	values, but the parts at the beginning (ending) that would normally be 
  	calculated using zero padding simply have the same values as the first 
  	(last) valid convolution bin.
**/
vector<Real> NNLSChroma::SpecialConvolution(vector<Real> input, vector<Real> kernel) {
  const auto half = kernel.size() / 2;
  if (kernel.empty() || kernel.size() % 2 == 0 || input.size() > nNote ||
      (half && input.size() <= half))
    throw EssentiaException("NNLSChroma: unsupported whitening convolution geometry");
  vector<Real> result(nNote, 0.f);
  if (input.size() < kernel.size()) return result;
  for (std::size_t i = 0; i < input.size(); ++i) {
    const auto centered = std::clamp(i, half, input.size() - half - 1);
    result[i] = dsp_kernels::zero_padded_convolution_sample<Real>(
        std::span<const Real>(input), std::span<const Real>(kernel), std::ptrdiff_t(centered + half));
  }
  return result;
}


/**
  Calculates a matrix that can be used to linearly map from the magnitude spectrum to a pitch-scale spectrum.
  return this always returns true, which is a bit stupid, really. The main purpose of the function is to change the values in the "matrix" pointed to by *outmatrix
*/
bool NNLSChroma::logFreqMatrix(Real rate, int frames, vector<Real> outmatrix) {
  log_spectrum::projectLogFrequencies(rate, frames, nBPS, nOctave, outmatrix);
  return true;
}

Real NNLSChroma::cospuls(Real x, Real center, Real width) {
  return log_spectrum::cosinePulse(x, center, width);
}

Real NNLSChroma::pitchCospuls(Real x, Real center, int binsPerOctave) {
  return log_spectrum::pitchPulse(x, center, binsPerOctave);
}

namespace {
void addDictionaryHarmonic(std::span<Real> column, int semitone, int harmonic, Real shape) {
  const Real center = ((semitone + 1) * nBPS + 1) + nBPS * 12 * mir_essentia_native::log2(harmonic);
  const Real amplitude = pow(shape, Real(harmonic - 1));
  for (int note = 0; note < nNote; ++note) {
    if (abs(note + 1.0 - center) < 2)
      column[note] += log_spectrum::cosinePulse(note + 1.0, center, nBPS + 0.0) * amplitude;
  }
}
}

void NNLSChroma::dictionaryMatrix(vector<Real> dictionary, Real shape) {
  if (dictionary.size() < std::size_t(nNote * semitoneCount))
    throw EssentiaException("NNLSChroma: dictionary storage is too short");
  for (int semitone = 0; semitone < semitoneCount; ++semitone) {
    auto column = std::span(dictionary).subspan(semitone * nNote, nNote);
    for (int harmonic = 1; harmonic <= 20; ++harmonic)
      addDictionaryHarmonic(column, semitone, harmonic, shape);
  }
}
