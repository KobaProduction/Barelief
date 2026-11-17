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

#include "windowing.h"
#include "essentiamath.h"
#include <dsp_kernels/sample_rotation.h>
#include <dsp_kernels/window_math.h>

using namespace std;
using namespace mir_essentia_native;
using namespace standard;

const char* Windowing::name = "Windowing";
const char* Windowing::category = "Standard";
const char* Windowing::description = DOC("This algorithm applies windowing to an audio signal. "
"It optionally applies zero-phase windowing and optionally adds zero-padding. "
"The resulting windowed frame size is equal to the incoming frame size plus the number of padded zeros. "
"By default, the available windows are normalized (to have an area of 1) and then scaled by a factor of 2.\n"
"\n"
"The parameter constantsDecimals allows choosing the number of decimals used in the constants for the formulation "
"of the Hamming and Blackman-Harris windows, which allows replicating alternative windowing implementations. "
"For example, setting type='hamming', constantsDecimals=2, normalized=False, and zeroPhase=False results in a "
"Hamming window similar to the default SciPy implementation [3].\n"
"\n"
"An exception is thrown if the size of the frame is less than 2.\n"
"\n"
"References:\n"
"  [1] F. J. Harris, \"On the use of windows for harmonic analysis with the\n"
"  discrete Fourier transform, Proceedings of the IEEE, vol. 66, no. 1,\n"
"  pp. 51-83, Jan. 1978\n\n"
"  [2] Window function - Wikipedia, the free encyclopedia,\n"
"  http://en.wikipedia.org/wiki/Window_function\n\n"
"  [3] Hamming window - SciPy documentation,\n"
"  https://docs.scipy.org/doc/scipy/reference/generated/scipy.signal.windows.hamming.html"
);

void Windowing::configure() {
  _normalized = parameter("normalized").toBool();
  _window.resize(parameter("size").toInt());
  _constantsDecimals = parameter("constantsDecimals").toInt();
  _symmetric = parameter("symmetric").toBool();
  createWindow(parameter("type").toLower());
  _zeroPadding = parameter("zeroPadding").toInt();
  _zeroPhase = parameter("zeroPhase").toBool();
  _splitPadding = parameter("splitPadding").toBool();
}

void Windowing::createWindow(const std::string& windowtype) {
  if (!_symmetric) _window.resize(_window.size() + 1);

  using Generator = void (Windowing::*)();
  constexpr std::pair<const char*, Generator> generators[] = {
    {"hamming", &Windowing::hamming}, {"hann", &Windowing::hann}, {"hannnsgcq", &Windowing::hannNSGCQ},
    {"triangular", &Windowing::triangular}, {"square", &Windowing::square},
    {"blackmanharris62", &Windowing::blackmanHarris62}, {"blackmanharris70", &Windowing::blackmanHarris70},
    {"blackmanharris74", &Windowing::blackmanHarris74}, {"blackmanharris92", &Windowing::blackmanHarris92}
  };
  for (const auto& [name, generate] : generators) {
    if (windowtype != name) continue;
    (this->*generate)();
    break;
  }

  if (!_symmetric) _window.pop_back();

  if (_normalized) {
    normalize();
  }
}

namespace {
void cosineWindow(std::span<Real> window, std::span<const double> coefficients,
                  double period, bool mirror = false,
                  dsp_kernels::CosinePhaseGrid grid = dsp_kernels::CosinePhaseGrid::SamplePhase) {
  if (!dsp_kernels::cosine_sum_window(window, coefficients, period, mirror, grid))
    throw EssentiaException("Windowing: unsupported cosine window geometry");
}

void placeWindowedFrame(std::span<const Real> signal, std::span<const Real> window,
                        std::span<Real> output, bool zeroPhase, bool splitPadding) {
  const auto size = signal.size();
  const auto padding = output.size() - size;
  dsp_kernels::render_windowed_frame(output.first(size), window, [&](std::size_t i) {return signal[i];});
  std::ranges::fill(output.subspan(size), Real(0));
  // [right half][zero pad][left half], followed by the optional split rotation.
  const auto phase = zeroPhase ? size / 2 : 0;
  const auto split = splitPadding ? size + (padding + 1) / 2 : 0;
  const auto shift = static_cast<std::ptrdiff_t>((phase + split) % output.size());
  if (shift && !dsp_kernels::rotate_samples(output, output, shift))
    throw EssentiaException("Windowing: unsupported frame rotation");
}
}

