#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <variant>

namespace pipeline {
struct SessionFrameStamp {
    std::uint64_t sequence=0,source_sequence=0,producer_epoch=0,generation=0;
    std::uint64_t epoch=0,graph_revision=0;
    std::int64_t timestamp_ticks=0,sample_begin=0;
    std::string_view stream_id;
    std::uint64_t sample_count=0,latency_samples=0;
    std::int64_t latency_numerator=0;
    std::uint64_t latency_denominator=1;
    bool available=false,discontinuity=false,has_sample_interval=false;
    bool frequency_dependent_latency=false;
};
enum class SessionFrameShape {Scalar,Vector,Matrix,Structured};
enum class SessionStatus {ok,unavailable,invalid_argument,incompatible_contract,buffer_too_small,
    exhausted,overflow,would_block,disconnected,malformed,unsupported_version};
enum class SessionDType {Int8,UInt8,Int16,UInt16,Int32,UInt32,Int64,UInt64,Float32,Float64};
enum class SessionCoordinateMode {None,Regular,ExplicitFloat64LE};
enum class SessionNumericUnit {Unspecified,NormalizedAmplitude,RawAmplitude,Frames,Hertz,Seconds,Values,
    Radians,SquaredAmplitude,SquaredAmplitudePerHertz,Decibels};
struct SessionAxis {
    SessionCoordinateMode mode=SessionCoordinateMode::None;
    std::int64_t origin_numerator=0,step_numerator=0;
    std::uint64_t origin_denominator=1,step_denominator=1;
    std::span<const std::byte> explicit_coordinates;
    SessionNumericUnit unit=SessionNumericUnit::Unspecified;
};
struct SessionExtent {std::uint64_t minimum=1,maximum=1;};
struct SessionNumericContract {
    SessionFrameShape shape=SessionFrameShape::Scalar;
    std::array<SessionExtent,2> extents{};
    std::array<SessionAxis,2> axes{};
    std::size_t planes=0;
    std::uint64_t unsigned_silence=0;
    bool history=false;
};
class SessionContract {
public:
    explicit operator bool() const noexcept {return bool(owner_);}
    std::optional<SessionNumericContract> numeric() const noexcept;
    bool matches(const SessionContract&) const noexcept;
    bool matches_history_layout(const SessionContract&) const noexcept;
private:
    std::shared_ptr<const void> owner_;
    friend struct CoreContractAccess;
    friend struct FrameLeaseAccess;
};
struct SessionFrameDescription {
    SessionFrameShape shape=SessionFrameShape::Structured;
    std::array<std::size_t,2> extents{1,1};
    std::size_t planes=0;
    std::optional<SessionDType> dtype;
    std::array<SessionAxis,2> axes;
    std::string_view clock;
    std::int64_t tick_numerator=1;
    std::uint64_t tick_denominator=1;
    bool history=false,has_storage=false,ring_history=false;
    std::size_t structured_bytes=0;
};
using SessionNumericValue=std::variant<std::int64_t,std::uint64_t,float,double>;
struct SessionByteRow {
    std::span<const std::byte> values;
    std::size_t stride=0;
    std::optional<std::uint8_t> silence;
};

// Copying an immutable frame retains its already allocated delivery slots.
class SessionFrame {
public:
    SessionFrame() noexcept;
    SessionFrame(const SessionFrame&) noexcept;
    SessionFrame(SessionFrame&&) noexcept;
    SessionFrame& operator=(const SessionFrame&) noexcept;
    SessionFrame& operator=(SessionFrame&&) noexcept;
    ~SessionFrame();
    explicit operator bool() const noexcept;
    // Stream names and coordinate bytes borrow this frame's retained storage.
    SessionFrameStamp stamp() const noexcept;
    std::optional<SessionFrameDescription> description() const noexcept;
    std::optional<SessionNumericValue> number(std::size_t plane,std::size_t row=0,std::size_t column=0) const noexcept;
    SessionStatus read_number(std::size_t plane,std::size_t row,std::size_t column,SessionNumericValue&) const noexcept;
    bool matches(const SessionContract&) const noexcept;
    bool matches_physical(const SessionContract&) const noexcept;
    bool matches_history_row(const SessionContract&) const noexcept;
    bool matches_physical_history_row(const SessionContract&) const noexcept;
    SessionFrame with_discontinuity() const noexcept;
private:
    alignas(std::max_align_t) std::array<std::byte,sizeof(void*)==8?576:512> storage_;
    bool matches_contract(const SessionContract&,bool compact_history,bool physical) const noexcept;
    friend struct FrameLeaseAccess;
};

// A scoped reader over one retained snapshot. The owner must outlive every row.
// Preparation is bounded by the plane count. Reads do not allocate.
class SessionByteRows {
public:
    SessionByteRows();
    SessionByteRows(SessionByteRows&&) noexcept;
    SessionByteRows& operator=(SessionByteRows&&) noexcept;
    ~SessionByteRows();
    SessionStatus prepare(const SessionFrame&);
    explicit operator bool() const noexcept;
    SessionStatus read(std::size_t row,std::size_t plane,SessionByteRow&) const noexcept;
private:
    alignas(std::max_align_t) std::array<std::byte,32> storage_;
    friend struct SessionByteRowsAccess;
};
}
