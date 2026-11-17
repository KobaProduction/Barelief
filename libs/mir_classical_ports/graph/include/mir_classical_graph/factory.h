// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <mir_graph_adapters/factory.h>
namespace mir_classical_graph {
// Exact per-kind source stages/whole-method pipelines with prepared noalloc
// support. Other B methods retain the separate native cold Registry runner.
std::vector<mir_graph_adapters::OperationRegistration> aubio_registrations();
}