void Windowing::compute() {
  const auto& signal = _frame.get();
  auto& output = _windowedFrame.get();
  const auto size = signal.size();
  const auto padded = size + std::size_t(_zeroPadding);
  if (size <= 1) throw EssentiaException("Windowing: frame size should be larger than 1");
  if (size > std::size_t(std::numeric_limits<int>::max()) - std::size_t(_zeroPadding))
    throw EssentiaException("Windowing: padded frame exceeds the source index range");
  if (size != _window.size()) {
    _window.resize(size);
    createWindow(parameter("type").toLower());
  }
  output.resize(padded);
  placeWindowedFrame(std::span(signal).first(size), _window, output, _zeroPhase, _splitPadding);
}

// values which were 0.54 and 0.46 are actually approximations.
// More precise values are 0.53836 and 0.46164 (found on wikipedia)
// @todo find a more "scientific" reference than wikipedia
//
// Pablo A.: Even if the current values are more precise, the user
// may want to replicate the 2-decimal version sometimes used in
// other implementations (e.g., SciPy). Added a parameter to support
// that use-case.
void Windowing::hamming() {
  const std::array coefficients{roundToDecimal(.53836, _constantsDecimals),
                                -roundToDecimal(.46164, _constantsDecimals)};
  cosineWindow(_window, coefficients, double(_window.size()) - 1.0);
}

void Windowing::hann() {
  constexpr std::array coefficients{.5, -.5};
  cosineWindow(_window, coefficients, double(_window.size()) - 1.0);
}

// NSGCQ uses a positive cosine with period N, including odd windows.
void Windowing::hannNSGCQ() {
  constexpr std::array coefficients{.5, .5};
  cosineWindow(_window, coefficients, double(_window.size()));
}

// note: this window has non-zero end-points, if you want zero end-points, you will need a bartlett window
void Windowing::triangular() {
  int size = int(_window.size());

  for (int i=0; i<size; i++) {
    _window[i] = 2.0/size * (size/2.0 - abs((Real)(i - (size-1.)/2.)));
  }
}

void Windowing::square() { std::ranges::fill(_window, Real(1)); }

void Windowing::blackmanHarris(double a0, double a1, double a2, double a3) {
  const std::array coefficients{roundToDecimal(a0, _constantsDecimals), -roundToDecimal(a1, _constantsDecimals),
      roundToDecimal(a2, _constantsDecimals), -roundToDecimal(a3, _constantsDecimals)};
  cosineWindow(_window, coefficients, double(_window.size()) - 1.0, true, dsp_kernels::CosinePhaseGrid::HarmonicStep);
}

void Windowing::blackmanHarris62() {
  double a0 = .44959, a1 = .49364, a2 = .05677;
  blackmanHarris(a0, a1, a2);
}

void Windowing::blackmanHarris70() {
  double a0 = .42323, a1 = .49755, a2 = .07922;
  blackmanHarris(a0, a1, a2);
}

void Windowing::blackmanHarris74() {
  double a0 = .40217, a1 = .49703, a2 = .09892, a3 = .00188;
  blackmanHarris(a0, a1, a2, a3);
}

void Windowing::blackmanHarris92() {
  double a0 = .35875, a1 = .48829, a2 = .14128, a3 = .01168;
  blackmanHarris(a0, a1, a2, a3);
}


void Windowing::normalize() {
  const int size = _window.size();
  Real sum = 0.0;
  for (int i=0; i<size; i++) {
    sum += abs(_window[i]);
  }

  if (sum == 0.0) {
    return;
  }

  // as we have half of the energy in negative frequencies, we need to scale, but
  // multiply by two. Otherwise a sinusoid at 0db will result in 0.5 in the spectrum.
  Real scale = 2.0 / sum;

  for (int i=0; i<size; i++) {
    _window[i] *= scale;
  }
}
