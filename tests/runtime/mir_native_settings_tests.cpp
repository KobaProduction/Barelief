// SPDX-License-Identifier: MIT
#include <mir_native_runtime/settings.h>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
namespace {
namespace rt=mir_native_runtime;
void check(bool condition,int line){if(!condition){std::fprintf(stderr,"native setting check %d\n",line);std::exit(1);}}
#define CHECK(x) check(bool(x),__LINE__)
void lookup(){
    rt::Settings values{{"enabled",true},{"label",std::string("raw")},{"zero",float(0)}};
    CHECK(!rt::find_setting(values,"absent"));
    CHECK(rt::find_setting(values,"enabled") && rt::setting_if<bool>(values,"enabled") && *rt::setting_if<bool>(values,"enabled"));
    CHECK(!rt::setting_if<float>(values,"enabled") && !rt::setting_if<bool>(values,"absent"));
    CHECK(*rt::setting_if<std::string>(values,"label")=="raw");
}
void conversions(){
    double number=17;const std::array<rt::Value,4> native{float(-.5),double(1e-12),std::int32_t(INT32_MIN),std::int64_t(INT64_MAX)};
    for(const auto& value:native)CHECK(rt::scalar_as_double(value,number));
    CHECK(number==double(INT64_MAX));
    CHECK(!rt::scalar_as_double(true,number) && number==double(INT64_MAX));
    CHECK(!rt::scalar_as_double(std::uint32_t(7),number));
    CHECK(rt::scalar_as_double(std::numeric_limits<double>::infinity(),number) && std::isinf(number));
    CHECK(rt::scalar_as_double(std::numeric_limits<float>::quiet_NaN(),number) && std::isnan(number));
    std::int64_t integer=17;CHECK(rt::signed_integer(std::int64_t(INT64_MIN),integer) && integer==INT64_MIN);
    CHECK(!rt::signed_integer(double(1),integer) && integer==INT64_MIN);
}
void optional_values(){
    std::optional<double> output=17;
    CHECK(rt::optional_scalar_as_double(rt::None{},output) && !output);
    CHECK(rt::optional_scalar_as_double(float(-0.),output) && output && std::signbit(*output));
    CHECK(!rt::optional_scalar_as_double(std::string("None"),output) && output && std::signbit(*output));
}
}
int main(){lookup();conversions();optional_values();std::puts("MIT native Settings lookup/exact types, explicit signed/scalar/None conversions, IEEE and atomic rejection PASS");}
