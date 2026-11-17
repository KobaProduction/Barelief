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

#include "iir.h"

using namespace std;
using namespace mir_essentia_native;
using namespace standard;

const char* IIR::name = "IIR";
const char* IIR::category = "Filters";
const char* IIR::description = DOC("This algorithm implements a standard IIR filter. It filters the data in the input vector with the filter described by parameter vectors 'numerator' and 'denominator' to create the output filtered vector. In the literature, the numerator is often referred to as the 'B' coefficients and the denominator as the 'A' coefficients.\n"
"\n"
"The filter is a Direct Form II Transposed implementation of the standard difference equation:\n"
"  a(0)*y(n) = b(0)*x(n) + b(1)*x(n-1) + ... + b(nb-1)*x(n-nb+1) - a(1)*y(n-1) - ... - a(nb-1)*y(n-na+1)\n"
"\n"
"This algorithm maintains a state which is the state of the delays. One should call the reset() method to reinitialize the state to all zeros.\n"
"\n"
"An exception is thrown if the \"numerator\" or \"denominator\" parameters are empty. An exception is also thrown if the first coefficient of the \"denominator\" parameter is 0.\n"
"\n"
"References:\n"
"  [1] Smith, J.O.  Introduction to Digital Filters with Audio Applications,\n" 
"  http://ccrma-www.stanford.edu/~jos/filters/\n\n"
"  [2] Infinite Impulse Response - Wikipedia, the free encyclopedia,\n"
"  http://en.wikipedia.org/wiki/IIR");

void IIR::reset() { _filter.reset(); }

void IIR::configure() {
  const auto a = parameter("denominator").toVectorReal();
  const auto b = parameter("numerator").toVectorReal();
  if (b.empty()) throw EssentiaException("IIR: the numerator vector is empty");
  if (a.empty()) throw EssentiaException("IIR: the denominator vector is empty");
  if (a[0] == 0) throw EssentiaException("IIR: the first coefficient of the denominator vector must not be 0");

  dsp_kernels::RecursiveFilterOptions options;
  options.coefficients = dsp_kernels::RecursiveCoefficients::IEEE;
  const bool configured = _filter.order() ? _filter.reconfigure(b, a)
      : _filter.prepare(b, a, dsp_kernels::SubnormalStatePolicy::FlushAll, options);
  if (!configured) throw EssentiaException("IIR: unsupported filter geometry");
}

void IIR::compute() {
  const auto& x = _x.get();
  auto& y = _y.get();
  y.resize(x.size());
  if (!_filter.process_ieee(x, y)) throw EssentiaException("IIR: invalid filter state or buffers");
}
