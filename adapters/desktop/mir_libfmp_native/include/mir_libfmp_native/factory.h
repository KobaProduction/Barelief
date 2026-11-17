// SPDX-License-Identifier: MIT
#pragma once
#include <mir_native_runtime/registry.h>
namespace mir_libfmp_native {
std::shared_ptr<const mir_native_runtime::Factory> make_factory();
std::vector<mir_native_runtime::Registration> registrations();
} // namespace mir_libfmp_native
