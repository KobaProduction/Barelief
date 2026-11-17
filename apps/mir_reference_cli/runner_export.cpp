// SPDX-License-Identifier: AGPL-3.0-or-later
#include "runner_export.h"
#include <algorithm>

namespace mir_reference_cli {
std::string_view code_name(rt::Code code) noexcept {
    switch (code) {
    case rt::Code::Ok: return "ok";
    case rt::Code::UnknownKind: return "unknown_kind";
    case rt::Code::InvalidArgument: return "invalid_argument";
    case rt::Code::Closed: return "closed";
    case rt::Code::SourceRejected: return "source_rejected";
    case rt::Code::AllocationFailure: return "allocation_failure";
    case rt::Code::InternalError: return "internal_error";
    }
    return "internal_error";
}

const char* mode_name(rt::Mode mode) noexcept {
    return mode == rt::Mode::ContinuingStream ? "continuing_source" : "independent_source_batch";
}

const char* reset_name(rt::NativeReset reset) noexcept {
    return reset == rt::NativeReset::DelegateOnly ? "delegate_only" : "unsupported";
}

namespace {
void write_prefix(Writer& body, std::string_view format) {
    body.text(format);
    body.unsigned_integer(1);
}

void write_error(Writer& writer, std::string_view phase, const rt::Error& error) {
    writer.array(4, [&](Writer& body) {
        body.text(phase);
        body.text(code_name(error.code));
        body.text(error.source_class);
        body.text(error.message);
    });
}

void write_output_types(Writer& writer, const rt::PortDescription& port) {
    const auto types = rt::admitted_output_types(port);
    writer.array(types.size(), [&](Writer& body) {
        for (auto type : types) body.text(rt::value_type_name(type));
    });
}

void write_ports(Writer& writer, const std::vector<rt::PortDescription>& ports) {
    writer.array(ports.size(), [&](Writer& body) {
        for (const auto& port : ports) {
            body.array(3, [&](Writer& record) {
                record.text(port.name);
                record.text(rt::value_type_name(port.type));
                write_output_types(record, port);
            });
        }
    });
}

void write_description(Writer& writer, const rt::MethodDescription* method, const PreparedKinds& prepared) {
    if (!method) {
        writer.null();
        return;
    }
    writer.array(9, [&](Writer& body) {
        body.text(method->kind);
        body.text(method->library);
        body.text(method->source_name);
        body.text(method->revision);
        body.text(mode_name(method->mode));
        body.text(reset_name(method->native_reset));
        body.boolean(prepared.contains(method->kind));
        write_ports(body, method->inputs);
        write_ports(body, method->outputs);
    });
}

void write_settings(Writer& writer, const rt::Settings& settings) {
    writer.array(settings.size(), [&](Writer& body) {
        for (const auto& [name, value] : settings) {
            body.array(2, [&](Writer& record) {
                record.text(name);
                write_value(record, value);
            });
        }
    });
}

void write_ratio(Writer& writer, signal_contracts::Ratio ratio) {
    writer.array(2, [&](Writer& body) {
        body.signed_integer(ratio.numerator);
        body.unsigned_integer(ratio.denominator);
    });
}

void write_stamp(Writer& writer, signal_contracts::FrameStamp stamp) {
    writer.array(16, [&](Writer& body) {
        body.text(stamp.stream_id);
        body.unsigned_integer(stamp.sequence);
        body.unsigned_integer(stamp.generation);
        body.unsigned_integer(stamp.epoch);
        body.unsigned_integer(stamp.graph_revision);
        body.unsigned_integer(stamp.source_sequence);
        body.unsigned_integer(stamp.producer_epoch);
        body.signed_integer(stamp.timestamp_ticks);
        body.boolean(stamp.available);
        body.boolean(stamp.discontinuity);
        body.signed_integer(stamp.sample_begin);
        body.unsigned_integer(stamp.sample_count);
        body.unsigned_integer(stamp.latency_samples);
        body.boolean(stamp.has_sample_interval);
        write_ratio(body, stamp.latency_seconds);
        body.boolean(stamp.frequency_dependent_latency);
    });
}

void write_axes(Writer& writer, const std::vector<rt::Axis>& axes) {
    writer.array(axes.size(), [&](Writer& body) {
        for (const auto& axis : axes) {
            body.array(3, [&](Writer& record) {
                record.text(axis.name);
                record.text(axis.unit);
                write_coordinates(record, axis.coordinates);
            });
        }
    });
}

void write_outputs(Writer& writer, const std::vector<rt::Output>& outputs) {
    writer.array(outputs.size(), [&](Writer& body) {
        for (const auto& output : outputs) {
            body.array(3, [&](Writer& record) {
                record.text(output.name);
                write_value(record, output.value);
                write_axes(record, output.axes);
            });
        }
    });
}

void write_step(Writer& writer, ActionKind action, const rt::Error& error, const rt::Result* result) {
    const auto name = action_name(action);
    writer.array(4, [&](Writer& body) {
        body.text(name);
        write_error(body, name, error);
        if (result) {
            write_stamp(body, result->stamp.view());
            write_outputs(body, result->outputs);
        } else {
            body.null();
            body.array(0, [](Writer&) {});
        }
    });
}

rt::Event operation_event(ActionKind action) {
    switch (action) {
    case ActionKind::Continue: return rt::Event::Continue;
    case ActionKind::BatchComplete: return rt::Event::BatchComplete;
    case ActionKind::EndOfStream: return rt::Event::EndOfStream;
    default: throw std::logic_error("lifecycle action cannot execute input");
    }
}

ActionKind observed_action(rt::Event event) {
    switch (event) {
    case rt::Event::Continue: return ActionKind::Continue;
    case rt::Event::BatchComplete: return ActionKind::BatchComplete;
    case rt::Event::EndOfStream: return ActionKind::EndOfStream;
    }
    throw std::logic_error("invalid native observation event");
}

void observe(void* context, const rt::MethodDescription&, const rt::Result& result) {
    auto& writer = *static_cast<Writer*>(context);
    write_step(writer, observed_action(result.event), result.error, &result);
}

rt::Error run_action(rt::Session& session, Writer& writer, const Action& action) {
    if (action.kind != ActionKind::Reset && action.kind != ActionKind::Recreate)
        return session.execute(action.inputs, operation_event(action.kind), action.stamp.view()).error;
    auto error = action.kind == ActionKind::Reset ? session.reset_native() : session.recreate();
    write_step(writer, action.kind, error, nullptr);
    return error;
}

rt::Error run_actions(Writer& writer, rt::Session& session, Reader actions, std::string_view& phase) {
    rt::Error status;
    writer.array(CborIndefiniteLength, [&](Writer& steps) {
        session.observe(observe, &steps);
        while (auto action = read_next_action(actions)) {
            phase = action_name(action->kind);
            status = run_action(session, steps, *action);
            if (status.code != rt::Code::Ok) break;
        }
        session.observe(nullptr);
    });
    return status;
}

const rt::MethodDescription* find_kind(const std::vector<rt::MethodDescription>& methods, std::string_view kind) {
    const auto found = std::ranges::find_if(methods, [kind](const auto& method) { return method.kind == kind; });
    return found == methods.end() ? nullptr : &*found;
}

void write_empty_run(Writer& body) {
    body.null();
    body.null();
    body.array(0, [](Writer&) {});
    body.array(0, [](Writer&) {});
}
}

Report describe_report(const rt::Registry& registry, std::string_view kind, const PreparedKinds& prepared) {
    const auto methods = registry.catalogue();
    const auto* method = find_kind(methods, kind);
    if (!method) return error_report("describe", {rt::Code::UnknownKind, {}, "native kind is not registered"}, true);
    DocumentWriter document;
    document.root().array(4, [&](Writer& body) {
        write_prefix(body, "mir_reference_description");
        write_description(body, method, prepared);
        write_error(body, "describe", {});
    });
    return {document.finish(), {}, "describe"};
}

Report run_report(const rt::Registry& registry, const Request& request, const PreparedKinds& prepared) {
    const auto methods = registry.catalogue();
    const auto* defaults = find_kind(methods, request.kind);
    rt::Session session;
    auto error = registry.open(request.kind, request.settings, execution_limits, session);
    std::string_view phase = "open";
    DocumentWriter document;
    document.root().array(7, [&](Writer& body) {
        write_prefix(body, "mir_reference_result");
        write_description(body, defaults, prepared);
        write_description(body, error.code == rt::Code::Ok ? &session.description() : nullptr, prepared);
        write_settings(body, request.settings);
        if (error.code == rt::Code::Ok) error = run_actions(body, session, request.actions(), phase);
        else body.array(0, [](Writer&) {});
        write_error(body, phase, error);
    });
    return {document.finish(), std::move(error), phase};
}

Report error_report(std::string_view phase, rt::Error error, bool describe) {
    DocumentWriter document;
    document.root().array(describe ? 4 : 7, [&](Writer& body) {
        write_prefix(body, describe ? "mir_reference_description" : "mir_reference_result");
        if (describe) body.null();
        else write_empty_run(body);
        write_error(body, phase, error);
    });
    return {document.finish(), std::move(error), phase};
}
}
