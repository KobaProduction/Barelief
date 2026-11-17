// SPDX-License-Identifier: AGPL-3.0-or-later
#include "runner_request.h"
#include <array>
#include <limits>

namespace mir_reference_cli {
namespace {
constexpr std::array<std::string_view, 5> action_names{
    "continue", "batch_complete", "end_of_stream", "reset", "recreate"
};

rt::NamedValue read_named(Reader& reader, std::size_t& remaining) {
    return reader.record(2, [&](Reader& body) {
        return rt::NamedValue{std::string(body.text()), read_value(body, remaining)};
    });
}

std::vector<rt::NamedValue> read_inputs(Reader& reader) {
    return reader.array([](Reader& body, std::size_t count) {
        std::vector<rt::NamedValue> values;
        require(count <= execution_limits.max_ports, "too many named inputs");
        values.reserve(count);
        auto remaining = execution_limits.max_input_elements;
        for (std::size_t i = 0; i < count; ++i) values.push_back(read_named(body, remaining));
        return values;
    });
}

rt::Settings read_settings(Reader& reader) {
    return reader.array([](Reader& body, std::size_t count) {
        rt::Settings settings;
        auto remaining = std::numeric_limits<std::size_t>::max();
        for (std::size_t i = 0; i < count; ++i) {
            auto named = read_named(body, remaining);
            require(!named.name.empty(), "empty setting name");
            require(settings.emplace(std::move(named.name), std::move(named.value)).second,
                "duplicate setting name");
        }
        return settings;
    });
}

signal_contracts::Ratio read_ratio(Reader& reader) {
    return reader.record(2, [](Reader& body) {
        auto result = signal_contracts::Ratio{body.integer<std::int64_t>(), body.integer<std::uint64_t>()};
        require(result.denominator != 0, "stamp latency ratio has zero denominator");
        return result;
    });
}

rt::Stamp read_stamp_body(Reader& body) {
    signal_contracts::FrameStamp stamp;
    stamp.stream_id = body.text();
    stamp.sequence = body.integer<std::uint64_t>();
    stamp.generation = body.integer<std::uint64_t>();
    stamp.epoch = body.integer<std::uint64_t>();
    stamp.graph_revision = body.integer<std::uint64_t>();
    stamp.source_sequence = body.integer<std::uint64_t>();
    stamp.producer_epoch = body.integer<std::uint64_t>();
    stamp.timestamp_ticks = body.integer<std::int64_t>();
    stamp.available = body.boolean();
    stamp.discontinuity = body.boolean();
    stamp.sample_begin = body.integer<std::int64_t>();
    stamp.sample_count = body.integer<std::uint64_t>();
    stamp.latency_samples = body.integer<std::uint64_t>();
    stamp.has_sample_interval = body.boolean();
    stamp.latency_seconds = read_ratio(body);
    stamp.frequency_dependent_latency = body.boolean();
    return rt::Stamp(stamp);
}

rt::Stamp read_stamp(Reader& reader) {
    if (!reader.is_null()) return reader.record(16, read_stamp_body);
    reader.null();
    return rt::Stamp();
}

ActionKind read_action_kind(Reader& reader) {
    const auto label = reader.text();
    for (std::size_t i = 0; i < action_names.size(); ++i)
        if (label == action_names[i]) return static_cast<ActionKind>(i);
    throw RequestError("unknown session action");
}

Action read_action(Reader& reader) {
    return reader.array([](Reader& body, std::size_t count) {
        const auto kind = read_action_kind(body);
        if (kind == ActionKind::Reset || kind == ActionKind::Recreate) {
            require(count == 1, "reset/recreate action expects one item");
            return Action{kind, {}, rt::Stamp()};
        }
        require(count == 3, "execute action expects three items");
        return Action{kind, read_inputs(body), read_stamp(body)};
    });
}

Reader validate_actions(Reader& reader) {
    return reader.array([](Reader& body, std::size_t count) {
        require(count != 0, "request needs at least one session action");
        const Reader first = body;
        while (!body.at_end()) read_action(body);
        return first;
    });
}
}

std::string_view action_name(ActionKind kind) noexcept {
    return action_names[static_cast<std::size_t>(kind)];
}

Request::Request(const std::filesystem::path& path) : bytes_(read_binary(path)), document_(bytes_) {
    document_.root().record(5, [&](Reader& body) {
        require(body.text() == "mir_reference_request", "wrong request document kind");
        require(body.integer<unsigned>() == 1, "unsupported request version");
        kind = body.text();
        settings = read_settings(body);
        actions_ = validate_actions(body);
        return true;
    });
}

std::optional<Action> read_next_action(Reader& reader) {
    if (reader.at_end()) return std::nullopt;
    return read_action(reader);
}
}
