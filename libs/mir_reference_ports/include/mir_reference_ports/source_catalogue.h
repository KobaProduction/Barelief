#pragma once
#include <cstddef>
#include <span>
#include <string_view>

namespace mir_reference_ports {
enum class SourceLibrary { Aubio, Gist, LibXtract, RubberBand, Essentia, Librosa, Libfmp, Silvet, NnlsChroma };
struct SourcePin {
    SourceLibrary library;
    std::string_view slug, repository, revision;
};
struct ReferenceGroup {
    unsigned number;
    SourceLibrary library;
    std::string_view name;
};
// The approved source scope is metadata, never a claim of implementation,
// factory support, numerical parity, or independent acceptance.
std::span<const SourcePin> source_pins() noexcept;
const SourcePin* source_pin(SourceLibrary) noexcept;
std::span<const ReferenceGroup> reference_groups() noexcept;
bool valid_operation_kind(SourceLibrary, std::string_view) noexcept;
}
