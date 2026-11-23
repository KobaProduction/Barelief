#pragma once
#include <graph_core/frame.h>

namespace domain {class OwnedProcessingContract;struct ProcessingAdmissionLimits;}
namespace graph_core::frames {
// The description borrows strings and ordered channels from the graph owner.
DataContract describe(const domain::OwnedProcessingContract&) noexcept;
Limits frame_limits(const domain::ProcessingAdmissionLimits&) noexcept;
Status own_contract(const DataContract&,const Limits&,std::size_t max_owned_bytes,
                    domain::OwnedProcessingContract&) noexcept;
bool same_contract(const DataContract&,const DataContract&) noexcept;
bool same_physical_contract(const DataContract&,const DataContract&) noexcept;
bool same_numeric_storage(const NumericContract&,const NumericContract&) noexcept;
Status storage_width(const NumericContract&,std::size_t&) noexcept;
struct DTypeDescriptor {DType type;std::uint8_t bytes,alignment;bool signed_value,ieee;};
std::span<const DTypeDescriptor> dtype_descriptors() noexcept;
Status validate_contract(const DataContract&,const Limits&) noexcept;
std::uint64_t unsigned_silence(const NumericContract&) noexcept;
}
