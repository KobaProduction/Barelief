// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <mir_native_execution/essentia_factory.h>
namespace mir_native_execution::essentia_detail {
namespace rt=mir_native_runtime;
namespace es=mir_reference_ports::essentia;
struct Method { const char* kind; const char* source; rt::Mode mode; bool full; bool executable = true; };
std::span<const Method> methods();
const Method& method(std::string_view);
es::Parameters parameters(const rt::Settings&);
es::Value input_value(const rt::Value&);
rt::MethodDescription describe(const Method&,const es::Parameters&,const es::ExecutionOptions&);
}
