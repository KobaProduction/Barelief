// SPDX-License-Identifier: MIT
#include "validation.h"
#include <mir_reference_ports/source_catalogue.h>
#include <algorithm>
#include <cmath>
#include <type_traits>
namespace mir_native_runtime::detail {
namespace {
bool type_valid(ValueType type) {
    return unsigned(type) <= unsigned(ValueType::EventGroups);
}
bool distinct_valid_types(std::span<const ValueType> types) {
    for (std::size_t i = 0; i < types.size(); ++i) {
        if (!type_valid(types[i]))
            return false;
        for (std::size_t j = 0; j < i; ++j)
            if (types[i] == types[j])
                return false;
    }
    return true;
}
bool alternatives_valid(const PortDescription &port, bool output) {
    if (!type_valid(port.type) || (!output && !port.allowed_types.empty()))
        return false;
    if (port.allowed_types.empty())
        return true;
    const auto &types = port.allowed_types;
    return std::find(types.begin(), types.end(), port.type) != types.end() && distinct_valid_types(types);
}
bool ports_valid(const std::vector<PortDescription> &ports, bool output) {
    for (std::size_t i = 0; i < ports.size(); ++i) {
        if (ports[i].name.empty() || !alternatives_valid(ports[i], output))
            return false;
        for (std::size_t j = 0; j < i; ++j)
            if (ports[i].name == ports[j].name)
                return false;
    }
    return true;
}

} // namespace
Error error(Code code, std::string_view message) {
    return {code, {}, std::string(message)};
}
namespace {
template <class T> bool duplicate(std::span<const T> values, std::size_t index) noexcept {
    for (std::size_t i = 0; i < index; ++i)
        if (values[i].name == values[index].name)
            return true;
    return false;
}
bool matches(const NamedValue &value, const std::vector<PortDescription> &ports) {
    const auto port = std::find_if(ports.begin(), ports.end(), [&](const auto &p) { return p.name == value.name; });
    return port != ports.end() && port->type == value_type(value.value);
}
bool matches(const Output &value, const std::vector<PortDescription> &ports) {
    const auto port = std::find_if(ports.begin(), ports.end(), [&](const auto &p) { return p.name == value.name; });
    if (port == ports.end() || !valid_axes(value))
        return false;
    const auto types = admitted_output_types(*port);
    return std::find(types.begin(), types.end(), value_type(value.value)) != types.end();
}
bool consume(const Value &value, std::size_t limit, std::size_t &used) noexcept {
    std::size_t count = 0;
    if (used > limit || !value_elements(value, count) || count > limit - used)
        return false;
    used += count;
    return true;
}
} // namespace
Error input_records(std::span<const NamedValue> values, const std::vector<PortDescription> &ports, std::size_t limit) {
    if (values.size() != ports.size())
        return error(Code::InvalidArgument, "incomplete native input set");
    std::size_t count = 0;
    for (std::size_t i = 0; i < values.size(); ++i)
        if (duplicate(values, i) || !matches(values[i], ports) || !consume(values[i].value, limit, count))
            return error(Code::InvalidArgument, "native input name/type/transport schema mismatch");
    return {};
}
Error output_records(const std::vector<Output> &values, const std::vector<PortDescription> &ports, std::size_t limit) {
    if (values.size() != ports.size())
        return error(Code::InternalError, "incomplete native output set");
    std::size_t count = 0;
    for (std::size_t i = 0; i < values.size(); ++i)
        if (duplicate(std::span(values), i) || !matches(values[i], ports) || !consume(values[i].value, limit, count))
            return error(Code::InternalError, "native output name/type/axis/transport schema mismatch");
    return {};
}
Error current_exception() {
    try {
        throw;
    } catch (const SourceError &e) {
        return {Code::SourceRejected, e.source_class(), e.what()};
    } catch (const std::bad_alloc &) {
        return {Code::AllocationFailure, "std::bad_alloc", "native cold allocation failed"};
    } catch (const std::exception &e) {
        return {Code::InternalError, "std::exception", e.what()};
    } catch (...) {
        return {Code::InternalError, "unknown", "untranslated native exception"};
    }
}
bool valid_description(const MethodDescription &d) {
    const auto pins = mir_reference_ports::source_pins();
    const auto p = std::find_if(pins.begin(), pins.end(), [&](const auto &pin) { return pin.slug == d.library; });
    return p != pins.end() && p->revision == d.revision &&
           mir_reference_ports::valid_operation_kind(p->library, d.kind) && !d.source_name.empty() &&
           ports_valid(d.inputs, false) && ports_valid(d.outputs, true) &&
           (d.mode == Mode::IndependentBatch || d.mode == Mode::ContinuingStream) &&
           (d.native_reset == NativeReset::Unsupported || d.native_reset == NativeReset::DelegateOnly);
}
namespace {
bool axes_match(std::span<const Axis> axes, std::span<const std::size_t> extents) noexcept {
    if (axes.size() > extents.size())
        return false;
    for (std::size_t i = 0; i < axes.size(); ++i) {
        const auto &coordinates = axes[i].coordinates;
        if (!coordinates.empty() && coordinates.size() != extents[i])
            return false;
        if (!std::all_of(coordinates.begin(), coordinates.end(), [](double x) { return std::isfinite(x); }))
            return false;
    }
    return true;
}
} // namespace
bool valid_axes(const Output &output) noexcept {
    // Axis validation is cold; ragged rows have no shared column coordinate.
    try {
        std::vector<std::size_t> extents;
        return value_shape(output.value, extents) && axes_match(output.axes, extents);
    } catch (...) {
        return false;
    }
}
} // namespace mir_native_runtime::detail
