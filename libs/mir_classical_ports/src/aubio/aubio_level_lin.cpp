// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#include "native_internal.h"
namespace mir_classical_ports::aubio::detail {
smpl_t
aubio_level_lin (const fvec_t * f)
{
  smpl_t energy = 0.;
#ifndef HAVE_BLAS
  uint_t j;
  for (j = 0; j < f->length; j++) {
    energy += SQR (f->data[j]);
  }
#else
  energy = aubio_cblas_dot(f->length, f->data, 1, f->data, 1);
#endif
  return energy / f->length;
}
}
