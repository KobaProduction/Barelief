// SPDX-License-Identifier: MIT
#pragma once
#include <mir_native_runtime/value.h>
#include <dataflow_runtime/numeric_operation.h>
#include <signal_contracts/data_frame.h>
#include <memory>
#include <stdexcept>
namespace mir_native_runtime {
using Mode=dataflow_runtime::NumericOperationMode;
using Event=dataflow_runtime::NumericOperationEvent;
// DelegateOnly makes no fresh-state promise (some original reset methods are no-ops).
enum class NativeReset {Unsupported,DelegateOnly};
struct PortDescription {
    std::string name;ValueType type;
    // Outputs only: explicit native alternatives. Empty preserves exact type.
    // A union never makes a required named port optional; None is explicit.
    std::vector<ValueType> allowed_types{};
};
// Borrowed schema/export view, valid while the descriptor remains alive.
inline std::span<const ValueType> admitted_output_types(const PortDescription& port) noexcept {
    return port.allowed_types.empty()?std::span<const ValueType>(&port.type,1):std::span<const ValueType>(port.allowed_types);
}
struct MethodDescription {
    std::string kind,library,source_name,revision;
    std::vector<PortDescription> inputs,outputs;
    Mode mode=Mode::IndependentBatch;
    NativeReset native_reset=NativeReset::Unsupported;
};
// Family owns source error translation; the common layer has no private-source includes.
class SourceError:public std::runtime_error {
public:
    SourceError(std::string source_class,std::string message):std::runtime_error(std::move(message)),source_class_(std::move(source_class)){}
    const std::string& source_class() const noexcept {return source_class_;}
private:
    std::string source_class_;
};
class Processor {
public:
    virtual ~Processor()=default;
    // Cold/batch execution MAY allocate. The complete named input set is passed
    // once; family scheduling/EOF behavior stays native, with no implicit padding.
    // An empty EOF is an explicit transport close, not a synthetic source frame.
    virtual std::vector<Output> process(std::span<const NamedValue>,Event)=0;
    virtual void reset_native()=0;
};
class Factory {
public:
    virtual ~Factory()=default;
    // Exact registered kind only. No discovery claim from source-catalogue membership.
    virtual MethodDescription describe(std::string_view kind) const=0;
    // Qualified schema for native options such as HPSS masks/dtype promotion.
    // Catalogue describes defaults; execution always validates this actual schema.
    virtual MethodDescription describe(std::string_view kind,const Settings&) const {return describe(kind); }
    virtual std::unique_ptr<Processor> create(std::string_view kind,const Settings&) const=0;
};
enum class Code {Ok,UnknownKind,InvalidArgument,Closed,SourceRejected,AllocationFailure,InternalError};
struct Error {Code code=Code::Ok;std::string source_class,message;};
struct Limits {std::size_t max_input_elements=0,max_output_elements=0,max_ports=0;};
// Owns string metadata; view() is borrowed only while this object is alive.
class Stamp {
public:
    explicit Stamp(signal_contracts::FrameStamp value={}):value_(value),stream_(value.stream_id){value_.stream_id={};}
    signal_contracts::FrameStamp view() const noexcept {auto v=value_;v.stream_id=stream_;return v;}
private:
    signal_contracts::FrameStamp value_;
    std::string stream_;
};
struct Result {Error error;Stamp stamp;Event event=Event::Continue;std::vector<Output> outputs;};
using Observation=void (*)(void*,const MethodDescription&,const Result&);
// Synchronous cold session. Callers serialize access. No hot-path, clone,
// bounded native scratch-memory or graph execution guarantee is implied.
class Session {
public:
    Session()=default;
    Session(Session&&) noexcept=default;Session& operator=(Session&&) noexcept=default;
    Session(const Session&)=delete;Session& operator=(const Session&)=delete;
    Result execute(std::span<const NamedValue>,Event,signal_contracts::FrameStamp={});
    Error reset_native();
    Error recreate(); // New C++ source lifetime, deliberately distinct from native reset.
    const MethodDescription& description() const noexcept {return description_;}
    void observe(Observation callback,void* context=nullptr) noexcept {observer_=callback;context_=context;}
private:
    friend class Registry;
    Error initialize(std::shared_ptr<const Factory>,MethodDescription,const Settings&,Limits);
    Error validate_inputs(std::span<const NamedValue>,Event) const;
    Error validate_outputs(const std::vector<Output>&) const;
    std::shared_ptr<const Factory> factory_;
    std::unique_ptr<Processor> processor_;
    MethodDescription description_;
    Settings settings_;
    Limits limits_;
    bool consumed_=false,closed_=false;
    Observation observer_=nullptr;void* context_=nullptr;
};
}
