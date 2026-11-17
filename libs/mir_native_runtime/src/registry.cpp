// SPDX-License-Identifier: MIT
#include <mir_native_runtime/registry.h>
#include "validation.h"
#include <algorithm>
namespace mir_native_runtime {
Error Registry::create(std::span<const Registration> registrations,std::shared_ptr<const Registry>& output) {
    try{
        auto next=std::make_shared<Registry>();
        for(const auto& registration:registrations){
            if(!registration.factory)return {Code::InvalidArgument,{},"null native factory"};
            if(std::any_of(next->entries_.begin(),next->entries_.end(),[&](const auto& e){return e.description.kind==registration.kind;}))
                return {Code::InvalidArgument,{},"duplicate native kind"};
            auto description=registration.factory->describe(registration.kind);
            if(description.kind!=registration.kind || !detail::valid_description(description))return {Code::InvalidArgument,{},"invalid native description"};
            next->entries_.push_back({std::move(description),registration.factory});
        }
        output=std::move(next);return {};
    }catch(...){return detail::current_exception();}
}
std::vector<MethodDescription> Registry::catalogue() const {
    std::vector<MethodDescription> result;
    for(const auto& entry:entries_)result.push_back(entry.description);
    return result;
}
Error Registry::open(std::string_view kind,const Settings& settings,Limits limits,Session& output) const {
    const auto entry=std::find_if(entries_.begin(),entries_.end(),[&](const auto& e){return e.description.kind==kind;});
    if(entry==entries_.end())return detail::error(Code::UnknownKind,"native kind is not registered");
    try{
        auto description=entry->factory->describe(kind,settings);
        if(description.kind!=kind || !detail::valid_description(description))return detail::error(Code::InvalidArgument,"invalid qualified native schema");
        Session next;const auto status=next.initialize(entry->factory,std::move(description),settings,limits);
        if(status.code!=Code::Ok)return status;
        output=std::move(next);return {};
    }catch(...){return detail::current_exception();}
}
}
