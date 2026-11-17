// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <mir_native_runtime/registry.h>
#include <mir_native_runtime/settings.h>
#include <algorithm>
#include <climits>
#include <span>
#include <string_view>
namespace mir_classical_bindings::detail {
using namespace mir_native_runtime;
// All four B source APIs consume complete frames and have no flush API.
// Empty transport EOF closes the session without inventing a source frame.
class FrameProcessorWithoutFlush:public mir_native_runtime::Processor {
public:
    std::vector<Output> process(std::span<const NamedValue> values,Event event) final {
        if(values.empty() && event==Event::EndOfStream)return {};return advance(values,event);
    }
private:virtual std::vector<Output> advance(std::span<const NamedValue>,Event)=0;
};
[[noreturn]] inline void reject(std::string message){throw SourceError("native_argument",std::move(message));}
template<class T> const T& input(std::span<const NamedValue> values,std::string_view name){
    for(const auto& item:values)if(item.name==name){if(auto* result=std::get_if<T>(&item.value))return *result;reject("input dtype: "+std::string(name));}
    reject("missing input: "+std::string(name));
}
template<class T> T setting(const Settings& values,const char* name,T fallback){
    auto it=values.find(name);if(it==values.end())return fallback;if(auto* result=std::get_if<T>(&it->second))return *result;reject("setting dtype: "+std::string(name));
}
template<class T> T required_setting(const Settings& values,const char* name){auto it=values.find(name);if(it==values.end())reject("missing source constructor setting: "+std::string(name));if(auto* result=std::get_if<T>(&it->second))return *result;reject("setting dtype: "+std::string(name));}
inline std::uint32_t source_unsigned(const Settings& values,const char* name){
    auto it=values.find(name);if(it==values.end())reject("missing source constructor setting: "+std::string(name));
    if(auto* value=std::get_if<std::uint32_t>(&it->second))return *value;
    if(auto* value=std::get_if<std::int32_t>(&it->second);value && *value>=0)return std::uint32_t(*value);reject("unsigned source setting required: "+std::string(name));
}
inline std::uint32_t source_flag(const Settings& values,const char* name,std::uint32_t fallback){
    auto* found=mir_native_runtime::find_setting(values,name);if(!found)return fallback;
    if(auto* value=std::get_if<std::uint32_t>(found))return *value;
    if(auto* value=std::get_if<bool>(found))return *value?1u:0u;
    reject("source unsigned flag required: "+std::string(name));
}
inline int positive(const Settings& s,const char* name,int fallback){int value=setting<std::int32_t>(s,name,fallback);if(value<1)reject("positive setting required: "+std::string(name));return value;}
inline void size_is(std::size_t actual,std::size_t expected){if(actual!=expected)reject("source input extent mismatch");}
inline std::string_view suffix(std::string_view kind,std::string_view prefix){if(!kind.starts_with(prefix))reject("unknown source kind");return kind.substr(prefix.size());}
inline Output scalar(std::string name,Value value){return {std::move(name),std::move(value),{}};}
template<class T> Output indexed(std::string name,std::vector<T> values,std::string unit="index"){
    Axis axis{"index",std::move(unit),{}};axis.coordinates.resize(values.size());for(std::size_t i=0;i<values.size();++i)axis.coordinates[i]=double(i);
    return {std::move(name),std::move(values),{std::move(axis)}};
}
inline MethodDescription description(std::string_view kind,std::string library,std::string source,std::string revision,std::vector<PortDescription> inputs,std::vector<PortDescription> outputs,bool stateful=false,bool reset=false){
    return {std::string(kind),std::move(library),std::move(source),std::move(revision),std::move(inputs),std::move(outputs),stateful?Mode::ContinuingStream:Mode::IndependentBatch,reset?NativeReset::DelegateOnly:NativeReset::Unsupported};
}
inline std::vector<Registration> registrations(std::shared_ptr<const Factory> factory,std::span<const std::string_view> kinds){
    std::vector<Registration> result;result.reserve(kinds.size());for(auto kind:kinds)result.push_back({std::string(kind),factory});return result;
}
}
