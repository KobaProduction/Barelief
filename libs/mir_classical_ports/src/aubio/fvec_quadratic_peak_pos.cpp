// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#include "native_internal.h"
namespace mir_classical_ports::aubio::detail {
smpl_t fvec_quadratic_peak_pos (const fvec_t * x, uint_t pos) {
  smpl_t s0, s1, s2; uint_t x0, x2;
  smpl_t half = .5, two = 2.;
  if (pos == 0 || pos == x->length - 1) return pos;
  x0 = (pos < 1) ? pos : pos - 1;
  x2 = (pos + 1 < x->length) ? pos + 1 : pos;
  if (x0 == pos) return (x->data[pos] <= x->data[x2]) ? pos : x2;
  if (x2 == pos) return (x->data[pos] <= x->data[x0]) ? pos : x0;
  s0 = x->data[x0];
  s1 = x->data[pos];
  s2 = x->data[x2];
  return pos + half * (s0 - s2 ) / (s0 - two * s1 + s2);
}
}
