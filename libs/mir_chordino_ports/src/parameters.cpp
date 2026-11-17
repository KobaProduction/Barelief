// SPDX-License-Identifier: GPL-2.0-or-later
// NNLSBase source setParameter/getParameter semantics, pin4c5f214a.
#include "mir_chordino_ports/spectral_stages.h"
#include <array>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <limits>
namespace mir_chordino_ports {
namespace {
struct Field {std::string_view name;float ChromaSettings::*value;};
constexpr std::array fields{Field{"useNNLS",&ChromaSettings::use_nnls},Field{"whitening",&ChromaSettings::whitening},
    Field{"s",&ChromaSettings::shape},Field{"rollon",&ChromaSettings::rollon},Field{"boostn",&ChromaSettings::boost_no_chord},
    Field{"chromanormalize",&ChromaSettings::normalization},Field{"usehartesyntax",&ChromaSettings::harte_syntax}};
float nnls_parameter(float value) {
    if (!std::isfinite(value) || double(value)<std::numeric_limits<int>::min() || double(value)>std::numeric_limits<int>::max())
        throw std::domain_error("source useNNLS Float32-to-int conversion is undefined");
    return float(int(value));
}
}
void set_parameter(ChromaSettings& settings,std::string_view name,float value) {
    if (name=="tuningmode") {settings.local_tuning=bool(value);return;}
    const auto found=std::find_if(fields.begin(),fields.end(),[&](const auto& field){return field.name==name;});
    if (found!=fields.end()) settings.*(found->value)=name=="useNNLS"?nnls_parameter(value):value;
    // Source preset setter is commented out; unknown identifiers are also no-ops.
}
float get_parameter(const ChromaSettings& settings,std::string_view name) {
    if (name=="tuningmode") return settings.local_tuning?1.f:0.f;
    const auto found=std::find_if(fields.begin(),fields.end(),[&](const auto& field){return field.name==name;});
    return found==fields.end()?0.f:settings.*(found->value);
}
}
