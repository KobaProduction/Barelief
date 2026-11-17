// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#include "native_internal.h"
namespace mir_classical_ports::aubio::detail {
uint_t fvec_peakpick(const fvec_t * onset, uint_t pos) {
  uint_t tmp=0;
  tmp = (onset->data[pos] > onset->data[pos-1]
      &&  onset->data[pos] > onset->data[pos+1]
      &&  onset->data[pos] > 0.);
  return tmp;
}
}
