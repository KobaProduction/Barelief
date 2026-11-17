// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#include "native_internal.h"
namespace mir_classical_ports::aubio::detail {
void fvec_zeros(fvec_t *s) {
#if defined(HAVE_INTEL_IPP)
  aubio_ippsZero(s->data, (int)s->length);
#elif defined(HAVE_ACCELERATE)
  aubio_vDSP_vclr(s->data, 1, s->length);
#elif defined(HAVE_MEMCPY_HACKS)
  memset(s->data, 0, s->length * sizeof(smpl_t));
#else
  fvec_set_all(s, 0.);
#endif
}
}
