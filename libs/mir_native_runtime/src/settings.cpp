// SPDX-License-Identifier: MIT
#include <mir_native_runtime/settings.h>
namespace mir_native_runtime {
namespace {
template<class Source,class Destination> bool scalar(const Value& value,Destination& output) noexcept {
    const auto* item=std::get_if<Source>(&value);
    if(!item)return false;
    output=static_cast<Destination>(*item);return true;
}
}
const Value* find_setting(const Settings& settings,std::string_view name) noexcept {
    for(const auto& [key,value]:settings)if(key==name)return &value;
    return nullptr;
}
bool scalar_as_double(const Value& value,double& output) noexcept {
    return scalar<float>(value,output) || scalar<double>(value,output) ||
        scalar<std::int32_t>(value,output) || scalar<std::int64_t>(value,output);
}
bool signed_integer(const Value& value,std::int64_t& output) noexcept {
    return scalar<std::int32_t>(value,output) || scalar<std::int64_t>(value,output);
}
bool optional_scalar_as_double(const Value& value,std::optional<double>& output) noexcept {
    if(std::holds_alternative<None>(value)){output.reset();return true;}
    double next=0;if(!scalar_as_double(value,next))return false;
    output=next;return true;
}
}
