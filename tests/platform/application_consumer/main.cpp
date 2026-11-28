#include <application/display_analysis.h>
#include <application/editor_contracts.h>
#include <application/editor_session.h>
#include <application/editor_storage.h>
#include <application/frequency_analysis.h>
#include <application/frequency_profile_application.h>
#include <pipeline/engine_port.h>
#include <application/compute_settings.h>
#include <pipeline/numeric_delivery.h>
#include <presentation/processor_discovery_port.h>
#include <utility>

#if __has_include(<graph_core/frame.h>) || __has_include(<domain/graph/node_factory.h>) || \
    __has_include(<signal_contracts/frame.h>) || __has_include(<dsp_kernels/dsp.h>) || \
    __has_include(<bdsp_protocol/numeric_data_codec.h>) || __has_include(<wled_protocol/wled_packet.h>)
#error The Application consumer received Core or SDK include paths
#endif

static_assert(pipeline::DefaultComputeWorkers == 4);
static_assert(pipeline::valid_compute_workers(1));
static_assert(pipeline::valid_compute_workers(pipeline::MaximumComputeWorkers));
static_assert(!pipeline::valid_compute_workers(0));
static_assert(!pipeline::valid_compute_workers(pipeline::MaximumComputeWorkers + 1));

#if __has_include(<pipeline/graph_editor_access.h>) || __has_include(<pipeline/graph_value_access.h>) || \
    __has_include(<pipeline/session_frame_access.h>) || __has_include(<application/frequency_analysis_core.h>)
#error The Application consumer received an internal bridge header
#endif

int main() {
    application::editor_graph::NumericProcessingGraph draft;
    draft.graph_id = "consumer";
    pipeline::EngineCommand validate;
    validate.kind = pipeline::EngineCommand::ValidateGraph;
    validate.processing = pipeline::make_graph_submission(std::move(draft));
    pipeline::SessionFrame empty;
    const auto note = application::display_analysis::note_frequency_hz(69, 440);
    return validate.processing.definition.id() == "consumer" && !empty && note == 440 ? 0 : 1;
}
