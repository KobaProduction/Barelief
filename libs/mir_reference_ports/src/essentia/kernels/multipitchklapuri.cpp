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

#include "multipitchklapuri.h"
#include "cent_bins.h"

using namespace std;

namespace mir_essentia_native {
namespace standard {

const char* MultiPitchKlapuri::name = "MultiPitchKlapuri";
const char* MultiPitchKlapuri::category = "Pitch";
const char* MultiPitchKlapuri::description = DOC("This algorithm estimates multiple pitch values corresponding to the melodic lines present in a polyphonic music signal (for example, string quartet, piano). This implementation is based on the algorithm in [1]: In each frame, a set of possible fundamental frequency candidates is extracted based on the principle of harmonic summation. In an optimization stage, the number of harmonic sources (polyphony) is estimated and the final set of fundamental frequencies determined. In contrast to the pich salience function proposed in [2], this implementation uses the pitch salience function described in [1]."
"\n"
"The output is a vector for each frame containing the estimated melody pitch values.\n"
"\n"
"References:\n"
"  [1] A. Klapuri, \"Multiple Fundamental Frequency Estimation by Summing Harmonic\n"
"  Amplitudes \", International Society for Music Information Retrieval Conference\n"
"  (2006).\n"
"  [2] J. Salamon and E. Gómez, \"Melody extraction from polyphonic music\n"
"  signals using pitch contour characteristics,\" IEEE Transactions on Audio,\n"
"  Speech, and Language Processing, vol. 20, no. 6, pp. 1759–1770, 2012.\n\n"
);

namespace {
constexpr const char* invalidCent = "MultiPitchKlapuri: unrepresentable frequency or cent index";
}

void MultiPitchKlapuri::configureCentSpectrum(Real maxFrequency) {
  if (!std::isfinite(_sampleRate) || !std::isfinite(_referenceFrequency) ||
      !std::isfinite(_binResolution) || !(maxFrequency > 0))
    throw EssentiaException("MultiPitchKlapuri: invalid spectral geometry");
  _numberHarmonicsMax = std::min(_numberHarmonics, checkedIntIndex(floor(_sampleRate / maxFrequency), invalidCent));
  _binsInSemitone = checkedIntIndex(floor(100.0 / _binResolution), invalidCent);
  _centToHertzBase = pow(2, _binResolution / 1200.0);
  _binsInOctave = checkedIntIndex(1200.0 / _binResolution, invalidCent);
  _referenceTerm = 0.5 - _binsInOctave * log2(_referenceFrequency);
  _numberBins = frequencyToCentBin(_sampleRate / 2);
  if (_numberBins < 0) throw EssentiaException("MultiPitchKlapuri: negative cent spectrum size");
  _centSpectrum.resize(_numberBins);
}

void MultiPitchKlapuri::configure() {

  _sampleRate                = parameter("sampleRate").toReal();
  _frameSize                 = parameter("frameSize").toInt();
  _hopSize                   = parameter("hopSize").toInt();
  _referenceFrequency        = parameter("referenceFrequency").toReal();
  _binResolution             = parameter("binResolution").toReal();
  _numberHarmonics           = parameter("numberHarmonics").toInt();

  Real magnitudeThreshold   = parameter("magnitudeThreshold").toReal();
  Real magnitudeCompression = parameter("magnitudeCompression").toReal();
  Real harmonicWeight       = parameter("harmonicWeight").toReal();
  Real minFrequency         = parameter("minFrequency").toReal();
  Real maxFrequency         = parameter("maxFrequency").toReal();

  configureCentSpectrum(maxFrequency);

  _spectralFrontend.configureMelodic(_sampleRate, _frameSize, _hopSize);
  _spectralWhitening->configure("sampleRate", _sampleRate);
  _salience.configure({_binResolution, _referenceFrequency, magnitudeThreshold, magnitudeCompression,
      _numberHarmonics, harmonicWeight, minFrequency, maxFrequency});
}

vector<Real> MultiPitchKlapuri::nearestBinWeights() const {
  vector<Real> nearestBinWeights(std::size_t(_binsInSemitone) + 1);
  for (std::size_t b = 0; b < nearestBinWeights.size(); ++b) {
    nearestBinWeights[b] = centBinWeight(b, _binsInSemitone);
  }
  return nearestBinWeights;
}

void MultiPitchKlapuri::fillCentSpectrum(const vector<Real>& frameSpectrum) {
  fill(_centSpectrum.begin(), _centSpectrum.end(), (Real) 0.0);
  for (int i=0; i<(int)frameSpectrum.size(); i++) {
    Real f = (Real(i) / Real(frameSpectrum.size())) * (_sampleRate/2);
    // DC (including underflowed frequency) precedes every positive cent bin.
    if (f == 0) continue;
    int k = frequencyToCentBin(f);
    if (k>0 && k<_numberBins) {
      _centSpectrum[k] += frameSpectrum[i];
    }
  }
}

int MultiPitchKlapuri::strongestHarmonicBin(Real frequency) {
  const auto [first, last] = centBinInterval(frequencyToCentBin(frequency), _binsInSemitone, _numberBins);
  if (first > last) throw EssentiaException("trying to get argmax of empty array");
  const auto begin = _centSpectrum.begin();
  const auto maximum = std::max_element(begin + first, begin + last + 1);
  // Retain the source's -1 shift for every representable bin. If the first
  // cent bin itself wins, use it instead of emitting the invalid index -1.
  return std::max(0, static_cast<int>(maximum - begin) - 1);
}

vector<vector<int>> MultiPitchKlapuri::harmonicPeaks(const vector<Real>& frameSalienceBins) {
  vector<vector<int> > kPeaks;
  for (int i=0; i<(int)frameSalienceBins.size(); i++) {
    vector<int> k;
    Real f = _referenceFrequency * pow(_centToHertzBase, frameSalienceBins[i]);
    for (int m=0; m<_numberHarmonicsMax; m++) {
      k.push_back(strongestHarmonicBin(f*(m+1)));
    }
    kPeaks.push_back(k);
  }
  return kPeaks;
}

vector<vector<Real>> MultiPitchKlapuri::candidateSpectra(const vector<vector<int>>& kPeaks, const vector<Real>& nearestBinWeights) {
  vector<vector<Real> > Z;
  for (int i=0; i<(int)kPeaks.size(); i++) {
    vector<Real> z(_numberBins, 0.);
    for (int h=0; h<_numberHarmonicsMax; h++) {
      int hBin = kPeaks[i][h];
      const auto [first, last] = centBinInterval(hBin, _binsInSemitone, _numberBins);
      for (int b = first; b <= last; ++b) {
        z[b] += nearestBinWeights[abs(b-hBin)] * getWeight(hBin, h) * 0.25; // 0.25 is cancellation parameter
      }
    }
    Z.push_back(z);
  }
  return Z;
}

vector<vector<Real>> MultiPitchKlapuri::inhibitionMatrix(const vector<vector<int>>& kPeaks,const vector<vector<Real>>& Z) {
  int numCandidates = kPeaks.size();
  vector<vector<Real> > inhibition;

  for (int i=0; i<numCandidates; i++) {
    vector<Real> inh(numCandidates, 0.);
    for (int j=0; j<numCandidates; j++) {
      for (int m=0; m<_numberHarmonicsMax; m++) {
        inh[j] += getWeight(kPeaks[i][m], m) * _centSpectrum[kPeaks[i][m]] * Z[j][kPeaks[i][m]];
      }
    }
    inhibition.push_back(inh);
  }
  return inhibition;
}

static vector<vector<Real>> goodnessMatrix(const vector<Real>& frameSalienceValues,const vector<vector<Real>>& inhibition) {
  int numCandidates = inhibition.size();
  vector<vector<Real> > G;
  for (int i=0; i<numCandidates; i++) {
    vector<Real> g;
    for (int j=0; j<numCandidates; j++) {
      if(i==j) {
        g.push_back(0.0);
      } else {
        Real g_val = frameSalienceValues[i] + frameSalienceValues[j] - (inhibition[i][j] + inhibition[j][i]);
        g.push_back(g_val);
      }
    }
    G.push_back(g);
  }
  return G;
}

static std::pair<int,int> strongestPair(const vector<vector<Real>>& G) {
  int numCandidates = G.size();
  Real maxVal=-1;
  int maxInd_i=0;
  int maxInd_j=0;
  for (int i=0; i < numCandidates; i++) {
    for (int j=0; j < numCandidates; j++) {
      if (G[i][j] > maxVal) {
        maxVal = G[i][j];
        maxInd_i = i;
        maxInd_j = j;
      }
    }
  }
  return {maxInd_i,maxInd_j};
}

static void collectStrongestPairs(vector<vector<Real>>& G,vector<vector<int>>& selCandInd,vector<Real>& selCandVal) {
  int numCandidates = G.size();
  for (int I=0; I < numCandidates; I++) {
    vector<int> localInd;
    const auto [maxInd_i,maxInd_j]=strongestPair(G);
    localInd.push_back(maxInd_i);
    localInd.push_back(maxInd_j);
    selCandInd.push_back(localInd);
    selCandVal.push_back(G[maxInd_i][maxInd_j]);
    G[maxInd_i][maxInd_j] =- 1;
  }
}

static void refineGoodness(vector<vector<Real>>& G,const vector<Real>& frameSalienceValues,
    const vector<vector<int>>& selCandInd,const vector<vector<Real>>& inhibition) {
  int numCandidates = inhibition.size();
  for (int i=0; i<numCandidates; i++) {
    for (int j=0; j<numCandidates; j++) {
      G[i][j] += frameSalienceValues[j];
      for (int ii=0; ii<(int)selCandInd[i].size(); ii++) {
        G[i][j] -= (inhibition[selCandInd[i][ii]][j] + inhibition[j][selCandInd[i][ii]]);
      }
    }
  }
}

vector<Real> MultiPitchKlapuri::selectionFrequencies(const vector<int>& finalSelection,const vector<Real>& frameSalienceBins) {
  vector<Real> localF0;
  for (int i=0; i<(int)finalSelection.size(); i++) {
    Real freq = _referenceFrequency * pow(_centToHertzBase, frameSalienceBins[finalSelection[i]]);
    localF0.push_back(freq);
  }
  return localF0;
}

vector<int> MultiPitchKlapuri::selectPolyphony(const vector<Real>& frameSalienceValues,const vector<vector<Real>>& inhibition) {
  int p = 1;
  Real gamma = 0.73;
  Real S = frameSalienceValues[argmax(frameSalienceValues)] / pow(p,gamma);
  vector<int> finalSelection{argmax(frameSalienceValues)};
  auto G=goodnessMatrix(frameSalienceValues,inhibition);
  vector<vector<int>> selCandInd;
  vector<Real> selCandVal;
  while (true) {
    collectStrongestPairs(G,selCandInd,selCandVal);
    p++;
    Real Snew = selCandVal[argmax(selCandVal)] / pow(p,gamma);
    if (!(Snew > S)) return finalSelection;
    finalSelection.assign(selCandInd[0].begin(),selCandInd[0].end());
    refineGoodness(G,frameSalienceValues,selCandInd,inhibition);
    S = Snew;
  }
}

vector<Real> MultiPitchKlapuri::estimateFrame(const vector<Real>& spectrum, const SaliencePeakStages::Frame& salience, const vector<Real>& nearestWeights) {
  fillCentSpectrum(spectrum);
  const auto harmonics=harmonicPeaks(salience.bins);
  const auto candidates=candidateSpectra(harmonics,nearestWeights);
  const auto inhibition=inhibitionMatrix(harmonics,candidates);
  const auto selection=selectPolyphony(salience.values,inhibition);
  return selectionFrequencies(selection,salience.bins);
}

void MultiPitchKlapuri::bindSpectralStages(const vector<Real>& signal,SpectralPeakFrontend::Frame& spectrum,
                                           SaliencePeakStages::Frame& salience,vector<Real>& white) {
  _spectralFrontend.bind(signal, spectrum);
  SpectralPeakFrontend::bindWhitening(*_spectralWhitening, spectrum, white);
  _salience.bind(spectrum, salience);
}

void MultiPitchKlapuri::compute() {
  const auto& signal = _signal.get();
  auto& pitch = _pitch.get();
  if (signal.empty()) {
    pitch.clear();
    return;
  }

  SpectralPeakFrontend::Frame spectrum;
  SaliencePeakStages::Frame salience;
  vector<Real> white;
  bindSpectralStages(signal,spectrum,salience,white);
  const auto nearestWeights=nearestBinWeights();

  while (_spectralFrontend.next(spectrum)) {
    _spectralWhitening->compute();
    _salience.compute();
    if (salience.bins.empty()) continue;
    pitch.push_back(estimateFrame(spectrum.spectrum,salience,nearestWeights));
  }
}

int MultiPitchKlapuri::frequencyToCentBin(Real frequency) {
  // +0.5 term is used instead of +1 (as in [1]) to center 0th bin to 55Hz
  // formula: floor(1200 * log2(frequency / _referenceFrequency) / _binResolution + 0.5)
  //  --> 1200 * (log2(frequency) - log2(_referenceFrequency)) / _binResolution + 0.5
  //  --> 1200 * log2(frequency) / _binResolution + (0.5 - 1200 * log2(_referenceFrequency) / _binResolution)
  return frequencyCentBin(frequency, _binsInOctave, _referenceTerm, invalidCent);
}

Real MultiPitchKlapuri::getWeight(int centBin, int harmonicNumber) {
  Real f = _referenceFrequency * pow(_centToHertzBase, centBin);
  Real alpha = 27.0;
  Real beta = 320.0;
  Real w = (f+alpha) / (harmonicNumber*f+beta);
  return w;
}
  
} // namespace standard
} // namespace mir_essentia_native
