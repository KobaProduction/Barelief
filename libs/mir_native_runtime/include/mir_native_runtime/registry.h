// SPDX-License-Identifier: MIT
#pragma once
#include <mir_native_runtime/execution.h>
namespace mir_native_runtime {
struct Registration {std::string kind;std::shared_ptr<const Factory> factory;};
class Registry {
public:
    // Atomic replacement; validates exact ownership, descriptor and port grammar.
    static Error create(std::span<const Registration>,std::shared_ptr<const Registry>&);
    std::vector<MethodDescription> catalogue() const;
    Error open(std::string_view kind,const Settings&,Limits,Session&) const;
private:
    struct Entry {MethodDescription description;std::shared_ptr<const Factory> factory;};
    std::vector<Entry> entries_;
};
}
