// SPDX-License-Identifier: GPL-2.0-or-later
#include "binding.h"
#include <mir_reference_ports/source_catalogue.h>
namespace mir_e_native {
namespace {
using Type=rt::ValueType;
using Ports=std::vector<rt::PortDescription>;
bool streaming(Operation operation) {
    return operation<=Operation::TuningPcm || operation==Operation::Cqt || operation==Operation::Em
        || operation==Operation::Resampler || operation==Operation::Compressor || operation==Operation::LogSpectrum;
}
bool resettable(Operation operation) {return operation<=Operation::TuningPcm || operation==Operation::Compressor || operation==Operation::LogSpectrum;}
bool source_shifts(const rt::Settings& settings) {return boolean(settings,"useShifts",source_mode(settings)==1);}
Ports pipeline_inputs(Operation operation) {
    bool pcm=operation==Operation::Silvet || operation==Operation::NnlsPcm || operation==Operation::ChordinoPcm || operation==Operation::TuningPcm;
    return {{pcm?"pcm":"spectrum",Type::Float32Vector},{"timestampSec",Type::Int32},{"timestampNsec",Type::Int32}};
}
Ports numeric_inputs(Operation operation) {
    switch (operation) {
    case Operation::Nnls:return {{"matrix",Type::Float32Vector},{"rows",Type::Int32},{"columns",Type::Int32},{"target",Type::Float32Vector}};
    case Operation::Whiten:return {{"spectrum",Type::Float32Vector},{"normalizedTuning",Type::Float32}};
    case Operation::Dictionary:return {{"dictionary",Type::Utf8},{"boostNoChord",Type::Float32},{"harteSyntax",Type::Float32}};
    case Operation::Decoder:return {{"observation",Type::Float64Matrix}};
    case Operation::LogSpectrum:return {{"spectrum",Type::Float32Vector}};
    default:return {{"spectrum",Type::Float32Vector}};
    }
}
Ports numeric_outputs(Operation operation) {
    switch (operation) {
    case Operation::Nnls:return {{"activation",Type::Float32Vector},{"dual",Type::Float32Vector},{"residual",Type::Float32},{"mode",Type::Int32}};
    case Operation::LogSpectrum:return {{"spectrum",Type::Float32Vector},{"localTuning",Type::Float32},{"globalTuning",Type::Float32}};
    case Operation::Whiten:return {{"spectrum",Type::Float32Vector}};
    case Operation::Chroma:return {{"semitone",Type::Float32Vector},{"treble",Type::Float32Vector},{"bass",Type::Float32Vector},{"both",Type::Float32Vector}};
    case Operation::Dictionary:return {{"labels",Type::Utf8Vector},{"profiles",Type::Float32Matrix},{"notes",Type::Int32Matrix}};
    case Operation::Salience:return {{"probability",Type::Float64Vector}};
    default:return {{"path",Type::Int32Vector},{"delta",Type::Float64Vector},{"change",Type::Float32Vector},{"logLikelihood",Type::Float32Vector},{"scale",Type::Float64Vector}};
    }
}
}
Ports stage_inputs(Operation operation) {
    if (operation<=Operation::TuningPcm) return pipeline_inputs(operation);
    switch (operation) {
    case Operation::Cqt:case Operation::Resampler:case Operation::Window:return {{"samples",Type::Float64Vector}};
    case Operation::Em:return {{"column",Type::Float64Vector}};
    case Operation::Templates:return {{"request",Type::None}};
    case Operation::Compressor:return {{"samples",Type::Float32Vector}};
    default:return numeric_inputs(operation);
    }
}
Ports stage_outputs(Operation operation,const rt::Settings& settings) {
    if (operation<=Operation::TuningPcm) return {{"features",Type::EventGroups}};
    switch (operation) {
    case Operation::Cqt:return {{"spectrogram",Type::Float64Matrix}};
    case Operation::Em:return {{"pitches",Type::Float32Vector},{"estimate",Type::Float32Vector},{"sources",Type::Float32Matrix},{"shifts",source_shifts(settings)?Type::Float32Matrix:Type::None}};
    case Operation::Templates:return {{"name",Type::Utf8},{"models",Type::Float32Matrix},{"noteBounds",Type::Int32Matrix},{"polyphony",Type::Int32},{"threshold",Type::Float32}};
    case Operation::Resampler:return {{"samples",Type::Float64Vector},{"latency",Type::Int32}};
    case Operation::Compressor:return {{"samples",Type::Float32Vector},{"gain",Type::Float32}};
    case Operation::Window:return {{"samples",Type::Float64Vector},{"coefficients",Type::Float64Vector}};
    default:return numeric_outputs(operation);
    }
}
rt::MethodDescription description(const Entry& entry,const rt::Settings& settings) {
    rt::MethodDescription result;result.kind=entry.kind;result.library=entry.library;result.source_name=entry.source_name;
    auto library=result.library=="silvet"?mir_reference_ports::SourceLibrary::Silvet:mir_reference_ports::SourceLibrary::NnlsChroma;
    result.revision=mir_reference_ports::source_pin(library)->revision;result.inputs=stage_inputs(entry.operation);result.outputs=stage_outputs(entry.operation,settings);
    result.mode=streaming(entry.operation)?rt::Mode::ContinuingStream:rt::Mode::IndependentBatch;
    result.native_reset=resettable(entry.operation)?rt::NativeReset::DelegateOnly:rt::NativeReset::Unsupported;return result;
}
}
