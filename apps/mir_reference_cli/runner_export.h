// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "runner_request.h"
#include <mir_native_runtime/registry.h>
#include <unordered_set>

namespace mir_reference_cli {
using PreparedKinds = std::unordered_set<std::string>;

struct Report {
    Bytes document;
    rt::Error error;
    std::string_view phase;
};

std::string_view code_name(rt::Code) noexcept;
const char* mode_name(rt::Mode) noexcept;
const char* reset_name(rt::NativeReset) noexcept;

Report describe_report(const rt::Registry&, std::string_view kind, const PreparedKinds&);
Report run_report(const rt::Registry&, const Request&, const PreparedKinds&);
Report error_report(std::string_view phase, rt::Error error, bool describe = false);
}
