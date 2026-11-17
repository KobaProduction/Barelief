// SPDX-License-Identifier: AGPL-3.0-or-later
#include "essentia_schema.h"
namespace mir_native_execution {
namespace {
namespace d=essentia_detail;
namespace rt=mir_native_runtime;namespace es=mir_reference_ports::essentia;
class Processor final:public rt::Processor {
    rt::MethodDescription description_;
    std::unique_ptr<es::NativeProcessor> source_;
    std::vector<rt::Output> capture() const {
        std::vector<rt::Output> result;
        for(const auto& port:description_.outputs) {
            const auto value=source_->output(port.name);
            result.push_back({port.name,std::visit([](const auto& item)->rt::Value{return item;},value),{}});
        }
        return result;
    }
public:
    Processor(rt::MethodDescription description,const rt::Settings& settings,const es::ExecutionOptions& options)
        :description_(std::move(description)),source_(es::make_processor(description_.source_name,d::parameters(settings),options)) {}
    std::vector<rt::Output> process(std::span<const rt::NamedValue> inputs,rt::Event event) override {
        if(inputs.empty() && event==rt::Event::EndOfStream)return {};
        try {
            for(const auto& input:inputs)source_->set_input(input.name,d::input_value(input.value));
            source_->compute();return capture();
        }catch(const std::bad_alloc&){throw;}
        catch(const rt::SourceError&){throw;}
        catch(const std::exception& error){throw rt::SourceError("EssentiaException",error.what());}
    }
    void reset_native() override {source_->reset();}
};
class Factory final:public rt::Factory {
    es::ExecutionOptions options_;
public:
    explicit Factory(es::ExecutionOptions options):options_(std::move(options)){}
    rt::MethodDescription describe(std::string_view kind) const override {return describe(kind,{});}
    rt::MethodDescription describe(std::string_view kind,const rt::Settings& settings) const override {
        try{return d::describe(d::method(kind),d::parameters(settings),options_);}
        catch(const std::bad_alloc&){throw;}
        catch(const rt::SourceError&){throw;}
        catch(const std::exception& error){throw rt::SourceError("EssentiaException",error.what());}
    }
    std::unique_ptr<rt::Processor> create(std::string_view kind,const rt::Settings& settings) const override {
        try {
            if(!d::method(kind).executable)
                throw rt::SourceError("EssentiaUnavailable","The source execution contract is held");
            return std::make_unique<Processor>(describe(kind,settings),settings,options_);
        }
        catch(const std::bad_alloc&){throw;}
        catch(const rt::SourceError&){throw;}
        catch(const std::exception& error){throw rt::SourceError("EssentiaException",error.what());}
    }
};
}
std::shared_ptr<const mir_native_runtime::Factory> make_essentia_reference_factory(es::ExecutionOptions options) {
    return std::make_shared<Factory>(std::move(options));
}
std::vector<mir_native_runtime::Registration> essentia_reference_registrations(std::shared_ptr<const mir_native_runtime::Factory> factory) {
    std::vector<mir_native_runtime::Registration> result;
    for(const auto& method:d::methods()) {
        if(method.executable)result.push_back({method.kind,factory});
    }
    return result;
}
}
