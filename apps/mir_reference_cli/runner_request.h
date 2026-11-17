// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "value_codec.h"
#include <mir_native_runtime/execution.h>
#include <optional>

namespace mir_reference_cli {
inline constexpr rt::Limits execution_limits{1u << 26, 1u << 26, 32};
enum class ActionKind { Continue, BatchComplete, EndOfStream, Reset, Recreate };
std::string_view action_name(ActionKind) noexcept;

struct Action {
    ActionKind kind;
    std::vector<rt::NamedValue> inputs;
    rt::Stamp stamp;
};

class Request {
public:
    explicit Request(const std::filesystem::path&);
    Reader actions() const noexcept { return actions_; }
    std::string kind;
    rt::Settings settings;
private:
    // The cursor in actions_ borrows this document, which in turn borrows bytes_.
    Bytes bytes_;
    DocumentReader document_;
    Reader actions_;
};

std::optional<Action> read_next_action(Reader&);
}
