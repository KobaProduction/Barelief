// SPDX-License-Identifier: MIT
#pragma once
#include <mir_native_runtime/execution.h>
namespace mir_native_runtime::detail {
Error current_exception();
Error error(Code,std::string_view);
Error input_records(std::span<const NamedValue>,const std::vector<PortDescription>&,std::size_t);
Error output_records(const std::vector<Output>&,const std::vector<PortDescription>&,std::size_t);
bool valid_description(const MethodDescription&);
bool valid_axes(const Output&) noexcept;
}
