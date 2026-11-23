#pragma once
#include <application/editor_contracts.h>
#include <string_view>

namespace application::editor_storage {
editor_numeric::Status parse_numeric_array(std::string_view text,editor_graph::NumericArray& out);
}
