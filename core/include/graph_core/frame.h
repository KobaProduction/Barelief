#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <variant>

namespace graph_core::frames {
enum class Status {ok,unavailable,invalid_argument,incompatible_contract,buffer_too_small,
    exhausted,overflow,would_block,disconnected,malformed,unsupported_version};
enum class DType {Int8,UInt8,Int16,UInt16,Int32,UInt32,Int64,UInt64,Float32,Float64};
enum class Rank {Scalar,Vector,Matrix};
enum class Semantic {Scalar,PCM,Window,Windowed,SpectrumMagnitude,MelEnergy,History,Numeric};
enum class Axis {None,Sample,Bin,Band,Time,Declared,Component};
enum class Quantity {Unspecified,Amplitude,SpectrumMagnitude,MelEnergy,FilledFrameCount,Packet,
    SpectrumComplex,SpectrumReal,SpectrumImaginary,SpectrumPhase,SpectrumPeakAmplitude,SpectrumPower,
    SpectrumPsd,SpectrumAmplitudeDb,SpectrumPowerDb,SpectrumPsdDb,BroadbandEnergy,BroadbandPower,
    BroadbandRms,BroadbandMaximum,SpectralFlux,NoteSalience,SpectrumRmsAmplitude,SpectrumBinPower,
    SpectrumWindowScaledMagnitude,BroadbandBinPowerSum,BroadbandBinPowerMean,BroadbandBinPowerRms,
    BroadbandBinPowerMaximum,BroadbandBinPowerFlux};
enum class NumericUnit {Unspecified,NormalizedAmplitude,RawAmplitude,Frames,Hertz,Seconds,Values,
    Radians,SquaredAmplitude,SquaredAmplitudePerHertz,Decibels};
enum class ValueDomain {FiniteOnly,AnyIeee};
enum class StorageEncoding {Native,FixedLittleEndian,FixedBigEndian,PackedSigned24LE,PackedSigned24BE};
enum class BitPlacement {LeastSignificant,MostSignificant};
enum class ChannelLayout {Planar,Interleaved};
enum class Normalization {None,SignedUnit,UnsignedUnit,FloatUnit};
enum class CoordinateMode {None,Regular,ExplicitFloat64LE};
struct Ratio {
    std::int64_t numerator=0;
    std::uint64_t denominator=1;
    bool operator==(const Ratio&) const=default;
};
struct ExtentBounds {std::uint64_t minimum=1,maximum=1;};
struct ShapeContract {
    Rank rank=Rank::Scalar;
    std::array<Axis,2> axes{Axis::None,Axis::None};
    std::array<ExtentBounds,2> extents{};
};
struct RepresentationContract {
    StorageEncoding encoding=StorageEncoding::Native;
    std::uint8_t valid_bits=0;
    BitPlacement placement=BitPlacement::LeastSignificant;
    ChannelLayout layout=ChannelLayout::Planar;
    Normalization normalization=Normalization::None;
    std::size_t alignment=1;
};
struct AxisCoordinates {
    CoordinateMode mode=CoordinateMode::None;
    NumericUnit unit=NumericUnit::Unspecified;
    Ratio origin{},step{};
};
struct ClockContract {std::string_view domain;Ratio tick_seconds{1,1};std::uint32_t sample_rate=0;};
struct NumericContract {
    DType dtype=DType::Float32;
    ShapeContract shape;
    Semantic semantic=Semantic::Scalar,history_element=Semantic::Numeric;
    Quantity quantity=Quantity::Unspecified;
    NumericUnit unit=NumericUnit::Unspecified;
    std::span<const std::uint32_t> channel_order;
    RepresentationContract representation;
    std::array<AxisCoordinates,2> coordinates{};
    ClockContract clock;
};
struct StructuredContract {std::string_view schema;std::uint32_t version=0;std::string_view encoding;ExtentBounds payload_bytes;};
using DataContract=std::variant<NumericContract,StructuredContract>;
struct Limits {
    std::size_t max_planes=0,max_elements=0,max_payload_bytes=0,max_metadata_bytes=0,
        max_string_bytes=0,max_coordinate_bytes=0;
};
struct PlaneLayout {std::size_t offset=0;std::array<std::size_t,2> stride_bytes{};};
class PlaneLayouts {
public:
    using Reader=PlaneLayout (*)(const void*,std::size_t) noexcept;
    PlaneLayouts()=default;
    PlaneLayouts(std::span<const PlaneLayout> entries) noexcept;
    PlaneLayouts(const void* entries,std::size_t count,Reader reader) noexcept
        :entries_(entries),count_(entries && reader?count:0),reader_(reader){}
    std::size_t size() const noexcept {return count_;}
    bool empty() const noexcept {return count_==0;}
    PlaneLayout operator[](std::size_t index) const noexcept {return reader_(entries_,index);}
private:
    const void* entries_=nullptr;
    std::size_t count_=0;
    Reader reader_=nullptr;
};
struct CoordinateView {std::array<std::span<const std::byte>,2> axes;};
struct RingRows {std::size_t capacity=0,oldest=0;std::span<const std::byte> silence_mask;};
struct NumericView {
    std::optional<NumericContract> contract;
    std::span<const std::byte> storage;
    PlaneLayouts planes;
    std::array<std::size_t,2> actual{1,1};
    RingRows ring;
    CoordinateView coordinates;
    bool semantic_silence=false;
};
struct StructuredView {std::optional<StructuredContract> contract;std::span<const std::byte> bytes;};
struct Stamp {
    std::uint64_t sequence=0,generation=0,epoch=0,graph_revision=0,source_sequence=0,producer_epoch=0;
    std::int64_t timestamp_ticks=0;
    std::string_view stream_id;
    bool available=true,discontinuity=false;
    std::int64_t sample_begin=0;
    std::uint64_t sample_count=0,latency_samples=0;
    bool has_sample_interval=false;
    Ratio latency_seconds{};
    bool frequency_dependent_latency=false;
};
// Payload, coordinate, layout and text views borrow the caller's owner.
// The optional contracts themselves are copied when the view is returned.
struct View {Stamp stamp;std::variant<NumericView,StructuredView> payload;};
using Number=std::variant<std::int64_t,std::uint64_t,float,double>;

class Pool;
class OwnedFrame {
public:
    OwnedFrame() noexcept;
    OwnedFrame(const OwnedFrame&) noexcept;
    OwnedFrame(OwnedFrame&&) noexcept;
    OwnedFrame& operator=(const OwnedFrame&) noexcept;
    OwnedFrame& operator=(OwnedFrame&&) noexcept;
    ~OwnedFrame();
    explicit operator bool() const noexcept;
    View view() const noexcept;
    OwnedFrame with_discontinuity() const noexcept;
    std::optional<Number> number(std::size_t plane,std::size_t row=0,std::size_t column=0) const noexcept;
    Status read_number(std::size_t plane,std::size_t row,std::size_t column,Number&) const noexcept;
private:
    friend struct InternalFrameAccess;
    // Preserve the 32-bit frame footprint used by embedded delivery queues.
    static constexpr std::size_t storage_bytes=sizeof(void*)>4?576:512;
    alignas(std::max_align_t) std::array<std::byte,storage_bytes> storage_;
};

struct RetentionRequirements {std::size_t payload_bytes=0,metadata_bytes=0,metadata_alignment=0;};
// The pool owns preallocated slots. It must outlive its frames.
class Pool {
public:
    Pool(std::size_t slots,Limits);
    Pool(std::size_t slots,Limits,std::size_t payload_capacity,std::size_t metadata_capacity);
    ~Pool();
    Pool(const Pool&)=delete;
    Pool& operator=(const Pool&)=delete;
    static std::optional<std::size_t> reservation_bytes(std::size_t slots,Limits) noexcept;
    std::size_t reserved_bytes() const noexcept;
    bool empty() const noexcept;
    Status retain(const View&,OwnedFrame&) noexcept;
private:
    friend struct InternalFrameAccess;
    struct Impl;
    Impl* impl_;
};
Status retention_requirements(const View&,const Limits&,RetentionRequirements&) noexcept;
}
