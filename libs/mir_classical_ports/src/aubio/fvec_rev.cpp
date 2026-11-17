// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#include "native_internal.h"
namespace mir_classical_ports::aubio::detail {
void fvec_rev(fvec_t *s) {
  uint_t j;
  for (j=0; j< FLOOR((smpl_t)s->length/2); j++) {
    ELEM_SWAP(s->data[j], s->data[s->length-1-j]);
  }
}
}
