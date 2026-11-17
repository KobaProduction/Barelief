// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#include "native_internal.h"
namespace mir_classical_ports::aubio::detail {
void fvec_weighted_copy(const fvec_t *in, const fvec_t *weight, fvec_t *out) {
  uint_t length = MIN(in->length, MIN(out->length, weight->length));
#if defined(HAVE_INTEL_IPP)
  aubio_ippsMul(in->data, weight->data, out->data, (int)length);
#elif defined(HAVE_ACCELERATE)
  aubio_vDSP_vmul(in->data, 1, weight->data, 1, out->data, 1, length);
#else
  uint_t j;
  for (j = 0; j < length; j++) {
    out->data[j] = in->data[j] * weight->data[j];
  }
#endif
}
}
