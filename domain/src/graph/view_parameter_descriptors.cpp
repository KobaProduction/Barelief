#include "parameter_sets.h"
#include <limits>
namespace domain::detail {
namespace {
constexpr ParameterDescriptor frequency_view[]{
        {"channel",C::Presentation,V::Integer,0,2,0,{}},{"merge",C::Presentation,V::Integer,0,2,2,{}}};
constexpr ParameterSet sets[]{
    {NodeKind::FFTView,frequency_view},
};
}
std::span<const ParameterDescriptor> view_parameter_descriptors(NodeKind kind) noexcept {
    return find_parameters(sets,kind);
}
}
