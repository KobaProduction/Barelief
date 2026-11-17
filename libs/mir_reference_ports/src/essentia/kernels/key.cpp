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

#include "key.h"
#include "essentiamath.h"

using namespace std;

namespace mir_essentia_native {
namespace standard {

const char* Key::name = "Key";
const char* Key::category = "Tonal";
const char* Key::description = DOC("This algorithm computes key estimate given a pitch class profile (HPCP). The algorithm was severely adapted and changed from the original implementation for readability and speed.\n"
"\n"
"Key will throw exceptions either when the input pcp size is not a positive multiple of 12 or if the key could not be found. Also if parameter \"scale\" is set to \"minor\" and the profile type is set to \"weichai\"\n"
"\n"
"  Abouth the Key Profiles:\n"
"  - 'Diatonic' - binary profile with diatonic notes of both modes. Could be useful for ambient music or diatonic music which is not strictly 'tonal functional'.\n"
"  - 'Tonic Triad' - just the notes of the major and minor chords. Exclusively for testing.\n"
"  - 'Krumhansl' - reference key profiles after cognitive experiments with users. They should work generally fine for pop music.\n"
"  - 'Temperley' - key profiles extracted from corpus analysis of euroclassical music. Therefore, they perform best on this repertoire (especially in minor).\n"
"  - 'Shaath' -  profiles based on Krumhansl's specifically tuned to popular and electronic music.\n"
"  - 'Noland' - profiles from Bach's 'Well Tempered Klavier'.\n" 
"  - 'edma' - automatic profiles extracted from corpus analysis of electronic dance music [3]. They normally perform better that Shaath's\n"
"  - 'edmm' - automatic profiles extracted from corpus analysis of electronic dance music and manually tweaked according to heuristic observation. It will report major modes (which are poorly represented in EDM) as minor, but improve performance otherwise [3].\n"
"  - 'braw' - profiles obtained by calculating the median profile for each mode from a subset of BeatPort dataset. There is an extra profile obtained from ambiguous tracks that are reported as minor [4]\n"
"  - 'bgate' - same as braw but zeroing the 4 less relevant elements of each profile [4]\n"
"\n"
"The standard mode of the algorithm estimates key/scale for a given HPCP vector.\n"
"\n"
"The streaming mode first accumulates a stream of HPCP vectors and computes its mean to provide the estimation. In this mode, the algorithm can apply a tuning correction, based on peaks in the bins of the accumulated HPCP distribution [3] (the `averageDetuningCorrection` parameter). This detuning approach requires a high resolution of the input HPCP vectors (`pcpSize` larger than 12).\n"
"\n"
"References:\n"
"  [1] E. GГіmez, \"Tonal Description of Polyphonic Audio for Music Content\n"
"  Processing,\" INFORMS Journal on Computing, vol. 18, no. 3, pp. 294вЂ“304,\n"
"  2006.\n\n"
"  [2] D. Temperley, \"What's key for key? The Krumhansl-Schmuckler\n"
"  key-finding algorithm reconsidered\", Music Perception vol. 17, no. 1,\n"
"  pp. 65-100, 1999.\n\n"
"  [3] ГЃ. Faraldo, E. GГіmez, S. JordГ , P.Herrera, \"Key Estimation in Electronic\n"
"  Dance Music. Proceedings of the 38th International Conference on information\n"
"  Retrieval, pp. 335-347, 2016.\n\n"
"  [4] Faraldo, ГЃ., JordГ , S., & Herrera, P. (2017, June). A multi-profile method\n"
"  for key estimation in edm. In Audio Engineering Society Conference: 2017 AES\n"
"  International Conference on Semantic Audio. Audio Engineering Society.");



namespace {
Real profileDeviation(const vector<Real>& values, Real average) {
  Real deviation = 0;
  for (int i = 0; i < (int)values.size(); ++i)
    deviation += (values[i] - average) * (values[i] - average);
  return sqrt(deviation);
}
void interpolateProfile(const vector<Real>& profile, vector<Real>& expanded, int size) {
  int n = size / 12;
  expanded.resize(size);
  for (int i = 0; i < 12; ++i) {
    expanded[i*n] = profile[i];
    Real increment = (profile[i] - profile[(i+1)%12]) / n;
    for (int j = 1; j <= n-1; ++j)
      expanded[i*n+j] = profile[i] - j * increment;
  }
}
}

void Key::configureMajMin() {
  const string unsupported[] = {"diatonic", "krumhansl", "temperley", "weichai",
    "tonictriad", "temperley2005", "thpcp", "shaath", "gomez", "noland", "edmm"};
  if (_useMajMin && std::find(std::begin(unsupported), std::end(unsupported), _profileType) != std::end(unsupported)) {
    E_INFO("Key: the profile '" << _profileType << "' does not support the use of 'majmin' mode.");
    _useMajMin = false;
  }
}
void Key::configureProfiles() {
  Real profileTypes[][12] = {
    // Diatonic
    { 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1 },
    { 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 0, 1 },

    // Krumhansl
    { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 },
    { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 },

    // A revised version of the key profiles, by David Temperley, see [2]
    { 5.0, 2.0, 3.5, 2.0, 4.5, 4.0, 2.0, 4.5, 2.0, 3.5, 1.5, 4.0 },
    { 5.0, 2.0, 3.5, 4.5, 2.0, 4.0, 2.0, 4.5, 3.5, 2.0, 1.5, 4.0 },

    // Wei Chai MIT PhD thesis
    { 81302, 320, 65719, 1916, 77469, 40928, 2223, 83997, 1218, 39853, 1579, 28908 },
    { 39853, 1579, 28908, 81302, 320, 65719, 1916, 77469, 40928, 2223, 83997, 1218 },

    // Tonic triad.
    { 1, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0 },
    { 1, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0 },

    // Temperley MIREX 2005
    { 0.748, 0.060, 0.488, 0.082, 0.67, 0.46, 0.096, 0.715, 0.104, 0.366, 0.057, 0.4 },
    { 0.712, 0.084, 0.474, 0.618, 0.049, 0.46, 0.105, 0.747, 0.404, 0.067, 0.133, 0.33 },

    // Statistics THPCP over all the evaluation set
    { 0.95162, 0.20742, 0.71758, 0.22007, 0.71341, 0.48841, 0.31431, 1.00000, 0.20957, 0.53657, 0.22585, 0.55363 },
    { 0.94409, 0.21742, 0.64525, 0.63229, 0.27897, 0.57709, 0.26428, 1.0000, 0.26428, 0.30633, 0.45924, 0.35929 },

    // Shaath
    { 6.6, 2.0, 3.5, 2.3, 4.6, 4.0, 2.5, 5.2, 2.4, 3.7, 2.3, 3.4 },
    { 6.5, 2.7, 3.5, 5.4, 2.6, 3.5, 2.5, 5.2, 4.0, 2.7, 4.3, 3.2 },

    // GГіmez (as specified by Shaath)
    { 0.82, 0.00, 0.55, 0.00, 0.53, 0.30, 0.08, 1.00, 0.00, 0.38, 0.00, 0.47 },
    { 0.81, 0.00, 0.53, 0.54, 0.00, 0.27, 0.07, 1.00, 0.27, 0.07, 0.10, 0.36 },

    // Noland
    { 0.0629, 0.0146, 0.061, 0.0121, 0.0623, 0.0414, 0.0248, 0.0631, 0.015, 0.0521, 0.0142, 0.0478 },
    { 0.0682, 0.0138, 0.0543, 0.0519, 0.0234, 0.0544, 0.0176, 0.067, 0.0349, 0.0297, 0.0401, 0.027 },

    // edmm
    { 0.083, 0.083, 0.083, 0.083, 0.083, 0.083, 0.083, 0.083, 0.083, 0.083, 0.083, 0.083 },
    { 0.17235348, 0.04, 0.0761009,  0.12, 0.05621498, 0.08527853, 0.0497915,  0.13451001, 0.07458916, 0.05003023, 0.09187879, 0.05545106 },

    // edma
    // { 0.16519551, 0.04749026, 0.08293076, 0.06687112, 0.09994645, 0.09274123, 0.05294487, 0.13159476, 0.05218986, 0.07443653, 0.06940723, 0.0642515  },
    // { 0.17235348, 0.05336489, 0.0761009,  0.10043649, 0.05621498, 0.08527853, 0.0497915,  0.13451001, 0.07458916, 0.05003023, 0.09187879, 0.05545106 },
  };

  Real profileTypesWithOther[][12] = {
    // bgate
    { 1.00  , 0.00  , 0.42  , 0.00  , 0.53  , 0.37  , 0.00  , 0.77  , 0.00  , 0.38,   0.21  , 0.30   },
    { 1.00  , 0.00  , 0.36  , 0.39  , 0.00  , 0.38  , 0.00  , 0.74  , 0.27  , 0.00  , 0.42  , 0.23   },
    { 1.00  , 0.26  , 0.35  , 0.29  , 0.44  , 0.36  , 0.21  , 0.78  , 0.26  , 0.25  , 0.32  , 0.26   },

    // braw
    { 1.0000, 0.1573, 0.4200, 0.1570, 0.5296, 0.3669, 0.1632, 0.7711, 0.1676, 0.3827, 0.2113, 0.2965 },
    { 1.0000, 0.2330, 0.3615, 0.3905, 0.2925, 0.3777, 0.1961, 0.7425, 0.2701, 0.2161, 0.4228, 0.2272 },
    { 1.0000, 0.2608, 0.3528, 0.2935, 0.4393, 0.3580, 0.2137, 0.7809, 0.2578, 0.2539, 0.3233, 0.2615 },

    // edma
    { 1.00  , 0.29  , 0.50  , 0.40  , 0.60  , 0.56  , 0.32  , 0.80  , 0.31  , 0.45  , 0.42  , 0.39   },
    { 1.00  , 0.31  , 0.44  , 0.58  , 0.33  , 0.49  , 0.29  , 0.78  , 0.43  , 0.29  , 0.53  , 0.32   },
	  { 1.00  , 0.26  , 0.35  , 0.29  , 0.44  , 0.36  , 0.21  , 0.78  , 0.26  , 0.25  , 0.32  , 0.26   }
  };

  const string names[] = {"diatonic", "krumhansl", "temperley", "weichai", "tonictriad",
    "temperley2005", "thpcp", "shaath", "gomez", "noland", "edmm"};
  const string otherNames[] = {"bgate", "braw", "edma"};
  _O.assign(12, 0.);
  auto found = std::find(std::begin(names), std::end(names), _profileType);
  if (found != std::end(names)) {
    const int index = (int)(found - std::begin(names));
    _M = arrayToVector<Real>(profileTypes[2*index]);
    _m = arrayToVector<Real>(profileTypes[2*index+1]);
    return;
  }
  auto other = std::find(std::begin(otherNames), std::end(otherNames), _profileType);
  if (other == std::end(otherNames))
    throw EssentiaException("Key: Unsupported profile type: ", _profileType);
  const int index = (int)(other - std::begin(otherNames));
  _M = arrayToVector<Real>(profileTypesWithOther[3*index]);
  _m = arrayToVector<Real>(profileTypesWithOther[3*index+1]);
  _O = arrayToVector<Real>(profileTypesWithOther[3*index+2]);
}
void Key::majorChordProfile(vector<Real>& chords) const {
  addMajorTriad(0, _M[0], chords);
  if (!parameter("useThreeChords").toBool()) {
    addMinorTriad(2, _M[2], chords);
    addMinorTriad(4, _M[4], chords);
  }
  addMajorTriad(5, _M[5], chords);
  addMajorTriad(7, _M[7], chords);
  if (!parameter("useThreeChords").toBool()) {
    addMinorTriad(9, _M[9], chords);
    addContributionHarmonics(11, _M[11], chords);
    addContributionHarmonics(2, _M[11], chords);
    addContributionHarmonics(5, _M[11], chords);
  }
}
void Key::minorSecondaryChords(vector<Real>& chords) const {
  addContributionHarmonics(2, _m[2], chords);
  addContributionHarmonics(5, _m[2], chords);
  addContributionHarmonics(8, _m[2], chords);
  addContributionHarmonics(3, _m[3], chords);
  addContributionHarmonics(7, _m[3], chords);
  addContributionHarmonics(11, _m[3], chords);
}
void Key::minorChordProfile(vector<Real>& chords) const {
  addMinorTriad(0, _m[0], chords);
  if (!parameter("useThreeChords").toBool()) minorSecondaryChords(chords);
  addMinorTriad(5, _m[5], chords);
  addMajorTriad(7, _m[7], chords);
  if (!parameter("useThreeChords").toBool()) {
    addMajorTriad(8, _m[8], chords);
    addContributionHarmonics(11, _m[8], chords);
    addContributionHarmonics(2, _m[8], chords);
    addContributionHarmonics(5, _m[8], chords);
  }
}
void Key::configure() {
  _slope = parameter("slope").toReal();
  _numHarmonics = parameter("numHarmonics").toInt();
  _profileType = parameter("profileType").toString();
  _useMajMin = parameter("useMajMin").toBool();
  configureMajMin();
  const char* keyNames[] = { "A", "Bb", "B", "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab" };
  _keys = arrayToVector<string>(keyNames);
  configureProfiles();
  vector<Real> major(12, (Real)0.0);
  vector<Real> minor(12, (Real)0.0);
  majorChordProfile(major);
  minorChordProfile(minor);
  if (parameter("usePolyphony").toBool()) {
    _M = major;
    _m = minor;
  }
  resize(parameter("pcpSize").toInt());
}

void Key::CorrelationPeak::consider(Real value, int shift) {
  if (value > maximum) {
    second = maximum;
    maximum = value;
    index = shift;
  }
}
Key::KeyEstimate Key::correlatedKey(const vector<Real>& pcp) const {
  Real average = mean(pcp);
  Real deviation = profileDeviation(pcp, average);
  CorrelationPeak major, minor, other;
  for (int shift = 0; shift < (int)pcp.size(); ++shift) {
    major.consider(correlation(pcp, average, deviation, _profile_doM, _mean_profile_M, _std_profile_M, shift), shift);
    minor.consider(correlation(pcp, average, deviation, _profile_dom, _mean_profile_m, _std_profile_m, shift), shift);
    if (_useMajMin)
      other.consider(correlation(pcp, average, deviation, _profile_doO, _mean_profile_O, _std_profile_O, shift), shift);
  }
  return selectKey(major, minor, other, (int)pcp.size());
}
Key::KeyEstimate Key::estimateFromPeak(const CorrelationPeak& peak, int scale, int size) const {
  return { (int)std::lround(peak.index * 12 / size), scale, peak.maximum, peak.second };
}
Key::KeyEstimate Key::selectKey(const CorrelationPeak& major, const CorrelationPeak& minor,
                              const CorrelationPeak& other, int size) const {
  if (major.maximum > minor.maximum && major.maximum > other.maximum)
    return estimateFromPeak(major, MAJOR, size);
  if (minor.maximum >= major.maximum && minor.maximum >= other.maximum)
    return estimateFromPeak(minor, MINOR, size);
  if (other.maximum > major.maximum && other.maximum > minor.maximum)
    return estimateFromPeak(other, MAJMIN, size);
  return {-1, MAJOR, -1, -1};
}
void Key::resolveWeichai(const vector<Real>& pcp, KeyEstimate& estimate) const {
  if (estimate.scale == MINOR)
    throw EssentiaException("Key: error in Wei Chai algorithm. Wei Chai algorithm does not support minor scales.");
  int pcpsize = (int)pcp.size();
  int n = pcpsize / 12;
  int fifth = estimate.index + 7*n;
  if (fifth >= pcpsize) fifth -= pcpsize;
  int sixth = estimate.index + 9*n;
  if (sixth >= pcpsize) sixth -= pcpsize;
  if (pcp[sixth] > pcp[fifth]) {
    estimate.index = sixth;
    estimate.index = (int)(estimate.index * 12 / pcpsize + .5);
    estimate.scale = MINOR;
  }
}
void Key::storeEstimate(const KeyEstimate& estimate) {
  if (estimate.index < 0)
    throw EssentiaException("Key: keyIndex smaller than zero. Could not find key.");
  _key.get() = _keys[estimate.index];
  if (estimate.scale == MAJOR) _scale.get() = "major";
  else if (estimate.scale == MINOR) _scale.get() = "minor";
  else if (estimate.scale == MAJMIN) _scale.get() = "majmin";
  _strength.get() = estimate.maximum;
  _firstToSecondRelativeStrength.get() = (estimate.maximum - estimate.second) / estimate.maximum;
}
void Key::compute() {
  const vector<Real>& pcp = _pcp.get();
  int pcpsize = (int)pcp.size();
  if (pcpsize < 12 || pcpsize % 12 != 0)
    throw EssentiaException("Key: input PCP size is not a positive multiple of 12");
  if (pcpsize != (int)_profile_dom.size()) resize(pcpsize);
  KeyEstimate estimate = correlatedKey(pcp);
  if (estimate.index < 0)
    throw EssentiaException("Key: keyIndex smaller than zero. Could not find key.");
  if (_profileType == "weichai") resolveWeichai(pcp, estimate);
  storeEstimate(estimate);
}
void Key::resize(int size) {
  interpolateProfile(_M, _profile_doM, size);
  interpolateProfile(_m, _profile_dom, size);
  interpolateProfile(_O, _profile_doO, size);
  _mean_profile_M = mean(_profile_doM);
  _mean_profile_m = mean(_profile_dom);
  _mean_profile_O = mean(_profile_doO);
  _std_profile_M = profileDeviation(_profile_doM, _mean_profile_M);
  _std_profile_m = profileDeviation(_profile_dom, _mean_profile_m);
  _std_profile_O = profileDeviation(_profile_doO, _mean_profile_O);
}
// correlation coefficient with 'shift'
// on of the vectors is shifted in time, and then the correlation is calculated,
// just like a cross-correlation
Real Key::correlation(const vector<Real>& v1, const Real mean1, const Real std1, const vector<Real>& v2, const Real mean2, const Real std2, const int shift) const
{
  if (std1 == static_cast<Real>(0.0) or std2 == static_cast<Real>(0.0))
  {
    return 0.0;
  }
  Real r = 0.0;
  int size = (int)v1.size();

  for (int i=0; i<size; i++)
  {
    int index = (i - shift) % size;

    if (index < 0) {
      index += size;
    }

    r += (v1[i] - mean1) * (v2[index] - mean2);
  }

  r /= std1*std2;

  return r;
}

/**
  Each note contribute to the different harmonics:
  1.- first  harmonic  f   -> i
  2.- second harmonic  2*f -> i
  3.- third  harmonic  3*f -> i+7
  4.- fourth harmonic  4*f -> i
  ..
  The contribution is weighted depending of the slope
*/
void Key::addContributionHarmonics(const int pitchclass, const Real contribution, vector<Real>& M_chords) const
{
  Real weight = contribution;

  for (int iHarm = 1; iHarm <= _numHarmonics; iHarm++) {

    Real index  = pitchclass + 12*log2((Real)iHarm);

    Real before = floor(index);
    Real after  = ceil (index);

    int ibefore= (int) fmod((Real)before,(Real)12.0);
    int iafter = (int) fmod((Real)after ,(Real)12.0);

    // weight goes proportionally to ibefore & iafter
    if (ibefore < iafter) {
      Real distance_before = index-before;
      M_chords[ibefore] += pow(cos(0.5*M_PI*distance_before),2)*weight;

      Real distance_after  = after-index;
      M_chords[iafter ] += pow(cos(0.5*M_PI*distance_after ),2)*weight;
    }
    else { // equal
      M_chords[ibefore] += weight;
    }
    weight *= _slope;
  }
}

/**
  Function that adds the contribution of a chord with root note 'root' to its major triad
  A major triad includes notes from three different classes of pitch: the root, the major 3rd and perfect 5th.
  This is the most relaxed, most consonant chord in all of harmony.
  @see http://www.songtrellis.com/directory/1146/chordTypes/majorChordTypes/majorTriad
  The three notes of the chord have the same weight
*/
void Key::addMajorTriad(const int root, const Real contribution, vector<Real>& M_chords) const
{
  // Root
  addContributionHarmonics(root, contribution, M_chords);

  // Major 3rd
  int third = root + 4;
  if (third > 11)
    third -= 12;
  addContributionHarmonics(third, contribution, M_chords);

  // Perfect 5th
  int fifth = root + 7;
  if (fifth > 11)
    fifth -= 12;
  addContributionHarmonics(fifth, contribution, M_chords);

}
/**
  Function that adds the contribution of a chord with root note 'root' to its minor triad
  A minor triad includes notes from three different classes of pitch: the root, the minor 3rd and perfect 5th.
  @see http://www.songtrellis.com/directory/1146/chordTypes/minorChordTypes/minorTriadMi
  The three notes of the chord have the same weight
*/
void Key::addMinorTriad(int root, Real contribution, vector<Real>& M_chords) const
{
  // Root
  addContributionHarmonics(root, contribution, M_chords);

  // Minor 3rd
  int third = root+3;
  if (third > 11)
    third -= 12;
  addContributionHarmonics(third, contribution, M_chords);

  // Perfect 5th
  int fifth = root+7;
  if (fifth > 11)
    fifth -= 12;
  addContributionHarmonics(fifth, contribution, M_chords);
}

} // namespace standard
} // namespace mir_essentia_native


#include "algorithmfactory.h"

