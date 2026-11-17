// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#include "native_internal.h"
namespace mir_classical_ports::aubio::detail {
void fvec_copy(const fvec_t *s, fvec_t *t) {
  if (s->length != t->length) {
    return;
  }
#if defined(HAVE_INTEL_IPP)
  aubio_ippsCopy(s->data, t->data, (int)s->length);
#elif defined(HAVE_ACCELERATE)
  aubio_vDSP_mmov(s->data, t->data, 1, s->length, 1, 1);
#elif defined(HAVE_BLAS)
  aubio_cblas_copy(s->length, s->data, 1, t->data, 1);
#elif defined(HAVE_MEMCPY_HACKS)
  memcpy(t->data, s->data, t->length * sizeof(smpl_t));
#else
  uint_t j;
  for (j = 0; j < t->length; j++) {
    t->data[j] = s->data[j];
  }
#endif
}
}
