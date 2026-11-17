// SPDX-License-Identifier: GPL-2.0-or-later
#include "binding.h"
#include <cmath>
namespace mir_e_native {
double double_scalar(const rt::Settings& settings,std::string_view name,double fallback) {
    const auto* value=rt::find_setting(settings,name);if (!value) return fallback;
    double result=0;if (!rt::scalar_as_double(*value,result)) throw std::invalid_argument("native scalar setting "+std::string(name));
    return result;
}
float scalar(const rt::Settings& settings,std::string_view name,float fallback) {return float(double_scalar(settings,name,fallback));}
float chordino_sample_rate(const rt::Settings& settings) {
    const float rate=scalar(settings,"sampleRate",44100);
    if (!std::isfinite(rate) || double(rate)<INT32_MIN || double(rate)>INT32_MAX)
        throw rt::SourceError("SourceUndefinedDomain","NNLS sample rate has undefined source integer conversion");
    return rate;
}
std::int64_t integer(const rt::Settings& settings,std::string_view name,std::int64_t fallback) {
    const auto* value=rt::find_setting(settings,name);if (!value) return fallback;
    std::int64_t result=0;if (!rt::signed_integer(*value,result)) throw std::invalid_argument("native signed integer setting "+std::string(name));
    return result;
}
bool boolean(const rt::Settings& settings,std::string_view name,bool fallback) {
    const auto* value=rt::find_setting(settings,name);if (!value) return fallback;
    const auto* result=std::get_if<bool>(value);if (!result) throw std::invalid_argument("native Boolean setting "+std::string(name));
    return *result;
}
std::string text(const rt::Settings& settings,std::string_view name,std::string fallback) {
    const auto* value=rt::find_setting(settings,name);if (!value) return fallback;
    const auto* result=std::get_if<std::string>(value);if (!result) throw std::invalid_argument("native string setting "+std::string(name));
    return *result;
}
std::size_t size_setting(const rt::Settings& settings,std::string_view name,std::size_t fallback) {
    auto value=integer(settings,name,std::int64_t(fallback));
    if (value<0 || std::uint64_t(value)>std::numeric_limits<std::size_t>::max()) throw std::invalid_argument("native size setting "+std::string(name));
    return std::size_t(value);
}
mir_source_time::SourceRealTime timestamp(std::span<const rt::NamedValue> values) {
    return {input<std::int32_t>(values,"timestampSec"),input<std::int32_t>(values,"timestampNsec")};
}
}
