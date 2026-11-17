// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#include "native_internal.h"
namespace mir_classical_ports::aubio::detail {
smpl_t
fvec_sum (fvec_t * s)
{
  smpl_t tmp = 0.0;
#if defined(HAVE_INTEL_IPP)
  aubio_ippsSum(s->data, (int)s->length, &tmp);
#elif defined(HAVE_ACCELERATE)
  aubio_vDSP_sve(s->data, 1, &tmp, s->length);
#else
  uint_t j;
  for (j = 0; j < s->length; j++) {
    tmp += s->data[j];
  }
#endif
  return tmp;
}
}
