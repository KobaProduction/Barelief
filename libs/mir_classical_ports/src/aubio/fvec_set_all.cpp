// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#include "native_internal.h"
namespace mir_classical_ports::aubio::detail {
void fvec_set_all (fvec_t *s, smpl_t val) {
#if defined(HAVE_INTEL_IPP)
  aubio_ippsSet(val, s->data, (int)s->length);
#elif defined(HAVE_ACCELERATE)
  aubio_vDSP_vfill(&val, s->data, 1, s->length);
#elif defined(HAVE_ATLAS)
  aubio_catlas_set(s->length, val, s->data, 1);
#else
  uint_t j;
  for ( j = 0; j< s->length; j++ )
  {
    s->data[j] = val;
  }
#endif
}
}
