// SPDX-License-Identifier: AGPL-3.0-or-later
#include "value_codec.h"
#include <algorithm>
#include <iterator>
#include <type_traits>

namespace mir_reference_cli {
namespace {
template<class T> constexpr bool complex = std::is_same_v<T, std::complex<float>> ||
    std::is_same_v<T, std::complex<double>>;

void charge(std::size_t& remaining, std::size_t count) {
    require(count <= remaining, "native input element budget exceeded");
    remaining -= count;
}

std::string read_string(Reader& reader, std::size_t& remaining) {
    const auto text = reader.text();
    charge(remaining, text.size());
    return std::string(text);
}

template<class T> T read_payload(Reader&, std::size_t&);

template<class T> std::vector<T> read_sequence(Reader& reader, std::size_t& remaining) {
    return reader.array([&](Reader& body, std::size_t count) {
        // Charge the declared minimum before growing storage. Decode each item before allocation.
        charge(remaining, count);
        std::vector<T> values;
        for (std::size_t i = 0; i < count; ++i)
            values.push_back(read_payload<T>(body, remaining));
        return values;
    });
}

rt::SecondsNanoseconds read_time(Reader& reader) {
    return reader.record(2, [](Reader& body) {
        return rt::SecondsNanoseconds{body.integer<std::int32_t>(), body.integer<std::int32_t>()};
    });
}

bool read_optional_time(Reader& reader, rt::SecondsNanoseconds& value) {
    if (reader.is_null()) {
        reader.null();
        return false;
    }
    value = read_time(reader);
    return true;
}

rt::EventFeature read_feature(Reader& reader, std::size_t& remaining) {
    // read_sequence already charges the record. Match value_elements for
    // the two optional source clocks and their flags before decoding it.
    charge(remaining, 6);
    return reader.record(4, [&](Reader& body) {
        rt::EventFeature feature;
        feature.has_timestamp = read_optional_time(body, feature.timestamp);
        feature.has_duration = read_optional_time(body, feature.duration);
        feature.values = read_sequence<float>(body, remaining);
        feature.label = read_string(body, remaining);
        return feature;
    });
}

void read_group(Reader& reader, rt::EventGroups& groups, std::size_t& remaining) {
    reader.record(2, [&](Reader& body) {
        const auto key = body.integer<std::int32_t>();
        require(!groups.contains(key), "duplicate event group");
        groups.emplace(key, read_sequence<rt::EventFeature>(body, remaining));
        return true;
    });
}

rt::EventGroups read_groups(Reader& reader, std::size_t& remaining) {
    return reader.array([&](Reader& body, std::size_t count) {
        charge(remaining, count);
        rt::EventGroups groups;
        for (std::size_t i = 0; i < count; ++i)
            read_group(body, groups, remaining);
        return groups;
    });
}

template<class T> T read_scalar(Reader& reader, std::size_t& remaining) {
    if constexpr (std::is_same_v<T, float>) return reader.float32();
    else if constexpr (std::is_same_v<T, double>) return reader.float64();
    else if constexpr (std::is_same_v<T, bool>) return reader.boolean();
    else if constexpr (std::is_same_v<T, std::uint8_t>) return static_cast<std::uint8_t>(reader.boolean());
    else if constexpr (std::is_integral_v<T>) return reader.integer<T>();
    else return read_string(reader, remaining);
}

template<class T> T read_tensor(Reader& reader, std::size_t& remaining) {
    return reader.record(2, [&](Reader& body) {
        using Element = typename decltype(T::data)::value_type;
        return T{read_sequence<std::size_t>(body, remaining), read_sequence<Element>(body, remaining)};
    });
}

template<class T> T read_data(Reader& reader, std::size_t& remaining) {
    if constexpr (complex<T>) {
        using Part = typename T::value_type;
        return reader.record(2, [&](Reader& body) {
            return T{read_scalar<Part>(body, remaining), read_scalar<Part>(body, remaining)};
        });
    } else if constexpr (requires(T& value) { value.shape; value.data; }) return read_tensor<T>(reader, remaining);
    else if constexpr (requires { typename T::value_type; } && !std::is_same_v<T, std::string>)
        return read_sequence<typename T::value_type>(reader, remaining);
    else return read_scalar<T>(reader, remaining);
}

template<class T> T read_payload(Reader& reader, std::size_t& remaining) {
    if constexpr (std::is_same_v<T, rt::None>) {
        reader.null();
        return {};
    } else if constexpr (std::is_same_v<T, rt::BoolVector>) return {read_sequence<std::uint8_t>(reader, remaining)};
    else if constexpr (std::is_same_v<T, rt::EventFeature>) return read_feature(reader, remaining);
    else if constexpr (std::is_same_v<T, rt::EventGroups>) return read_groups(reader, remaining);
    else return read_data<T>(reader, remaining);
}

template<class T> rt::Value read_alternative(Reader& reader, std::size_t& remaining) {
    return rt::Value(std::in_place_type<T>, read_payload<T>(reader, remaining));
}

struct Alternative {
    rt::ValueType type;
    rt::Value (*read)(Reader&, std::size_t&);
};

// Match runtime alternative names; no transport-local dtype coercion.
constexpr Alternative alternatives[]{
    {rt::ValueType::Float32, read_alternative<float>},
    {rt::ValueType::Float64, read_alternative<double>},
    {rt::ValueType::Int32, read_alternative<std::int32_t>},
    {rt::ValueType::Bool, read_alternative<bool>},
    {rt::ValueType::Utf8, read_alternative<std::string>},
    {rt::ValueType::Float32Vector, read_alternative<rt::Float32Vector>},
    {rt::ValueType::Float64Vector, read_alternative<rt::Float64Vector>},
    {rt::ValueType::Int32Vector, read_alternative<rt::Int32Vector>},
    {rt::ValueType::Utf8Vector, read_alternative<rt::Utf8Vector>},
    {rt::ValueType::Float32Matrix, read_alternative<rt::Float32Matrix>},
    {rt::ValueType::Complex32Vector, read_alternative<rt::Complex32Vector>},
    {rt::ValueType::UInt32, read_alternative<std::uint32_t>},
    {rt::ValueType::UInt32Vector, read_alternative<rt::UInt32Vector>},
    {rt::ValueType::None, read_alternative<rt::None>},
    {rt::ValueType::Float64Matrix, read_alternative<rt::Float64Matrix>},
    {rt::ValueType::Int64Vector, read_alternative<rt::Int64Vector>},
    {rt::ValueType::Int64Matrix, read_alternative<rt::Int64Matrix>},
    {rt::ValueType::Float32Tensor, read_alternative<rt::Float32Tensor>},
    {rt::ValueType::Float64Tensor, read_alternative<rt::Float64Tensor>},
    {rt::ValueType::Complex32Tensor, read_alternative<rt::Complex32Tensor>},
    {rt::ValueType::Complex64Tensor, read_alternative<rt::Complex64Tensor>},
    {rt::ValueType::BoolVector, read_alternative<rt::BoolVector>},
    {rt::ValueType::BoolTensor, read_alternative<rt::BoolTensor>},
    {rt::ValueType::Int64Tensor, read_alternative<rt::Int64Tensor>},
    {rt::ValueType::Int64, read_alternative<std::int64_t>},
    {rt::ValueType::Complex64Vector, read_alternative<rt::Complex64Vector>},
    {rt::ValueType::Int32Tensor, read_alternative<rt::Int32Tensor>},
    {rt::ValueType::Int32Matrix, read_alternative<rt::Int32Matrix>},
    {rt::ValueType::EventGroups, read_alternative<rt::EventGroups>}
};
static_assert(std::size(alternatives) == static_cast<std::size_t>(rt::ValueType::EventGroups) + 1);

rt::Value read_typed(Reader& reader, std::size_t& remaining) {
    const auto name = reader.text();
    const auto found = std::ranges::find_if(alternatives, [&](const Alternative& entry) {
        return rt::value_type_name(entry.type) == name;
    });
    require(found != std::end(alternatives), "unknown native value type");
    auto provisional = remaining;
    auto value = found->read(reader, provisional);
    std::size_t elements = 0;
    require(rt::value_elements(value, elements), "invalid native value payload");
    charge(remaining, elements);
    return value;
}

template<class T> void write_payload(Writer&, const T&);

template<class T> void write_sequence(Writer& writer, const std::vector<T>& values) {
    writer.array(values.size(), [&](Writer& body) {
        for (const auto& value : values) write_payload(body, value);
    });
}

void write_time(Writer& writer, bool present, rt::SecondsNanoseconds time) {
    if (!present) {
        writer.null();
        return;
    }
    writer.array(2, [&](Writer& body) {
        body.signed_integer(time.sec);
        body.signed_integer(time.nsec);
    });
}

void write_feature(Writer& writer, const rt::EventFeature& feature) {
    writer.array(4, [&](Writer& body) {
        write_time(body, feature.has_timestamp, feature.timestamp);
        write_time(body, feature.has_duration, feature.duration);
        write_sequence(body, feature.values);
        body.text(feature.label);
    });
}

void write_groups(Writer& writer, const rt::EventGroups& groups) {
    writer.array(groups.size(), [&](Writer& body) {
        for (const auto& [id, features] : groups) {
            body.array(2, [&](Writer& group) {
                group.signed_integer(id);
                write_sequence(group, features);
            });
        }
    });
}

template<class T> void write_scalar(Writer& writer, const T& value) {
    if constexpr (std::is_same_v<T, float>) writer.float32(value);
    else if constexpr (std::is_same_v<T, double>) writer.float64(value);
    else if constexpr (std::is_same_v<T, bool> || std::is_same_v<T, std::uint8_t>) writer.boolean(value);
    else if constexpr (std::is_signed_v<T>) writer.signed_integer(value);
    else if constexpr (std::is_integral_v<T>) writer.unsigned_integer(value);
    else writer.text(value);
}

template<class T> void write_data(Writer& writer, const T& value) {
    if constexpr (complex<T>) writer.array(2, [&](Writer& body) {
        write_scalar(body, value.real());
        write_scalar(body, value.imag());
    }); else if constexpr (requires { value.shape; value.data; }) writer.array(2, [&](Writer& body) {
        write_sequence(body, value.shape);
        write_sequence(body, value.data);
    });
    else if constexpr (requires { typename T::value_type; } && !std::is_same_v<T, std::string>)
        write_sequence(writer, value);
    else write_scalar(writer, value);
}

template<class T> void write_payload(Writer& writer, const T& value) {
    if constexpr (std::is_same_v<T, rt::None>) writer.null();
    else if constexpr (std::is_same_v<T, rt::BoolVector>) write_sequence(writer, value.data);
    else if constexpr (std::is_same_v<T, rt::EventFeature>) write_feature(writer, value);
    else if constexpr (std::is_same_v<T, rt::EventGroups>) write_groups(writer, value);
    else write_data(writer, value);
}
}

rt::Value read_value(Reader& reader, std::size_t& remaining) {
    return reader.record(2, [&](Reader& body) { return read_typed(body, remaining); });
}

void write_value(Writer& writer, const rt::Value& value) {
    writer.array(2, [&](Writer& body) {
        body.text(rt::value_type_name(rt::value_type(value)));
        std::visit([&](const auto& item) { write_payload(body, item); }, value);
    });
}

void write_coordinates(Writer& writer, const std::vector<double>& coordinates) {
    write_sequence(writer, coordinates);
}
}
