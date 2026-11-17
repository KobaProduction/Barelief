// SPDX-License-Identifier: MIT
#include <mir_native_runtime/execution.h>
#include "validation.h"
#include <algorithm>
namespace mir_native_runtime {
Error Session::validate_inputs(std::span<const NamedValue> inputs,Event event) const {
    if(!processor_)return detail::error(Code::InvalidArgument,"native session is not open");
    if(closed_ || (description_.mode==Mode::IndependentBatch && consumed_))return detail::error(Code::Closed,"explicit recreation required");
    if(event!=Event::Continue && event!=Event::BatchComplete && event!=Event::EndOfStream)return detail::error(Code::InvalidArgument,"unknown native event");
    if(description_.mode==Mode::IndependentBatch && event==Event::Continue)return detail::error(Code::InvalidArgument,"batch requires complete native input");
    if(inputs.empty() && event==Event::EndOfStream && description_.mode==Mode::ContinuingStream)return {};
    return detail::input_records(inputs,description_.inputs,limits_.max_input_elements);
}
Error Session::validate_outputs(const std::vector<Output>& outputs) const {return detail::output_records(outputs,description_.outputs,limits_.max_output_elements);}
Error Session::initialize(std::shared_ptr<const Factory> factory,MethodDescription description,const Settings& settings,Limits limits) {
    if(description.inputs.size()>limits.max_ports || description.outputs.size()>limits.max_ports)return detail::error(Code::InvalidArgument,"native port count exceeds transport limit");
    auto processor=factory->create(description.kind,settings);
    if(!processor)return detail::error(Code::InternalError,"native factory returned null");
    factory_=std::move(factory);processor_=std::move(processor);description_=std::move(description);settings_=settings;limits_=limits;return {};
}
Result Session::execute(std::span<const NamedValue> inputs,Event event,signal_contracts::FrameStamp stamp) {
    Result result;result.stamp=Stamp(stamp);result.event=event;result.error=validate_inputs(inputs,event);
    if(result.error.code==Code::Ok){
        const bool close_only=inputs.empty() && event==Event::EndOfStream && description_.mode==Mode::ContinuingStream;
        consumed_=true;closed_=event==Event::EndOfStream;
        try{
            result.outputs=processor_->process(inputs,event);
            result.error=close_only && result.outputs.empty()?Error{}:validate_outputs(result.outputs);
        }catch(...){result.error=detail::current_exception();}
        if(result.error.code!=Code::Ok)result.outputs.clear();
    }
    if(observer_)observer_(context_,description_,result);
    return result;
}
Error Session::reset_native() {
    if(!processor_ || description_.native_reset==NativeReset::Unsupported)return {Code::InvalidArgument,{},"native reset is unavailable"};
    try{processor_->reset_native();closed_=false;return {};}
    catch(...){return detail::current_exception();}
}
Error Session::recreate() {
    if(!factory_)return {Code::InvalidArgument,{},"native session is not open"};
    try{
        auto next=factory_->create(description_.kind,settings_);
        if(!next)return {Code::InternalError,{},"native factory returned null"};
        processor_=std::move(next);consumed_=false;closed_=false;return {};
    }catch(...){return detail::current_exception();}
}
}
