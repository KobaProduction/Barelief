// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "cbor_document.h"
#include <mir_native_runtime/value.h>

namespace mir_reference_cli {
namespace rt = mir_native_runtime;
rt::Value read_value(Reader&, std::size_t& remaining);
void write_value(Writer&, const rt::Value&);
void write_coordinates(Writer&, const std::vector<double>&);
}
