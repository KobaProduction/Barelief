// SPDX-License-Identifier: MIT
#pragma once
#include "runtime_observer_io.h"
#include <mir_librosa_ports/native.h>
namespace mir_d_runtime_observer {
std::vector<rt::Output> source_probe(const Invocation &, const mir_librosa_ports::FourierService &,
                                     const dsp_kernels::ResamplerBackendFactory *);
}
