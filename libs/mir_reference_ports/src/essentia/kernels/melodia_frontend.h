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
#include "spectral_peak_frontend.h"

namespace mir_essentia_native::standard {

// Private PCM-to-contours recipe. Each analyzer owns its own stage instances
// and decides when its FrameCutter is reset.
class MelodiaFrontend {
public:
  struct Settings {
    Real sampleRate;
    int frameSize;
    int hopSize;
    Real binResolution;
    Real referenceFrequency;
    Real magnitudeThreshold;
    Real magnitudeCompression;
    int numberHarmonics;
    Real harmonicWeight;
    Real peakFrameThreshold;
    Real peakDistributionThreshold;
    Real pitchContinuity;
    Real timeContinuity;
    Real minDuration;
  };

  struct Contours {
    std::vector<std::vector<Real>> bins;
    std::vector<std::vector<Real>> saliences;
    std::vector<Real> startTimes;
    Real duration = 0;

    void bindTo(Algorithm& decoder) const {
      decoder.input("contoursBins").set(bins);
      decoder.input("contoursSaliences").set(saliences);
      decoder.input("contoursStartTimes").set(startTimes);
      decoder.input("duration").set(duration);
    }
  };

  static Settings readSettings(const Algorithm& analyzer) {
    return {
      analyzer.parameter("sampleRate").toReal(),
      analyzer.parameter("frameSize").toInt(),
      analyzer.parameter("hopSize").toInt(),
      analyzer.parameter("binResolution").toReal(),
      analyzer.parameter("referenceFrequency").toReal(),
      analyzer.parameter("magnitudeThreshold").toReal(),
      analyzer.parameter("magnitudeCompression").toReal(),
      analyzer.parameter("numberHarmonics").toInt(),
      analyzer.parameter("harmonicWeight").toReal(),
      analyzer.parameter("peakFrameThreshold").toReal(),
      analyzer.parameter("peakDistributionThreshold").toReal(),
      analyzer.parameter("pitchContinuity").toReal(),
      analyzer.parameter("timeContinuity").toReal(),
      analyzer.parameter("minDuration").toReal()
  };
  }

  void configure(const Settings& settings) {
    spectrum_.configureMelodic(settings.sampleRate, settings.frameSize, settings.hopSize);
    salience_.configure({settings.binResolution, settings.referenceFrequency, settings.magnitudeThreshold,
        settings.magnitudeCompression, settings.numberHarmonics, settings.harmonicWeight, 1, 20000});
    contours_->configure("sampleRate", settings.sampleRate, "hopSize", settings.hopSize,
        "binResolution", settings.binResolution, "peakFrameThreshold", settings.peakFrameThreshold,
        "peakDistributionThreshold", settings.peakDistributionThreshold, "pitchContinuity", settings.pitchContinuity,
        "timeContinuity", settings.timeContinuity, "minDuration", settings.minDuration);
  }

  void compute(const std::vector<Real>& signal, Contours& contours) {
    SpectralPeakFrontend::Frame spectralFrame;
    SaliencePeakStages::Frame salienceFrame;
    spectrum_.bind(signal, spectralFrame);
    salience_.bind(spectralFrame, salienceFrame);
    PeakRows rows;
    while (spectrum_.next(spectralFrame)) {
      salience_.compute();
      rows.bins.push_back(salienceFrame.bins);
      rows.saliences.push_back(salienceFrame.values);
    }
    track(rows, contours);
  }

  void reset() { spectrum_.resetCutter(); }

private:
  struct PeakRows {
    std::vector<std::vector<Real>> bins, saliences;
  };

  void track(const PeakRows& rows, Contours& output) {
    contours_->input("peakBins").set(rows.bins);
    contours_->input("peakSaliences").set(rows.saliences);
    contours_->output("contoursBins").set(output.bins);
    contours_->output("contoursSaliences").set(output.saliences);
    contours_->output("contoursStartTimes").set(output.startTimes);
    contours_->output("duration").set(output.duration);
    contours_->compute();
  }

  SpectralPeakFrontend spectrum_;
  SaliencePeakStages salience_;
  std::unique_ptr<Algorithm> contours_{AlgorithmFactory::create("PitchContours")};
};
}
