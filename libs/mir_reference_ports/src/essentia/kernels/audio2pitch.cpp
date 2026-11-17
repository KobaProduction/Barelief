#include "audio2pitch.h"
#include "essentiamath.h"

using namespace mir_essentia_native;
using namespace standard;

const char* Audio2Pitch::name = "Audio2Pitch";
const char* Audio2Pitch::category = "Pitch";
const char* Audio2Pitch::description = DOC("This algorithm computes pitch with various pitch algorithms, specifically targeted for real-time pitch detection on audio signals. The algorithm internally uses pitch estimation with PitchYin (pitchyin) and PitchYinFFT (pitchyinfft).");

bool Audio2Pitch::isAboveThresholds(Real pitchConfidence, Real loudness) {
  return (pitchConfidence >= _pitchConfidenceThreshold) && (loudness >= _loudnessThresholdGain);
}

void Audio2Pitch::validateConfiguration() {
  if (_maxFrequency > _sampleRate * 0.5) {
    throw EssentiaException("Audio2Pitch: Max frequency cannot be higher than Nyquist frequency");
  }
  if (_maxFrequency <= _minFrequency) {
    throw EssentiaException("Audio2Pitch: Max frequency cannot be lower or equal than the minimum frequency");
  }

  if (_pitchAlgorithmName != "pitchyinfft" && _pitchAlgorithmName != "pitchyin") {
    throw EssentiaException("Audio2Pitch: Bad 'pitchAlgorithm' =", _pitchAlgorithmName);
  }

}
void Audio2Pitch::createAlgorithms() {
  if (_pitchAlgorithmName == "pitchyinfft") {
    _windowing.reset(AlgorithmFactory::create("Windowing"));
    _spectrum.reset(AlgorithmFactory::create("Spectrum"));
    _pitchAlgorithm.reset(AlgorithmFactory::create("PitchYinFFT"));

    _windowing->configure("type", "hann",
                          "size", _frameSize);
    _spectrum->configure("size", _frameSize);
  }
  else {
    _pitchAlgorithm.reset(AlgorithmFactory::create("PitchYin"));
  }

  _loudnessAlgorithm.reset(AlgorithmFactory::create("RMS"));

}
void Audio2Pitch::configurePitchAlgorithm() {
  // switch between pyin and pyin_fft to propagate the weighting parameter
  if (_pitchAlgorithmName == "pitchyin") {
    _pitchAlgorithm->configure(INHERIT("frameSize"),
                               INHERIT("maxFrequency"),
                               INHERIT("minFrequency"),
                               INHERIT("sampleRate"),
                               INHERIT("tolerance"));
  }
  else {
    _pitchAlgorithm->configure(INHERIT("frameSize"),
                               INHERIT("maxFrequency"),
                               INHERIT("minFrequency"),
                               INHERIT("sampleRate"),
                               INHERIT("weighting"),
                               INHERIT("tolerance"));
  }}
void Audio2Pitch::configure() {
  _sampleRate = parameter("sampleRate").toReal();
  _frameSize = parameter("frameSize").toInt();
  _minFrequency = parameter("minFrequency").toReal();
  _maxFrequency = parameter("maxFrequency").toReal();
  _pitchAlgorithmName = parameter("pitchAlgorithm").toString();
  _tolerance = parameter("tolerance").toReal();
  _pitchConfidenceThreshold = parameter("pitchConfidenceThreshold").toReal();
  _loudnessThreshold = parameter("loudnessThreshold").toReal();
  _loudnessThresholdGain = db2amp(_loudnessThreshold);

  validateConfiguration();
  createAlgorithms();
  configurePitchAlgorithm();
}

void Audio2Pitch::compute() {
  const std::vector<Real>& frame = _frame.get();
  Real& pitch = _pitch.get();
  Real& pitchConfidence = _pitchConfidence.get();
  Real& loudness = _loudness.get();
  int& voiced = _voiced.get();

  if (frame.empty()) {
    throw EssentiaException("Audio2Pitch: cannot compute the pitch of an empty frame");
  }

  if (frame.size() == 1) {
    throw EssentiaException("Audio2Pitch: cannot compute the pitch of a frame of size 1");
  }

  _loudnessAlgorithm->input("array").set(frame);
  _loudnessAlgorithm->output("rms").set(loudness);
  _loudnessAlgorithm->compute();

  computePitch(frame, pitch, pitchConfidence);

  // define voiced by thresholding
  voiced = 0; // initially assumes an unvoiced frame
  if (isAboveThresholds(pitchConfidence, loudness)) {
    voiced = 1;
  }
}

void Audio2Pitch::computePitch(const std::vector<Real>& frame, Real& pitch, Real& pitchConfidence) {
  std::vector<Real> windowedFrame, spectrum;
  if (_pitchAlgorithmName == "pitchyinfft") {
    _windowing->input("frame").set(frame);
    _windowing->output("frame").set(windowedFrame);
    _windowing->compute();
    _spectrum->input("frame").set(windowedFrame);
    _spectrum->output("spectrum").set(spectrum);
    _spectrum->compute();
    _pitchAlgorithm->input("spectrum").set(spectrum);
  }
  else if (_pitchAlgorithmName == "pitchyin") {
    _pitchAlgorithm->input("signal").set(frame);
  }

  _pitchAlgorithm->output("pitch").set(pitch);
  _pitchAlgorithm->output("pitchConfidence").set(pitchConfidence);
  _pitchAlgorithm->compute();

}
