// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#include "native_internal.h"
namespace mir_classical_ports::aubio::detail {
smpl_t
fvec_min (fvec_t * s)
{
#if defined(HAVE_INTEL_IPP)
  smpl_t tmp = 0.;
  aubio_ippsMin(s->data, (int)s->length, &tmp);
#elif defined(HAVE_ACCELERATE)
  smpl_t tmp = 0.;
  aubio_vDSP_minv(s->data, 1, &tmp, s->length);
#else
  uint_t j;
  smpl_t tmp = s->data[0];
  for (j = 1; j < s->length; j++) {
    tmp = (tmp < s->data[j]) ? tmp : s->data[j];
  }
#endif
  return tmp;
}
}
